// HTTP API v1 dispatch (transport-agnostic; rules in router.h). Who may call: core/auth.c. JSON documents:
// core/api_json.c. Pages: core/web.c (browser pages, tried first), core/status_page.c (/status),
// core/setup_page.c. Handlers here only parse the request, call the core module that owns the state, and reply.
#include "core/router.h"

#include "core/apps/apps.h"
#include "core/api_json.h"
#include "core/auth.h"
#include "core/names.h"
#include "core/status_page.h"
#include "core/app_internal.h"
#include "core/pairing.h"
#include "core/web.h"
#include "core/setup_page.h"

#include <cJSON.h>

#include "core/jsontrim.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "core/ui/fb.h"

static const char* TAG = "router";

static const struct {
  const char* name;
  uint32_t bit;
} BUTTONS[] = {
    {"up", BTN_UP},       {"down", BTN_DOWN},       {"left", BTN_LEFT},     {"right", BTN_RIGHT},
    {"cross", BTN_CROSS}, {"circle", BTN_CIRCLE},   {"square", BTN_SQUARE}, {"triangle", BTN_TRIANGLE},
    {"l1", BTN_L1},       {"r1", BTN_R1},           {"l2", BTN_L2},         {"r2", BTN_R2},
    {"l3", BTN_L3},       {"r3", BTN_R3},           {"create", BTN_CREATE}, {"options", BTN_OPTIONS},
    {"ps", BTN_PS},       {"mute", BTN_MUTE},
};

uint32_t router_button_from_name(const char* name) {
  if (!name) return 0;
  for (size_t i = 0; i < sizeof(BUTTONS) / sizeof(BUTTONS[0]); i++)
    if (!strcmp(BUTTONS[i].name, name)) return BUTTONS[i].bit;
  return 0;
}

static char* dup_str(const char* s) {
  size_t n = strlen(s) + 1;
  char* p = malloc(n);
  if (p) memcpy(p, s, n);
  return p;
}

static void reply_json(fx_list_t* fx, uint32_t id, int status, char* body) {
  fx_push_reply(fx, id, status, "application/json", body, body ? strlen(body) : 0);
}

static void reply_error(fx_list_t* fx, uint32_t id, int status, const char* msg) {
  char buf[200], esc[160];
  size_t k = 0;  // JSON-escape: messages may quote things 
  for (const char* s = msg; *s && k + 2 < sizeof(esc); s++) {
    if (*s == '"' || *s == '\\') esc[k++] = '\\';
    esc[k++] = *s;
  }
  esc[k] = 0;
  snprintf(buf, sizeof(buf), "{\"error\":\"%s\"}", esc);
  LOG_W(TAG, "req %u -> %d %s", (unsigned)id, status, msg);
  reply_json(fx, id, status, dup_str(buf));
}

static void handle_hook(app_t* app, const http_req_t* req, bool decide, uint32_t now, fx_list_t* fx) {
  // static: a hook_t is ~1.9 KB and the core runs on one small task (device: shell, 10 KB). Not re-entrant:
  // nothing in app_on_hook calls back into the router.
  CORE_PSRAM_BSS static hook_t h;
  const char* err = NULL;
  if (hook_parse(req->body, req->body_len, &h, &err)) {
    reply_error(fx, req->req_id, 400, err);
    return;
  }
  app_on_hook(app, &h, req->host, req->req_id, decide, now, fx);
  hook_free(&h);
}

// POST /hooks/next: the Stop body from the asyncRewake hook; held as the session's DONE · NEXT? poll.
static void handle_next(app_t* app, const http_req_t* req, uint32_t now, fx_list_t* fx) {
  CORE_PSRAM_BSS static hook_t h;  // static: see handle_hook
  const char* err = NULL;
  if (hook_parse(req->body, req->body_len, &h, &err)) {
    reply_error(fx, req->req_id, 400, err);
    return;
  }
  app_on_next_poll(app, &h, req->host, req->req_id, now, fx);
  hook_free(&h);
}

