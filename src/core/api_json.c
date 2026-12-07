// JSON documents of the HTTP API (pure builders: app state in → malloc'd JSON out; no auth, no transport):
//   GET /api/v1/health · GET /api/v1/state · GET /api/v1/wifi. The router decides who may see which.
#include "core/api_json.h"

#include <cJSON.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/app_internal.h"
#include "core/log.h"
#include "core/util.h"

static char* dup_str(const char* s) {
  size_t n = strlen(s) + 1;
  char* p = malloc(n);
  if (p) memcpy(p, s, n);
  return p;
}

char* api_health_json(const app_t* app, uint32_t now, bool authed) {
  CORE_PSRAM_BSS static char buf[1792];  // static: the core runs on one task, whose stack is small (device: shell, 8-10 KB)
  if (!authed) {  // anyone on the LAN may ask "are you there?" — nothing more
    // "unit" too: with two Tidbyts on one network, a computer can tell which one answered before pairing.
    // Tidbyt name too (A-Z 0-9 space - . only: safe in JSON as is), and the build, so a glance tells units apart.
    snprintf(buf, sizeof(buf), "{\"ok\":true,\"name\":\"claude-tidbyt\",\"unit\":\"%s\",\"tidbyt_name\":\"%s\",\"api\":1,"
             "\"version\":\"%s\",\"commit\":\"%s\",\"auth\":true,\"authed\":false,\"pair\":1}",
             app->unit_name, app->tidbyt_name, APP_VERSION, app_build_commit());
    return dup_str(buf);
  }
  char net[200] = "";
  if (app->net_state[0])
    snprintf(net, sizeof(net), ",\"wifi\":\"%s\",\"wifi_on\":%s,\"ip\":\"%s\",\"mdns\":\"%s\",\"mdns_alias\":\"%s\"",
             app->net_state, app->wifi_enabled ? "true" : "false", app->net_ip, app->net_host, app->net_alias);
  snprintf(buf, sizeof(buf),
           "{\"ok\":true,\"name\":\"claude-tidbyt\",\"unit\":\"%s\",\"unit_id\":\"%s\",\"tidbyt_name\":\"%s\",\"mode\":\"%s\",\"api\":1,"
           "\"version\":\"%s\",\"commit\":\"%s\",\"built\":\"%s\",\"display_order\":\"%s\",\"transport\":\"%s\",\"uptime_ms\":%u,"
           "\"sessions\":%d,\"pending\":%d,\"auth\":%s,\"authed\":true,\"pair\":1%s%s%s}",
           app->unit_name, app->unit_id, app->tidbyt_name, app_net_mode_id(app_net_mode(app)), APP_VERSION, app_build_commit(),
           app_build_date(), DISPLAY_ORDERS[app->display_order % DISPLAY_ORDER_COUNT], app->transport, (unsigned)(now - app->boot_ms), app_session_count(app), app_pending_count(app),
           app->token[0] ? "true" : "false", net, app->health_extra[0] ? ",\"device\":" : "", app->health_extra);
  return dup_str(buf);
}