// POST /api/v1/input {"button": "cross", "hold": ["r2"], "action": "press"|"down"|"hold"|"up", "player": 2} (token / USB): a
// button by ROLE name (router BUTTONS). "press" (the default) is one momentary press. The web page's Remote holds a
// button: "down" presses it and keeps it held, "hold" keeps it held (no new press; the page re-sends it while the
// button stays down), "up" lets go. Holds let go by themselves APP_REMOTE_HOLD_MS after the last down/hold, so a
// closed tab can't leave a game's thrust on. Games read holds through app_held_roles.
static void handle_input(app_t* app, const http_req_t* req, uint32_t now, fx_list_t* fx) {
  cJSON* root = json_parse_bounded(req->body, req->body_len);
  const cJSON* b = cJSON_GetObjectItemCaseSensitive(root, "button");
  const char* bname = cJSON_IsString(b) ? b->valuestring : NULL;
  uint32_t bit = router_button_from_name(bname);
  uint32_t held = bit;
  const cJSON* h;
  cJSON_ArrayForEach(h, cJSON_GetObjectItemCaseSensitive(root, "hold")) {
    if (cJSON_IsString(h)) held |= router_button_from_name(h->valuestring);
  }
  const char* action = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "action"));
  const cJSON* pl = cJSON_GetObjectItemCaseSensitive(root, "player");
  const bool p2 = cJSON_IsNumber(pl) && pl->valueint == 2;  // player 2 (two-player games only)
  char act[8], name[12];
  str_copy(act, sizeof(act), action ? action : "press");
  str_copy(name, sizeof(name), bname ? bname : "?");
  cJSON_Delete(root);
  if (!bit) {
    LOG_W(TAG, "req %u input: unknown or missing button '%s'", (unsigned)req->req_id, name);
    reply_error(fx, req->req_id, 400, "unknown or missing button");
    return;
  }
  if (app->remote_held && app_time_reached(now, app->remote_until)) app->remote_held = 0;  // timed-out holds are gone
  const char* from = req->trusted ? "USB" : "token";
  if (p2) {  // player 2: the same actions, its own hold set; presses go through the two-player route
    if (app->remote2_held && app_time_reached(now, app->remote2_until)) app->remote2_held = 0;
    const app_def_t* a = apps_by_view(app->view);
    if (!strcmp(act, "press") || !strcmp(act, "down")) {
      LOG_I(TAG, "req %u input: player 2 %s %s (from %s)", (unsigned)req->req_id, name, act, from);
      if (!strcmp(act, "down")) app->remote2_held |= bit, app->remote2_until = now + APP_REMOTE_HOLD_MS;
      if (a && a->press2 && !pair_waiting(app)) a->press2(app, (button_t)bit, held | app->remote2_held, now, fx);
      else LOG_D(TAG, "req %u: player 2 press ignored on %s", (unsigned)req->req_id, app_view_name(app->view));
    } else if (!strcmp(act, "hold")) {
      app->remote2_held |= bit;
      app->remote2_until = now + APP_REMOTE_HOLD_MS;
    } else if (!strcmp(act, "up")) {
      app->remote2_held &= ~bit;
    } else {
      reply_error(fx, req->req_id, 400, "action must be press, down, hold or up");
      return;
    }
    reply_json(fx, req->req_id, 200, dup_str("{\"ok\":true,\"player\":2}"));
    return;
  }
  if (!strcmp(act, "press")) {
    LOG_I(TAG, "req %u input: %s pressed (from %s)", (unsigned)req->req_id, name, from);
    app_on_press(app, (button_t)bit, held | app->remote_held, now, fx);
  } else if (!strcmp(act, "down")) {
    LOG_I(TAG, "req %u input: %s down (remote hold, from %s)", (unsigned)req->req_id, name, from);
    app->remote_held |= bit;
    app->remote_until = now + APP_REMOTE_HOLD_MS;
    app_on_press(app, (button_t)bit, held | app->remote_held, now, fx);
  } else if (!strcmp(act, "hold")) {  // every ~250 ms while held: no log line (it would flood the cable)
    app->remote_held |= bit;
    app->remote_until = now + APP_REMOTE_HOLD_MS;
  } else if (!strcmp(act, "up")) {
    LOG_I(TAG, "req %u input: %s up", (unsigned)req->req_id, name);
    app->remote_held &= ~bit;
  } else {
    LOG_W(TAG, "req %u input: unknown action '%s'", (unsigned)req->req_id, act);
    reply_error(fx, req->req_id, 400, "action must be press, down, hold or up");
    return;
  }
  app->held = 0;  // the controller reports its own chords; injected ones are per request
  reply_json(fx, req->req_id, 200, dup_str("{\"ok\":true}"));
}

// GET / POST {"order": "rgb"|"rbg"|"grb"|"gbr"|"brg"|"bgr"} /api/v1/display: this unit's LED colour order (some
// Gen1 panels are wired differently: orange shows purple, blue shows green). Saved on the device;
// `tb.py display --order brg` (USB). "brg" = the wires get (blue, red, green) of each pixel.
static void handle_display(app_t* app, const http_req_t* req, bool post, fx_list_t* fx) {
  if (post) {
    cJSON* root = json_parse_bounded(req->body, req->body_len);
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(root, "order");
    int k = -1;
    for (int i = 0; cJSON_IsString(v) && i < DISPLAY_ORDER_COUNT; i++)
      if (!strcmp(v->valuestring, DISPLAY_ORDERS[i])) k = i;
    cJSON_Delete(root);
    if (k < 0) {
      reply_error(fx, req->req_id, 400, "need {\"order\": \"rgb\"|\"rbg\"|\"grb\"|\"gbr\"|\"brg\"|\"bgr\"}");
      return;
    }
    app->display_order = (uint8_t)k;
    LOG_I(TAG, "display colour order: %s", DISPLAY_ORDERS[k]);
    fx_display(fx, app->display_order);
  }
  char out[48];
  snprintf(out, sizeof(out), "{\"ok\":true,\"order\":\"%s\"}", DISPLAY_ORDERS[app->display_order % DISPLAY_ORDER_COUNT]);
  reply_json(fx, req->req_id, 200, dup_str(out));
}

// GET / POST /api/v1/settings (token / USB; never the setup network): this unit's preferences (core/settings.h).
// POST any subset; every field is checked before anything changes (a bad one → 400, nothing applied):
//   {"brightness": 0-7, "red"|"green"|"blue": 50-100 (steps of 5), "saver_after": 0|5|15|30|60 (minutes),
//    "off_after": 0|30|60|120 (minutes), "text_speed": "slow"|"normal"|"fast", "rumble": bool,
//    "colour_order": "rgb"|"rbg"|"grb"|"gbr"|"brg"|"bgr", "preview": bool (show the colour test pattern ~8 s)}
static void settings_reply(app_t* app, uint32_t req_id, fx_list_t* fx) {
  const settings_t* s = &app->set;
  cJSON* r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "ok", true);
  cJSON_AddNumberToObject(r, "brightness", s->brightness);
  cJSON_AddNumberToObject(r, "brightness_steps", SET_BRIGHT_STEPS);
  cJSON_AddNumberToObject(r, "red", s->gain[0]);
  cJSON_AddNumberToObject(r, "green", s->gain[1]);
  cJSON_AddNumberToObject(r, "blue", s->gain[2]);
  cJSON_AddNumberToObject(r, "saver_after", settings_saver_minutes(s->saver_after));
  cJSON_AddNumberToObject(r, "off_after", settings_off_minutes(s->off_after));
  char sp[8];
  snprintf(sp, sizeof(sp), "%s", settings_speed_name(s->text_speed));
  for (char* c = sp; *c; c++) *c = (char)(*c + 32);  // lower case on the wire
  cJSON_AddStringToObject(r, "text_speed", sp);
  cJSON_AddBoolToObject(r, "rumble", s->rumble);
  cJSON_AddStringToObject(r, "colour_order", DISPLAY_ORDERS[app->display_order % DISPLAY_ORDER_COUNT]);
  cJSON_AddStringToObject(r, "screen", app_screen_state(app));
  reply_json(fx, req_id, 200, cJSON_PrintUnformatted(r));
  cJSON_Delete(r);
}

// An optional whole-number field: absent → *present false; present but not a whole number → false.
static bool int_field(const cJSON* root, const char* k, int* out, bool* present) {
  const cJSON* v = cJSON_GetObjectItemCaseSensitive(root, k);
  *present = v != NULL;
  if (!v) return true;
  if (!cJSON_IsNumber(v) || v->valuedouble != (double)(int)v->valuedouble) return false;
  *out = (int)v->valuedouble;
  return true;
}

static void handle_settings(app_t* app, const http_req_t* req, bool post, uint32_t now, fx_list_t* fx) {
  if (!post) {
    settings_reply(app, req->req_id, fx);
    return;
  }
  cJSON* root = json_parse_bounded(req->body, req->body_len);
  if (!cJSON_IsObject(root)) {
    cJSON_Delete(root);
    reply_error(fx, req->req_id, 400, "need a JSON object of settings");
    return;
  }
  settings_t s = app->set;
  int order = app->display_order;
  const cJSON* dflt = cJSON_GetObjectItemCaseSensitive(root, "defaults");
  if (cJSON_IsTrue(dflt)) {
    settings_defaults(&s);  // every preference back to factory; the colour order (the panel's wiring) is kept
    LOG_I(TAG, "req %u: settings → defaults (colour order kept)", (unsigned)req->req_id);
  }
  const char* bad = NULL;
  int v = 0;
  bool has = false;
  if (!int_field(root, "brightness", &v, &has) || (has && (v < 0 || v >= SET_BRIGHT_STEPS))) bad = "brightness: 0-7";
  else if (has) s.brightness = (uint8_t)v;
  static const char* const CH[3] = {"red", "green", "blue"};
  for (int c = 0; c < 3 && !bad; c++) {
    if (!int_field(root, CH[c], &v, &has) || (has && (v < SET_GAIN_MIN || v > SET_GAIN_MAX || v % SET_GAIN_STEP)))
      bad = "red / green / blue: 50-100 in steps of 5";
    else if (has) s.gain[c] = (uint8_t)v;
  }
  if (!bad) {
    if (!int_field(root, "saver_after", &v, &has) || (has && settings_saver_index(v) < 0))
      bad = "saver_after: 0, 5, 15, 30 or 60 (minutes)";
    else if (has) s.saver_after = (uint8_t)settings_saver_index(v);
  }
  if (!bad) {
    if (!int_field(root, "off_after", &v, &has) || (has && settings_off_index(v) < 0))
      bad = "off_after: 0, 30, 60 or 120 (minutes)";
    else if (has) s.off_after = (uint8_t)settings_off_index(v);
  }
  const cJSON* j = cJSON_GetObjectItemCaseSensitive(root, "text_speed");
  if (!bad && j) {
    int sp = cJSON_IsString(j) ? settings_speed_from_name(j->valuestring) : -1;
    if (sp < 0) bad = "text_speed: slow, normal or fast";
    else s.text_speed = (uint8_t)sp;
  }
  j = cJSON_GetObjectItemCaseSensitive(root, "rumble");
  if (!bad && j) {
    if (!cJSON_IsBool(j)) bad = "rumble: true or false";
    else s.rumble = cJSON_IsTrue(j);
  }
  j = cJSON_GetObjectItemCaseSensitive(root, "colour_order");
  if (!bad && j) {
    int k = -1;
    for (int i = 0; cJSON_IsString(j) && i < DISPLAY_ORDER_COUNT; i++)
      if (!strcmp(j->valuestring, DISPLAY_ORDERS[i])) k = i;
    if (k < 0) bad = "colour_order: rgb, rbg, grb, gbr, brg or bgr";
    else order = k;
  }
  const bool preview = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "preview"));
  cJSON_Delete(root);
  if (bad) {
    LOG_W(TAG, "req %u: settings refused (%s); nothing changed", (unsigned)req->req_id, bad);
    reply_error(fx, req->req_id, 400, bad);
    return;
  }
  if (memcmp(&s, &app->set, sizeof(s))) {
    app->set = s;
    app_settings_changed(app, "from the web page", fx);
  } else LOG_I(TAG, "req %u: settings unchanged", (unsigned)req->req_id);
  if (order != app->display_order) {
    app->display_order = (uint8_t)order;
    LOG_I(TAG, "display colour order: %s (settings)", DISPLAY_ORDERS[order]);
    fx_display(fx, app->display_order);
  }
  if (preview) app_settings_preview(app, now);
  settings_reply(app, req->req_id, fx);
}