char* api_state_json(const app_t* app) {
  cJSON* root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "view", app_view_name(app->view));
  if (app->view == VIEW_ABOUT) cJSON_AddNumberToObject(root, "about_page", app->about_page);
  cJSON_AddBoolToObject(root, "read_mode", app->read_mode);  // △ READ: home shows the big-letter view
  cJSON_AddNumberToObject(root, "read_speed", app->set.text_speed);
  cJSON_AddStringToObject(root, "screen", app_screen_state(app));  // on | saver (by itself, idle) | dark
  if (app->view == VIEW_SETTINGS) {
    cJSON_AddNumberToObject(root, "settings_row", app->setui.cursor);
    cJSON_AddStringToObject(root, "settings_page", app->setui.page ? "colours" : "list");
  }
  if (app->view == VIEW_MENU) {  // which row is selected (tests / tools drive the menu by name)
    CORE_PSRAM_BSS static menu_item_t items[APP_MENU_MAX];  // static: shell stack
    int n = app_menu_items(app, items, APP_MENU_MAX);
    if (n > 0) cJSON_AddStringToObject(root, "menu_row", menu_row_id(&items[app_menu_resolve(app, items, n)]));
    char path[APP_MENU_DEPTH + 1][32];  // where in the menu stack: ["home", "session:hdk", "mode"]
    int d = app_menu_path(app, path, APP_MENU_DEPTH + 1);
    cJSON* mp = cJSON_AddArrayToObject(root, "menu_path");
    for (int i = 0; i < d; i++) cJSON_AddItemToArray(mp, cJSON_CreateString(path[i]));
  }
  {  // the controller the screen labels follow, and what its face buttons do (CONTROLLER SETTINGS)
    pad_kind_t k = app_pad_kind(app);
    face_layout_t l = app_face_layout(app, k);
    cJSON* c = cJSON_AddObjectToObject(root, "controller");
    cJSON_AddStringToObject(c, "kind", padmap_kind_id(k));
    cJSON_AddBoolToObject(c, "connected", app->pad.connected);
    cJSON_AddStringToObject(c, "name", app->pad_name);
    cJSON_AddStringToObject(c, "layout", padmap_layout_name(k, l));
    cJSON_AddStringToObject(c, "confirm", padmap_button_name(k, l, BTN_CROSS));
    cJSON_AddStringToObject(c, "back", padmap_button_name(k, l, BTN_CIRCLE));
    cJSON_AddStringToObject(c, "menu", padmap_button_name(k, l, BTN_PS));
  }
  cJSON* ss = cJSON_AddArrayToObject(root, "sessions");
  for (int i = 0; i < APP_MAX_SESSIONS; i++) {
    const session_t* s = &app->sessions[i];
    if (!s->used) continue;
    cJSON* o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "slot", i);
    cJSON_AddStringToObject(o, "host", s->host);
    cJSON_AddStringToObject(o, "session_id", s->id);
    cJSON_AddStringToObject(o, "project", s->project);
    cJSON_AddStringToObject(o, "status", app_status_name(s->status));
    cJSON_AddStringToObject(o, "tool", s->tool);
    cJSON_AddStringToObject(o, "detail", s->detail);
    cJSON_AddNumberToObject(o, "subagents", s->subagents);
    cJSON_AddStringToObject(o, "mode", s->mode);
    cJSON_AddStringToObject(o, "name", s->focus);
    cJSON_AddStringToObject(o, "nickname", s->focus);  // older name of "name"
    cJSON_AddStringToObject(o, "focus", s->focus);  // old name of "nickname"
    cJSON_AddStringToObject(o, "branch", s->branch);
    cJSON_AddStringToObject(o, "title", s->title);  // Claude Code's AI title for the session
    cJSON_AddStringToObject(o, "cwd", s->cwd);
    // the READ view's text (authed state only: it can be your prompt), who said it, seconds ago
    // the latest exchange: your prompt ("you", "you_s") and Claude's latest words ("said", "said_s"); -1 = none
    cJSON_AddStringToObject(o, "you", s->you);
    cJSON_AddNumberToObject(o, "you_s", s->you_ms ? (double)((uint32_t)(app->now_ms - s->you_ms) / 1000u) : -1);
    cJSON_AddStringToObject(o, "said", s->said);
    cJSON_AddStringToObject(o, "said_by", s->said[0] ? "claude" : "");  // older pages: said was either side's
    cJSON_AddNumberToObject(o, "said_s", s->said_ms ? (double)((uint32_t)(app->now_ms - s->said_ms) / 1000u) : -1);
    cJSON_AddNumberToObject(o, "seen_s", (double)((uint32_t)(app->now_ms - s->updated_ms) / 1000u));  // since last hook
    int waiting = 0;
    for (int p = 0; p < APP_MAX_PENDING; p++) waiting += app->pending[p].used && app->pending[p].session == i;
    cJSON_AddNumberToObject(o, "waiting", waiting);
    cJSON_AddStringToObject(o, "mode_next", s->mode_next);
    cJSON_AddStringToObject(o, "say", s->say);  // a SAY note not yet delivered
    cJSON_AddNumberToObject(o, "bg_tasks", s->bg_tasks);
    cJSON* bg = cJSON_AddArrayToObject(o, "bg");  // the first few background tasks by name (Stop's background_tasks)
    for (int b = 0; b < s->n_bg && b < HOOK_MAX_BG; b++) {
      cJSON* t = cJSON_CreateObject();
      cJSON_AddStringToObject(t, "type", s->bg[b].type);
      cJSON_AddStringToObject(t, "label", s->bg[b].label);
      cJSON_AddItemToArray(bg, t);
    }
    cJSON_AddStringToObject(o, "error", s->error);  // last StopFailure label ("RATE LIMIT"), "" after a new turn
    cJSON_AddBoolToObject(o, "needs_terminal", s->needs_terminal);
    cJSON_AddBoolToObject(o, "next", prompts_poll_for_session(app, i) >= 0);  // DONE · NEXT? reply possible
    cJSON_AddBoolToObject(o, "focused", i == app->focus_session);
    cJSON_AddItemToArray(ss, o);
  }
  cJSON* ps = cJSON_AddArrayToObject(root, "pending");
  for (int i = 0; i < APP_MAX_PENDING; i++) {
    const pending_t* p = &app->pending[i];
    if (!p->used) continue;
    cJSON* o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "seq", p->seq);
    cJSON_AddNumberToObject(o, "req_id", p->req_id);
    cJSON_AddStringToObject(o, "kind", p->kind == PEND_PERMISSION ? "permission" : "question");
    cJSON_AddStringToObject(o, "host", app->sessions[p->session].host);
    cJSON_AddStringToObject(o, "session_id", app->sessions[p->session].id);
    cJSON_AddStringToObject(o, "tool", p->tool);
    cJSON_AddStringToObject(o, "detail", p->detail);
    cJSON_AddNumberToObject(o, "question", p->q_index);
    cJSON_AddNumberToObject(o, "cursor", p->cursor);
    cJSON_AddBoolToObject(o, "focused", app->view == VIEW_PROMPT && i == app->focus_pending);
    cJSON_AddItemToArray(ps, o);
  }
  char* s = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  return s;
}

// GET /api/v1/wifi — setup page status: no secrets (the saved password is never readable).
char* api_wifi_json(const app_t* app) {
  cJSON* root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "state", app->net_state);
  cJSON_AddStringToObject(root, "ip", app->net_ip);
  cJSON_AddStringToObject(root, "host", app->net_host);
  cJSON_AddStringToObject(root, "saved", app->wifi_ssid);
  cJSON_AddBoolToObject(root, "wifi_on", app->wifi_enabled);
  cJSON_AddStringToObject(root, "mode", app_net_mode_id(app_net_mode(app)));
  cJSON_AddStringToObject(root, "join",app->join_state);
  cJSON_AddStringToObject(root, "join_ssid", app->join_ssid);
  cJSON* nets = cJSON_AddArrayToObject(root, "networks");
  for (int i = 0; i < app->n_scan; i++) {
    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "ssid", app->scan[i].ssid);
    cJSON_AddNumberToObject(o, "rssi", app->scan[i].rssi);
    cJSON_AddBoolToObject(o, "secure", app->scan[i].secure);
    cJSON_AddItemToArray(nets, o);
  }
  char* s = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  return s;
}