// GET / POST {"tidbyt_name": "DESK"} /api/v1/tidbyt_name (token): an optional name to tell Tidbyts apart; "" removes it.
// A-Z 0-9 space - . only, up to APP_TIDBYT_NAME_MAX characters (upper-cased). Saved on the device (NVS).
static void handle_tidbyt_name(app_t* app, const http_req_t* req, bool post, fx_list_t* fx) {
  if (post) {
    cJSON* root = json_parse_bounded(req->body, req->body_len);
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(root, "tidbyt_name");
    bool ok = cJSON_IsString(v) && app_set_tidbyt_name(app, v->valuestring);
    cJSON_Delete(root);
    if (!ok) {
      LOG_W(TAG, "req %u: Tidbyt name refused", (unsigned)req->req_id);
      reply_error(fx, req->req_id, 400, "need {\"tidbyt_name\": \"DESK\"}: up to 12 of A-Z 0-9 space - . (\"\" removes it)");
      return;
    }
    fx_tidbyt_name(fx, app->tidbyt_name);
  }
  cJSON* r = cJSON_CreateObject();
  cJSON_AddBoolToObject(r, "ok", true);
  cJSON_AddStringToObject(r, "tidbyt_name", app->tidbyt_name);
  char label[48];
  app_unit_label(app, label, sizeof(label));
  cJSON_AddStringToObject(r, "label", label);
  reply_json(fx, req->req_id, 200, cJSON_PrintUnformatted(r));
  cJSON_Delete(r);
}

// POST /api/v1/name {"session_id": "...", "name": "TESTS"} — the session's NAME: what you want to see it as on the
// Tidbyt (the big word on its screen); "" clears it (back to the automatic look: spinner word, REPO:BRANCH).
// Older spellings still accepted: /api/v1/nickname + "nickname", /api/v1/focus + "label".
// GET /api/v1/names: the suggested names (core/names.h), for the web page's Suggest list. Not secret: open.
static void handle_nickname(app_t* app, const http_req_t* req, uint32_t now, fx_list_t* fx) {
  cJSON* root = json_parse_bounded(req->body, req->body_len);
  const cJSON* id = cJSON_GetObjectItemCaseSensitive(root, "session_id");
  const cJSON* label = cJSON_GetObjectItemCaseSensitive(root, "name");
  if (!cJSON_IsString(label)) label = cJSON_GetObjectItemCaseSensitive(root, "nickname");
  if (!cJSON_IsString(label)) label = cJSON_GetObjectItemCaseSensitive(root, "label");
  if (!cJSON_IsString(id) || !id->valuestring[0] || !cJSON_IsString(label)) {
    cJSON_Delete(root);
    LOG_W(TAG, "req %u %s: missing session_id or name", (unsigned)req->req_id, req->path);
    reply_error(fx, req->req_id, 400, "need {session_id, name}");
    return;
  }
  int si = app_set_focus(app, req->host, id->valuestring, label->valuestring, now);
  cJSON_Delete(root);
  if (si < 0) {
    reply_error(fx, req->req_id, 503, "no room for another session");
    return;
  }
  cJSON* out = cJSON_CreateObject();
  cJSON_AddBoolToObject(out, "ok", true);
  cJSON_AddStringToObject(out, "name", app->sessions[si].focus);
  cJSON_AddStringToObject(out, "nickname", app->sessions[si].focus);  // older names (skills / scripts from before)
  cJSON_AddStringToObject(out, "focus", app->sessions[si].focus);
  cJSON_AddStringToObject(out, "project", app->sessions[si].project);
  cJSON_AddStringToObject(out, "branch", app->sessions[si].branch);
  char* body = cJSON_PrintUnformatted(out);
  cJSON_Delete(out);
  reply_json(fx, req->req_id, 200, body);
}

// POST /api/v1/say {"session_id": "...", "text": "try a different approach"} — a note for Claude from the Tidbyt
// (the SAY deck). Delivered once: at the session's next tool step, or as the next prompt if it's done. "" clears.
static void handle_say(app_t* app, const http_req_t* req, uint32_t now, fx_list_t* fx) {
  cJSON* root = json_parse_bounded(req->body, req->body_len);
  const cJSON* id = cJSON_GetObjectItemCaseSensitive(root, "session_id");
  const cJSON* text = cJSON_GetObjectItemCaseSensitive(root, "text");
  if (!cJSON_IsString(id) || !id->valuestring[0] || !cJSON_IsString(text)) {
    cJSON_Delete(root);
    LOG_W(TAG, "req %u %s: missing session_id or text", (unsigned)req->req_id, req->path);
    reply_error(fx, req->req_id, 400, "need {session_id, text}");
    return;
  }
  int si = app_say(app, id->valuestring, text->valuestring, now, fx);
  cJSON_Delete(root);
  if (si < 0) {
    reply_error(fx, req->req_id, 404, "no such session");
    return;
  }
  const session_t* s = &app->sessions[si];
  cJSON* out = cJSON_CreateObject();
  cJSON_AddBoolToObject(out, "ok", true);
  cJSON_AddStringToObject(out, "queued", s->say);  // "" once delivered (e.g. at once to a finished session)
  cJSON_AddBoolToObject(out, "delivered", !s->say[0]);
  char* body = cJSON_PrintUnformatted(out);
  cJSON_Delete(out);
  reply_json(fx, req->req_id, 200, body);
}

// POST /api/v1/wifi {"ssid": "...", "password": "..."} — setup network or USB only. Never logs the password.
static void handle_wifi_join(app_t* app, const http_req_t* req, fx_list_t* fx) {
  cJSON* root = json_parse_bounded(req->body, req->body_len);
  const cJSON* ssid = cJSON_GetObjectItemCaseSensitive(root, "ssid");
  const cJSON* pw = cJSON_GetObjectItemCaseSensitive(root, "password");
  size_t sl = cJSON_IsString(ssid) ? strlen(ssid->valuestring) : 0;
  size_t pl = cJSON_IsString(pw) ? strlen(pw->valuestring) : 0;
  // A password that isn't a JSON string ({"password": 12345678}) is an error, not "open network".
  if (!sl || sl > 32 || (pw && !cJSON_IsString(pw) && !cJSON_IsNull(pw)) || pl > 63 || (pl && pl < 8)) {
    cJSON_Delete(root);
    reply_error(fx, req->req_id, 400, "need ssid (1-32 chars) and password (empty, or 8-63 chars)");
    return;
  }
  app_wifi_join(app, ssid->valuestring, pl ? pw->valuestring : "", fx);
  if (pl) memset(pw->valuestring, 0, pl);  // don't leave the password in the parse tree's memory
  cJSON_Delete(root);
  reply_json(fx, req->req_id, 200, dup_str("{\"ok\":true,\"join\":\"joining\"}"));
}

static void handle_screen(const app_t* app, const http_req_t* req, uint32_t now, fx_list_t* fx) {
  fb_t* fb = malloc(sizeof(fb_t));
  uint8_t* out = malloc(FB_BYTES + 32);
  if (!fb || !out) {
    free(fb);
    free(out);
    reply_error(fx, req->req_id, 500, "out of memory");
    return;
  }
  app_render(app, fb, now);
  size_t n = fb_to_ppm(fb, out, FB_BYTES + 32);
  free(fb);
  fx_push_reply(fx, req->req_id, 200, "image/x-portable-pixmap", (char*)out, n);
}

// HTTPS ONLY refusal for plain HTTP from the LAN. The page ("/") gets a tiny page that moves the browser to https://
// (a browser will warn once about the self-signed certificate); everything else a 403 naming the https address.
static void https_only_refuse(const app_t* app, const http_req_t* req, bool get, fx_list_t* fx) {
  LOG_W(TAG, "req %u %s %s over plain HTTP: HTTPS ONLY is on → refused", (unsigned)req->req_id, req->method, req->path);
  if (get && (!strcmp(req->path, "/") || !strcmp(req->path, "/claude") || !strcmp(req->path, "/admin"))) {
    static const char page[] =
        "<!doctype html><meta charset=utf-8><title>Claude Tidbyt</title><p>This Tidbyt only answers over HTTPS. "
        "<a id=a href=#>Open the secure page</a> (your browser will warn once: the Tidbyt signs its own "
        "certificate).</p><script>var u='https://'+location.hostname+(%s)+location.pathname;"
        "document.getElementById('a').href=u;location.replace(u)</script>";
    char port[16] = "''";
    if (app->tls.port && app->tls.port != 443) snprintf(port, sizeof(port), "':%u'", (unsigned)app->tls.port);
    size_t n = sizeof(page) + sizeof(port);
    char* html = malloc(n);
    if (!html) {
      reply_error(fx, req->req_id, 503, "out of memory");
      return;
    }
    snprintf(html, n, page, port);
    fx_push_reply(fx, req->req_id, 200, "text/html; charset=utf-8", html, strlen(html));
    return;
  }
  reply_error(fx, req->req_id, 403, "HTTPS only: this Tidbyt refuses plain HTTP; reconnect with https:// (tb.py connect / connect.py)");
}

// GET /api/v1/tls: the Tidbyt's key pin, HTTPS ONLY, the handshake stats, and which computers still use plain HTTP.
// POST {"https_only": true|false}: needs the key (or USB); turning it on needs a running HTTPS server.
static void handle_tls(app_t* app, const http_req_t* req, bool post, uint32_t now, fx_list_t* fx) {
  (void)now;
  if (post) {
    cJSON* root = json_parse_bounded(req->body, req->body_len);
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(root, "https_only");
    int on = cJSON_IsBool(v) ? cJSON_IsTrue(v) : -1;
    cJSON_Delete(root);
    if (on < 0) {
      reply_error(fx, req->req_id, 400, "need {\"https_only\": true|false}");
      return;
    }
    if (on && !app->tls.on) {
      LOG_W(TAG, "req %u: HTTPS ONLY refused: no HTTPS server running", (unsigned)req->req_id);
      reply_error(fx, req->req_id, 409, "this Tidbyt has no HTTPS server running: HTTPS ONLY would lock everyone out");
      return;
    }
    if (app->tls.https_only != (bool)on) {
      app->tls.https_only = on;
      fx_tls(fx, TLS_SAVE_ONLY, app->tls.https_only);
      if (on) {  // keys already seen crossing the WiFi in cleartext (since restart) are readable: revoke them now
        int self = req->token ? pair_client_for_token(app, req->token) : -1;
        int revoked = 0;
        for (int i = 0; i < APP_MAX_CLIENTS; i++) {
          if (!app->clients[i].used || !(app->client_used[i] & CLIENT_VIA_HTTP)) continue;
          if (i == self) {  // never lock out the computer turning it on (it's on HTTPS right now, or USB)
            LOG_W(TAG, "req %u: '%s' (asking) also used plain HTTP: kept; pair it again over HTTPS to be sure",
                  (unsigned)req->req_id, app->clients[i].name);
            continue;
          }
          LOG_W(TAG, "req %u: HTTPS ONLY: '%s' sent its key over plain HTTP since restart → revoked", (unsigned)req->req_id,
                app->clients[i].name);
          pair_forget(app, i, fx);
          revoked++;
        }
        LOG_I(TAG, "HTTPS ONLY on: %d cleartext key(s) revoked (keys used in cleartext before the last restart can't "
              "be told apart: rotate the key for a clean slate)", revoked);
      }
      LOG_I(TAG, "HTTPS ONLY %s (from %s)", on ? "ON: plain HTTP from the LAN is refused" : "OFF: plain HTTP allowed again",
            req->trusted ? "USB" : req->secure ? "HTTPS" : "HTTP");
    } else {
      LOG_I(TAG, "HTTPS ONLY already %s", on ? "on" : "off");
    }
  }
  reply_json(fx, req->req_id, 200, api_tls_json(app));
}

// POST /api/v1/tls/rotate {"confirm": "rotate"}: a new key, and every computer's key revoked. Every computer's hooks
// pin the old key and stop working until it re-runs connect (pairing again, on the controller): the page asks first,
// and so does this API.
static void handle_tls_rotate(app_t* app, const http_req_t* req, fx_list_t* fx) {
  cJSON* root = json_parse_bounded(req->body, req->body_len);
  const char* c = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "confirm"));
  bool ok = c && !strcmp(c, "rotate");
  cJSON_Delete(root);
  if (!ok) {
    reply_error(fx, req->req_id, 400, "need {\"confirm\": \"rotate\"}: every computer must connect again afterwards");
    return;
  }
  if (!app->tls.on && !app->tls.pin[0]) {
    reply_error(fx, req->req_id, 409, "no HTTPS key on this Tidbyt");
    return;
  }
  if (app->tls.rotating) {
    reply_error(fx, req->req_id, 409, "already making a new key");
    return;
  }
  app->tls.rotating = true;
  fx_tls(fx, TLS_ROTATE, app->tls.https_only);
  // A new key means the old one may have leaked; whoever had it could also have read the computers' keys on those
  // connections. Every computer pairs again (its pin breaks anyway), so every computer key is revoked now.
  int n = 0;
  for (int i = 0; i < APP_MAX_CLIENTS; i++)
    if (app->clients[i].used) {
      pair_forget(app, i, fx);
      n++;
    }
  LOG_W(TAG, "req %u: HTTPS key rotation asked (from %s); old pin %.12s…; %d computer key(s) revoked", (unsigned)req->req_id,
        req->trusted ? "USB" : req->secure ? "HTTPS" : "HTTP", app->tls.pin, n);
  char out[64];
  snprintf(out, sizeof(out), "{\"ok\":true,\"rotating\":true,\"revoked\":%d}", n);
  reply_json(fx, req->req_id, 202, dup_str(out));
}

void router_handle(app_t* app, const http_req_t* req, uint32_t now, fx_list_t* fx) {
  const bool get = !strcmp(req->method, "GET"), post = !strcmp(req->method, "POST");
  LOG_I(TAG, "req %u %s %s (%u bytes) host=%s%s", (unsigned)req->req_id, req->method, req->path,
        (unsigned)req->body_len, req->host ? req->host : "-", req->trusted ? " [trusted link]" : req->secure ? " [https]" : "");
  const bool authed = auth_request_ok(app, req);
  if (authed && req->token) {
    pair_touch(app, req->token, req->host, req->path, now);  // "last seen" per computer
    if (!req->trusted && !req->setup_link) pair_touch_link(app, req->token, req->secure);  // HTTP or HTTPS?
  }
  // HTTPS ONLY (POST /api/v1/tls): plain HTTP from the LAN carries no key and gets no answer beyond "are you there"
  // and a pointer to https://. USB (trusted) and the setup network are not the LAN and are unaffected.
  const bool plain_lan = !req->trusted && !req->setup_link && !req->secure;
  if (plain_lan && app->tls.https_only && req->token) {
    // A computer's key just crossed the WiFi in cleartext: anyone listening has it now. It stops working here; that
    // computer pairs again over HTTPS (connect). The developer token baked into the firmware can't be revoked: logged.
    int slot = pair_client_for_token(app, req->token);
    if (slot >= 0) {
      LOG_W(TAG, "req %u: computer '%s' sent its key over plain HTTP while HTTPS ONLY is on → key revoked (pair again "
            "over HTTPS)", (unsigned)req->req_id, app->clients[slot].name);
      pair_forget(app, slot, fx);
    } else if (authed) {
      LOG_W(TAG, "req %u: the firmware's developer token came over plain HTTP while HTTPS ONLY is on (it can't be "
            "revoked here: re-flash with a new one if this network isn't yours)", (unsigned)req->req_id);
    }
  }
  if (plain_lan && app->tls.https_only && !(get && !strcmp(req->path, "/api/v1/health"))) {
    https_only_refuse(app, req, get, fx);
    return;
  }
  if (get && !strcmp(req->path, "/api/v1/health")) {
    // a key sent over plain HTTP while HTTPS ONLY is on gets the public answer only
    reply_json(fx, req->req_id, 200, api_health_json(app, now, authed && !req->setup_link && !(plain_lan && app->tls.https_only)));
    return;
  }
  // WiFi setup (§4c): the page + its API live on the setup network (and the USB cable), nowhere else.
  const bool setup_ok = req->setup_link || req->trusted;
  if (get && (!strcmp(req->path, "/setup") || (req->setup_link && !strcmp(req->path, "/")))) {
    if (!setup_ok) {
      reply_error(fx, req->req_id, 403, "WiFi setup only works from the Tidbyt's own setup network (Home > NETWORK)");
      return;
    }
    fx_push_reply(fx, req->req_id, 200, "text/html; charset=utf-8", dup_str(SETUP_PAGE_HTML), strlen(SETUP_PAGE_HTML));
    return;
  }
  if (!strcmp(req->path, "/api/v1/wifi")) {
    if (get && (setup_ok || authed)) reply_json(fx, req->req_id, 200, api_wifi_json(app));
    else if (post && setup_ok) handle_wifi_join(app, req, fx);
    else if (post) {
      LOG_W(TAG, "req %u: WiFi change refused over the LAN (setup network / USB only)", (unsigned)req->req_id);
      reply_error(fx, req->req_id, 403, "WiFi can only be changed from the Tidbyt's own setup network");
    } else reply_error(fx, req->req_id, 401, "unauthorized");
    return;
  }
  // Pairing (no token: this is how a computer gets one). Never from the setup network.
  if (!strcmp(req->path, "/api/v1/pair") && post && !req->setup_link) {
    cJSON* root = json_parse_bounded(req->body, req->body_len);
    const char* name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "name"));
    const char* commit = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "commit"));
    char out[200];
    int st;
    if (commit && !req->secure) {  // a key pin only means something if the request came over that key
      LOG_W(TAG, "req %u: pinned pairing asked over %s → 400", (unsigned)req->req_id, req->trusted ? "USB" : "plain HTTP");
      snprintf(out, sizeof(out), "{\"error\":\"pinned pairing needs https://\"}");
      st = 400;
    } else if (commit) {
      st = pair_start_pinned(app, name ? name : (req->host ? req->host : ""), commit, now, out, sizeof(out));
    } else {
      st = pair_start(app, name ? name : (req->host ? req->host : ""), now, out, sizeof(out));
    }
    cJSON_Delete(root);
    reply_json(fx, req->req_id, st, dup_str(out));
    return;
  }
  if (!strncmp(req->path, "/api/v1/pair/", 13) && post && !req->setup_link) {  // pinned: reveal the nonce
    char out[160];
    int st;
    if (!req->secure) {
      snprintf(out, sizeof(out), "{\"error\":\"pinned pairing needs https://\"}");
      st = 400;
    } else {
      cJSON* root = json_parse_bounded(req->body, req->body_len);
      st = pair_reveal(app, req->path + 13, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "reveal")), now,
                       out, sizeof(out));
      cJSON_Delete(root);
    }
    reply_json(fx, req->req_id, st, dup_str(out));
    return;
  }
  if (!strncmp(req->path, "/api/v1/pair/", 13) && !strcmp(req->method, "DELETE") && !req->setup_link) {
    char out[96];
    int st = req->secure ? pair_cancel(app, req->path + 13, out, sizeof(out)) : 400;
    if (!req->secure) snprintf(out, sizeof(out), "{\"error\":\"pinned pairing needs https://\"}");
    reply_json(fx, req->req_id, st, dup_str(out));
    return;
  }
  if (!strncmp(req->path, "/api/v1/pair/", 13) && get && !req->setup_link && app->pair.pinned && !req->secure) {
    LOG_W(TAG, "req %u: a pinned request polled over plain HTTP → 404 (its token only travels over HTTPS)", (unsigned)req->req_id);
    reply_error(fx, req->req_id, 404, "unknown or finished request: start again");
    return;
  }
  if (!strncmp(req->path, "/api/v1/pair/", 13) && get && !req->setup_link) {
    char out[160];
    int st = pair_poll(app, req->path + 13, now, out, sizeof(out), fx);
    reply_json(fx, req->req_id, st, dup_str(out));
    memset(out, 0, sizeof(out));  // may have held the token
    return;
  }
  // status page: LAN + USB, no token. Not on the setup network (only WiFi setup answers there; "/" is the setup page).
  if (web_handle(app, req, authed, now, fx)) return;  // browser pages + their endpoints (core/web.c)
  if (get && !req->setup_link && !strcmp(req->path, "/status")) {  // the older server-built overview
    char* html = status_page_html(app);
    if (!html) {
      reply_error(fx, req->req_id, 503, "out of memory");
      return;
    }
    fx_push_reply(fx, req->req_id, 200, "text/html; charset=utf-8", html, strlen(html));
    return;
  }
  if (get && !req->setup_link && !strcmp(req->path, "/api/v1/names")) {  // suggested session names: open, not secret
    cJSON* r = cJSON_CreateObject();
    cJSON* arr = cJSON_AddArrayToObject(r, "names");
    for (int i = 0; arr && i < NAME_SUGGESTION_COUNT; i++) cJSON_AddItemToArray(arr, cJSON_CreateString(NAME_SUGGESTIONS[i]));
    char* body = cJSON_PrintUnformatted(r);
    cJSON_Delete(r);
    LOG_I(TAG, "req %u: %d suggested names", (unsigned)req->req_id, NAME_SUGGESTION_COUNT);
    if (!body) reply_error(fx, req->req_id, 503, "out of memory");
    else reply_json(fx, req->req_id, 200, body);
    return;
  }
  if (req->setup_link) {  // nothing else is reachable from the setup network
    LOG_W(TAG, "req %u %s %s over the setup network → 403", (unsigned)req->req_id, req->method, req->path);
    reply_error(fx, req->req_id, 403, "only WiFi setup is available on this network: open /setup");
    return;
  }
  if (!authed) {  // never parked, never shown: Claude Code falls back to its terminal prompt
    LOG_W(TAG, "req %u %s %s from host=%s: %s token → 401", (unsigned)req->req_id, req->method, req->path,
          req->host ? req->host : "-", req->token ? "wrong" : "no");
    reply_error(fx, req->req_id, 401, "unauthorized");
    return;
  }
  if (post && !strcmp(req->path, "/hooks")) handle_hook(app, req, false, now, fx);
  else if (post && !strcmp(req->path, "/hooks/decide")) handle_hook(app, req, true, now, fx);
  else if (post && !strcmp(req->path, "/hooks/next")) handle_next(app, req, now, fx);
  else if (post && !strcmp(req->path, "/api/v1/input")) handle_input(app, req, now, fx);
  else if (post && !strcmp(req->path, "/api/v1/say")) handle_say(app, req, now, fx);
  else if (post && (!strcmp(req->path, "/api/v1/name") || !strcmp(req->path, "/api/v1/nickname") ||
                     !strcmp(req->path, "/api/v1/focus")))
    handle_nickname(app, req, now, fx);
  else if (get && !strcmp(req->path, "/api/v1/state")) reply_json(fx, req->req_id, 200, api_state_json(app));
  else if (post && !strcmp(req->path, "/api/v1/reset")) {
    app_clear(app, fx);
    reply_json(fx, req->req_id, 200, dup_str("{\"ok\":true}"));
  }
  else if (get && !strcmp(req->path, "/api/v1/screen.ppm")) handle_screen(app, req, now, fx);
  else if ((get || post) && !strcmp(req->path, "/api/v1/display")) handle_display(app, req, post, fx);
  else if ((get || post) && !strcmp(req->path, "/api/v1/settings")) handle_settings(app, req, post, now, fx);
  else if ((get || post) && !strcmp(req->path, "/api/v1/tidbyt_name")) handle_tidbyt_name(app, req, post, fx);
  else if ((get || post) && !strcmp(req->path, "/api/v1/tls")) handle_tls(app, req, post, now, fx);
  else if (post && !strcmp(req->path, "/api/v1/tls/rotate")) handle_tls_rotate(app, req, fx);
  else reply_error(fx, req->req_id, 404, "not found");
}
