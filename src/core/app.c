#include "core/app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/pairing.h"
#include "core/util.h"

static const char* TAG = "app";

// ------------------------------------------------------------------ effects

static void fx_reply(fx_list_t* fx, uint32_t req_id, int status, char* body) {
  if (fx->n >= FX_MAX) {
    LOG_E(TAG, "effect list full; dropping reply for req %u", (unsigned)req_id);
    free(body);
    return;
  }
  fx_t* f = &fx->v[fx->n++];
  memset(f, 0, sizeof(*f));
  f->kind = FX_REPLY;
  f->req_id = req_id;
  f->status = status;
  f->content_type = "application/json";
  f->body = body;
  f->body_len = body ? strlen(body) : 0;
}

static void fx_pad(fx_list_t* fx, uint32_t rgb, uint16_t rumble_ms) {
  if (fx->n >= FX_MAX) return;
  fx_t* f = &fx->v[fx->n++];
  memset(f, 0, sizeof(*f));
  f->kind = FX_PAD;
  f->r = (uint8_t)(rgb >> 16);
  f->g = (uint8_t)(rgb >> 8);
  f->b = (uint8_t)rgb;
  f->rumble_ms = rumble_ms;
}

static void fx_bt_pair(fx_list_t* fx, bool on) {  // search for new controllers on/off
  if (fx->n >= FX_MAX) return;
  fx_t* f = &fx->v[fx->n++];
  memset(f, 0, sizeof(*f));
  f->kind = FX_BT_PAIR;
  f->rumble_ms = on ? 1 : 0;
}

// PAIR CONTROLLER searches only while it's on screen: however it was left (○, PS, Create, a prompt opening,
// reset), the search goes off. The shell keeps "pair open" until it sees this effect.
static void left_pair_app(app_t* app, view_t was, fx_list_t* fx) {
  if (was != VIEW_PAIR || app->view == VIEW_PAIR) return;
  fx_bt_pair(fx, false);
  LOG_I(TAG, "pair controller closed (now %s): search off", app->view == VIEW_HOME ? "home" : "elsewhere");
}

void fx_push_reply(fx_list_t* fx, uint32_t req_id, int status, const char* content_type, char* body, size_t len) {
  fx_reply(fx, req_id, status, body);
  if (fx->n && fx->v[fx->n - 1].body == body) {
    fx->v[fx->n - 1].content_type = content_type;
    fx->v[fx->n - 1].body_len = len;
  }
}

void fx_free(fx_list_t* fx) {
  for (int i = 0; i < fx->n; i++) {
    if (fx->v[i].kind == FX_WIFI && fx->v[i].body) {  // a WiFi password: wipe before freeing
      volatile char* p = fx->v[i].body;
      for (size_t k = 0; k < fx->v[i].body_len; k++) p[k] = 0;
    }
    if (fx->v[i].kind == FX_REPLY || fx->v[i].kind == FX_WIFI) free(fx->v[i].body);
    fx->v[i].body = NULL;
  }
  fx->n = 0;
}

static void fx_wifi(fx_list_t* fx, wifi_op_t op, const char* ssid, const char* password) {
  if (fx->n >= FX_MAX) {
    LOG_E(TAG, "effect list full; dropping wifi op %d", (int)op);
    return;
  }
  fx_t* f = &fx->v[fx->n++];
  memset(f, 0, sizeof(*f));
  f->kind = FX_WIFI;
  f->wifi_op = op;
  if (ssid) str_copy(f->ssid, sizeof(f->ssid), ssid);
  if (password) {
    f->body_len = strlen(password);
    f->body = malloc(f->body_len + 1);
    if (f->body) memcpy(f->body, password, f->body_len + 1);
  }
}

// ------------------------------------------------------------------ helpers

const char* app_status_name(sess_status_t s) {
  switch (s) {
    case SESS_IDLE: return "idle";
    case SESS_THINKING: return "thinking";
    case SESS_TOOL: return "tool";
    case SESS_NEEDS_YOU: return "needs_you";
    case SESS_DONE: return "done";
  }
  return "?";
}

static bool time_reached(uint32_t now, uint32_t deadline) { return (int32_t)(now - deadline) >= 0; }

int app_session_count(const app_t* app) {
  int n = 0;
  for (int i = 0; i < APP_MAX_SESSIONS; i++) n += app->sessions[i].used;
  return n;
}

int app_pending_count(const app_t* app) {
  int n = 0;
  for (int i = 0; i < APP_MAX_PENDING; i++) n += app->pending[i].used;
  return n;
}

static int session_pending_count(const app_t* app, int si) {
  int n = 0;
  for (int i = 0; i < APP_MAX_PENDING; i++) n += app->pending[i].used && app->pending[i].session == si;
  return n;
}

static int oldest_pending(const app_t* app, int session_or_minus1) {
  int best = -1;
  for (int i = 0; i < APP_MAX_PENDING; i++) {
    const pending_t* p = &app->pending[i];
    if (!p->used || (session_or_minus1 >= 0 && p->session != session_or_minus1)) continue;
    if (best < 0 || p->seq < app->pending[best].seq) best = i;
  }
  return best;
}

static uint32_t status_color(sess_status_t s) {
  switch (s) {
    case SESS_IDLE: return 0x1440ff;
    case SESS_THINKING:
    case SESS_TOOL: return 0xff8a00;
    case SESS_NEEDS_YOU: return 0xff00a0;
    case SESS_DONE: return 0x00c83c;
  }
  return 0x101010;
}

static void update_lightbar(app_t* app, fx_list_t* fx) {
  uint32_t c = 0x101030;
  if (app_pending_count(app)) c = status_color(SESS_NEEDS_YOU);
  else if (app->focus_session >= 0) c = status_color(app->sessions[app->focus_session].status);
  if (c != app->lightbar) {
    app->lightbar = c;
    fx_pad(fx, c, 0);
  }
}

static void focus_any_session(app_t* app) {
  app->focus_session = -1;
  uint32_t newest = 0;
  for (int i = 0; i < APP_MAX_SESSIONS; i++)
    if (app->sessions[i].used && (app->focus_session < 0 || app->sessions[i].updated_ms >= newest)) {
      app->focus_session = i;
      newest = app->sessions[i].updated_ms;
    }
}

static void open_prompt(app_t* app, int pi) {
  app->view = VIEW_PROMPT;
  app->focus_pending = pi;
  app->focus_session = app->pending[pi].session;
  LOG_I(TAG, "showing prompt #%u (%s %s)", (unsigned)app->pending[pi].seq,
        app->pending[pi].kind == PEND_PERMISSION ? "permission" : "question", app->pending[pi].tool);
}

// ------------------------------------------------------------------ sessions

static int find_session(const app_t* app, const char* host, const char* id) {
  for (int i = 0; i < APP_MAX_SESSIONS; i++)
    if (app->sessions[i].used && !strcmp(app->sessions[i].host, host) && !strcmp(app->sessions[i].id, id)) return i;
  return -1;
}

static int get_or_create_session(app_t* app, const char* host_in, const char* id_in, uint32_t now) {
  // Compare in stored form: a long X-Tidbyt-Host ("Christophers-MacBook-Pro") is truncated when stored, so
  // matching the raw header would never find the session again and every hook would open a new one.
  char host[sizeof(app->sessions[0].host)], id[sizeof(app->sessions[0].id)];
  str_copy(host, sizeof(host), host_in);
  str_copy(id, sizeof(id), id_in);
  int si = find_session(app, host, id);
  if (si >= 0) return si;
  for (int i = 0; i < APP_MAX_SESSIONS && si < 0; i++)
    if (!app->sessions[i].used) si = i;
  if (si < 0) {  // evict the least recently updated session that isn't waiting on you
    for (int i = 0; i < APP_MAX_SESSIONS; i++)
      if (!session_pending_count(app, i) && (si < 0 || app->sessions[i].updated_ms < app->sessions[si].updated_ms)) si = i;
    if (si < 0) {
      LOG_E(TAG, "session table full and every session has pending prompts");
      return -1;
    }
    LOG_W(TAG, "evicting session %s/%.8s to make room", app->sessions[si].host, app->sessions[si].id);
  }
  session_t* s = &app->sessions[si];
  memset(s, 0, sizeof(*s));
  s->used = true;
  str_copy(s->host, sizeof(s->host), host);
  str_copy(s->id, sizeof(s->id), id);
  s->created_ms = s->updated_ms = s->turn_ms = now;
  s->bg_tasks = -1;
  s->status = SESS_IDLE;
  LOG_I(TAG, "new session %s/%.8s (slot %d)", s->host, s->id, si);
  if (app->focus_session < 0) app->focus_session = si;
  return si;
}

// ------------------------------------------------------------------ pending (parked requests)

static void pending_release(app_t* app, int pi) {
  pending_t* p = &app->pending[pi];
  free(p->tool_input_json);
  free(p->suggestions_json);
  int si = p->session;
  memset(p, 0, sizeof(*p));
  if (si >= 0 && app->sessions[si].used && !session_pending_count(app, si) &&
      app->sessions[si].status == SESS_NEEDS_YOU)
    app->sessions[si].status = SESS_THINKING;
  if (app->view == VIEW_PROMPT && app->focus_pending == pi) {
    int next = oldest_pending(app, -1);
    if (next >= 0) open_prompt(app, next);
    else app->view = VIEW_HOME;
  }
}

// Reply (body may be NULL → no reply, the connection is gone) and free the slot.
static void resolve(app_t* app, int pi, char* body, const char* why, fx_list_t* fx) {
  pending_t* p = &app->pending[pi];
  LOG_I(TAG, "resolve #%u req=%u (%s): %s", (unsigned)p->seq, (unsigned)p->req_id, p->tool, why);
  if (body) fx_reply(fx, p->req_id, 200, body);
  pending_release(app, pi);
}

static void park(app_t* app, const hook_t* h, int si, uint32_t req_id, pend_kind_t kind, uint32_t now, fx_list_t* fx) {
  int pi = -1;
  for (int i = 0; i < APP_MAX_PENDING && pi < 0; i++)
    if (!app->pending[i].used) pi = i;
  if (pi < 0) {
    LOG_W(TAG, "pending table full; answering {} so the terminal asks instead");
    fx_reply(fx, req_id, 200, hook_reply_empty());
    return;
  }
  pending_t* p = &app->pending[pi];
  memset(p, 0, sizeof(*p));
  p->used = true;
  p->req_id = req_id;
  p->session = si;
  p->kind = kind;
  str_copy(p->tool, sizeof(p->tool), kind == PEND_STOP ? "Stop" : h->tool_name);
  str_copy(p->detail, sizeof(p->detail), h->detail);
  str_copy(p->summary, sizeof(p->summary), h->summary);
  if (h->tool_input_json) p->tool_input_json = strdup(h->tool_input_json);
  if (h->suggestions_json) p->suggestions_json = strdup(h->suggestions_json);
  p->n_questions = h->n_questions;
  memcpy(p->questions, h->questions, sizeof(p->questions));
  p->created_ms = now;
  p->deadline_ms = now + app->decide_timeout_ms;
  p->seq = ++app->seq;
  app->sessions[si].status = SESS_NEEDS_YOU;
  LOG_I(TAG, "parked #%u req=%u %s %s '%.40s' (timeout %us)", (unsigned)p->seq, (unsigned)req_id,
        kind == PEND_PERMISSION ? "permission" : kind == PEND_QUESTION ? "question" : "what next", p->tool, p->detail,
        (unsigned)(app->decide_timeout_ms / 1000));
  const view_t was = app->view;
  if (app->view != VIEW_PROMPT) open_prompt(app, pi);
  left_pair_app(app, was, fx);
  fx_pad(fx, status_color(SESS_NEEDS_YOU), 120);
  app->lightbar = status_color(SESS_NEEDS_YOU);
}

static void remove_session(app_t* app, int si, fx_list_t* fx) {
  for (int i = 0; i < APP_MAX_PENDING; i++)
    if (app->pending[i].used && app->pending[i].session == si) resolve(app, i, hook_reply_empty(), "session ended", fx);
  LOG_I(TAG, "session %s/%.8s ended", app->sessions[si].host, app->sessions[si].id);
  memset(&app->sessions[si], 0, sizeof(app->sessions[si]));
  if (app->focus_session == si) focus_any_session(app);
}

// ------------------------------------------------------------------ public API

#define STOP_REASON "Stopped from the Tidbyt (PS menu → STOP)"

static const quick_reply_t QUICK_REPLIES[] = {
    {"KEEP GOING", "Keep going."},
    {"RUN THE TESTS", "Run the tests and fix anything that fails."},
    {"COMMIT IT", "Commit this work with a clear commit message."},
    {"EXPLAIN", "Briefly explain what you just did and what is left, in a few sentences."},
    {"THAT'S ALL", NULL},
};
#define N_QUICK_REPLIES ((int)(sizeof(QUICK_REPLIES) / sizeof(QUICK_REPLIES[0])))

bool app_session_quiet(const session_t* s, uint32_t now) {
  // Signed difference: wraps cleanly at 2^32 ms (49.7 days of uptime), and a `now` slightly before the last
  // hook (a frame timed just before it arrived) means "just heard from", not "silent for 49 days".
  return s->used && (s->status == SESS_THINKING || s->status == SESS_TOOL) &&
         (int32_t)(now - s->updated_ms) > (int32_t)APP_QUIET_MS;
}

int app_set_focus(app_t* app, const char* host, const char* session_id, const char* label, uint32_t now) {
  if (!session_id || !session_id[0]) return -1;
  int si = -1;
  char sid[sizeof(app->sessions[0].id)];  // stored form (see get_or_create_session)
  str_copy(sid, sizeof(sid), session_id);
  for (int i = 0; i < APP_MAX_SESSIONS && si < 0; i++)  // session ids are UUIDs: unique across machines
    if (app->sessions[i].used && !strcmp(app->sessions[i].id, sid)) si = i;
  if (si < 0) si = get_or_create_session(app, host && host[0] ? host : "local", session_id, now);
  if (si < 0) return -1;
  session_t* s = &app->sessions[si];
  // upper-case (the font has no lower case), trim, keep it short enough to read across the room
  int n = 0;
  while (*label == ' ') label++;
  for (; *label && n < APP_FOCUS_MAX; label++) {
    char c = *label;
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    if (c < 32 || c > 126) continue;
    s->focus[n++] = c;
  }
  while (n > 0 && s->focus[n - 1] == ' ') n--;
  s->focus[n] = 0;
  s->updated_ms = now;
  if (n) LOG_I(TAG, "session %s/%.8s focus = '%s'", s->host, s->id, s->focus);
  else LOG_I(TAG, "session %s/%.8s focus cleared (spinner words again)", s->host, s->id);
  return si;
}

int app_quick_replies(const quick_reply_t** out) {
  *out = QUICK_REPLIES;
  return N_QUICK_REPLIES;
}

void app_init(app_t* app, uint32_t now_ms) {
  memset(app, 0, sizeof(*app));
  app->focus_session = -1;
  app->focus_pending = -1;
  app->decide_timeout_ms = APP_DEFAULT_DECIDE_TIMEOUT_MS;
  app->boot_ms = now_ms;
  str_copy(app->transport, sizeof(app->transport), "sim");
  for (int k = 0; k < PAD_KIND_COUNT; k++) app->face_layout[k] = (uint8_t)padmap_default_layout((pad_kind_t)k);
  LOG_I(TAG, "app init (max %d sessions, %d pending)", APP_MAX_SESSIONS, APP_MAX_PENDING);
  app->menu_sel_at = -1;
}

void app_on_hook(app_t* app, const hook_t* h, const char* host, uint32_t req_id, bool decide, uint32_t now,
                 fx_list_t* fx) {
  if (!host || !host[0]) host = "local";
  int si = get_or_create_session(app, host, h->session_id, now);
  if (si < 0) {
    fx_reply(fx, req_id, 200, hook_reply_empty());
    return;
  }
  session_t* s = &app->sessions[si];
  s->updated_ms = now;
  if (h->cwd_base[0]) str_copy(s->project, sizeof(s->project), h->cwd_base);
  LOG_I(TAG, "hook %s%s %s/%.8s tool=%s", h->event_name, decide ? " (decide)" : "", host, h->session_id, h->tool_name);

  // ○ was pressed while this session was working: the first hook that can stop Claude does.
  if (s->stop_requested) {
    bool can_stop = h->kind == HOOK_PRE_TOOL_USE || h->kind == HOOK_POST_TOOL_USE ||
                    h->kind == HOOK_POST_TOOL_USE_FAILURE || h->kind == HOOK_PERMISSION_REQUEST;
    if (can_stop) {
      s->stop_requested = false;
      s->stop_outcome = STOP_DONE;
      s->status = SESS_IDLE;
      s->tool[0] = 0;
      str_copy(s->detail, sizeof(s->detail), "stopped from the Tidbyt");
      LOG_I(TAG, "STOP delivered to %s/%.8s via %s", host, h->session_id, h->event_name);
      fx_pad(fx, 0xff2030, 450);  // strong buzz: it really stopped
      fx_reply(fx, req_id, 200,
               h->kind == HOOK_PERMISSION_REQUEST ? hook_reply_permission_deny(STOP_REASON, true)
                                                  : hook_reply_stop(h->kind, STOP_REASON));
      update_lightbar(app, fx);
      return;
    }
    if (h->kind == HOOK_USER_PROMPT_SUBMIT || h->kind == HOOK_STOP || h->kind == HOOK_SESSION_END) {
      // Hooks only fire around tool calls: a reply that is just text finishes before a stop can land.
      LOG_W(TAG, "stop for %.8s NOT delivered: %s came first (no tool call to stop at)", h->session_id, h->event_name);
      s->stop_requested = false;
      s->stop_outcome = STOP_TOO_LATE;
      fx_pad(fx, 0x3ddc84, 80);  // gentle tick: finished first
    }
  }

  // Stop arrives on /hooks/decide; it is only held when you pressed □ ("wait for me") on that session.
  bool hold_stop = h->kind == HOOK_STOP && s->wait_for_me && !session_pending_count(app, si);
  if (decide && h->kind == HOOK_STOP && !hold_stop) {
    // falls through to the status update below, which replies {}
    LOG_I(TAG, "Stop for %.8s: finish normally (%s)", h->session_id, s->wait_for_me ? "a prompt is already open" : "□ off");
  } else if (decide) {
    if (h->kind == HOOK_PERMISSION_REQUEST) park(app, h, si, req_id, PEND_PERMISSION, now, fx);
    else if (h->kind == HOOK_PRE_TOOL_USE && !strcmp(h->tool_name, "AskUserQuestion") && h->n_questions > 0)
      park(app, h, si, req_id, PEND_QUESTION, now, fx);
    else if (hold_stop) {  // Claude finished: hold the turn open for a quick reply
      s->tool[0] = 0;
      if (h->detail[0]) str_copy(s->detail, sizeof(s->detail), h->detail);
      if (h->background_tasks >= 0) s->bg_tasks = (int16_t)h->background_tasks;
      park(app, h, si, req_id, PEND_STOP, now, fx);
    } else {
      LOG_I(TAG, "decide endpoint got %s/%s: nothing to decide", h->event_name, h->tool_name);
      fx_reply(fx, req_id, 200, hook_reply_empty());
    }
    return;
  }

  bool waiting = session_pending_count(app, si) > 0;
  if (h->permission_mode[0] && strcmp(s->mode, h->permission_mode)) {
    LOG_I(TAG, "session %.8s mode %s -> %s", s->id, s->mode[0] ? s->mode : "?", h->permission_mode);
    str_copy(s->mode, sizeof(s->mode), h->permission_mode);
  }
  if (h->background_tasks >= 0) s->bg_tasks = (int16_t)h->background_tasks;
  switch (h->kind) {
    case HOOK_SESSION_START:
      s->status = SESS_IDLE;
      str_copy(s->detail, sizeof(s->detail), "ready");
      break;
    case HOOK_USER_PROMPT_SUBMIT:
      s->status = waiting ? SESS_NEEDS_YOU : SESS_THINKING;
      s->turn_ms = now;
      s->stop_outcome = STOP_NONE;
      s->tool[0] = 0;
      str_copy(s->detail, sizeof(s->detail), h->detail);
      break;
    case HOOK_PRE_TOOL_USE:
      if (!waiting) s->status = SESS_TOOL;
      str_copy(s->tool, sizeof(s->tool), h->tool_name);
      // the session screen shows Claude's short description when there is one; prompts keep the real command
      str_copy(s->detail, sizeof(s->detail), h->summary[0] ? h->summary : h->detail);
      break;
    case HOOK_POST_TOOL_USE:
    case HOOK_POST_TOOL_USE_FAILURE:
      if (!waiting) s->status = SESS_THINKING;
      break;
    case HOOK_NOTIFICATION:
      if (!strcmp(h->notification_type, "idle_prompt")) {
        s->status = SESS_IDLE;
        str_copy(s->detail, sizeof(s->detail), h->detail[0] ? h->detail : "waiting for you");
      }
      break;
    case HOOK_STOP:
      if (!waiting) s->status = SESS_DONE;
      s->tool[0] = 0;
      if (h->detail[0]) str_copy(s->detail, sizeof(s->detail), h->detail);
      break;
    case HOOK_SUBAGENT_START: s->subagents++; break;
    case HOOK_SUBAGENT_STOP:
      if (s->subagents) s->subagents--;
      break;
    case HOOK_SESSION_END:
      fx_reply(fx, req_id, 200, hook_reply_empty());
      remove_session(app, si, fx);
      update_lightbar(app, fx);
      return;
    default: LOG_I(TAG, "ignoring %s", h->event_name); break;
  }
  fx_reply(fx, req_id, 200, hook_reply_empty());
  update_lightbar(app, fx);
}

static void cycle_session(app_t* app, int dir) {
  for (int step = 1; step <= APP_MAX_SESSIONS; step++) {
    int i = ((app->focus_session < 0 ? 0 : app->focus_session) + dir * step + APP_MAX_SESSIONS * 2) % APP_MAX_SESSIONS;
    if (app->sessions[i].used) {
      app->focus_session = i;
      LOG_I(TAG, "focus session %s/%.8s", app->sessions[i].host, app->sessions[i].id);
      return;
    }
  }
}

static void cycle_pending(app_t* app, int dir) {
  // order pending by seq and move to the neighbour of the focused one
  int cur = app->focus_pending, best = -1;
  for (int i = 0; i < APP_MAX_PENDING; i++) {
    const pending_t* p = &app->pending[i];
    if (!p->used || i == cur) continue;
    bool after = dir > 0 ? p->seq > app->pending[cur].seq : p->seq < app->pending[cur].seq;
    if (!after) continue;
    if (best < 0 || (dir > 0 ? p->seq < app->pending[best].seq : p->seq > app->pending[best].seq)) best = i;
  }
  if (best >= 0) open_prompt(app, best);
}

static void finish_question(app_t* app, int pi, fx_list_t* fx) {
  pending_t* p = &app->pending[pi];
  static char answers[HOOK_MAX_QUESTIONS][HOOK_MAX_OPTIONS * 50];  // static: small task stack
  memset(answers, 0, sizeof(answers));
  const char* ptrs[HOOK_MAX_QUESTIONS];
  for (int q = 0; q < p->n_questions; q++) {
    answers[q][0] = 0;
    for (int o = 0; o < p->questions[q].n_options; o++) {
      if (!(p->chosen[q] & (1u << o))) continue;
      if (answers[q][0]) strncat(answers[q], ", ", sizeof(answers[q]) - strlen(answers[q]) - 1);
      strncat(answers[q], p->questions[q].options[o], sizeof(answers[q]) - strlen(answers[q]) - 1);
    }
    ptrs[q] = answers[q];
    LOG_I(TAG, "answer q%d '%.40s' = '%s'", q + 1, p->questions[q].text, answers[q]);
  }
  char* body = hook_reply_question(p->tool_input_json, ptrs, p->n_questions);
  resolve(app, pi, body ? body : hook_reply_empty(), "answered from controller", fx);
}

int app_permission_buttons(const pending_t* p) { return p->suggestions_json ? 3 : 2; }

bool app_always_is_accept_edits(const pending_t* p) {
  return p->suggestions_json && strstr(p->suggestions_json, "\"setMode\"") && strstr(p->suggestions_json, "\"acceptEdits\"");
}

perm_button_t app_permission_button(const pending_t* p, int i) {
  if (p->suggestions_json) return i == 0 ? PB_YES : i == 1 ? PB_ALWAYS : PB_NO;
  return i == 0 ? PB_YES : PB_NO;
}

// DONE · WHAT NEXT?  ↑/↓ choose, ✕ send; △ / ○ / THAT'S ALL = let Claude finish.
static void press_quick_reply(app_t* app, int pi, button_t b, fx_list_t* fx) {
  pending_t* p = &app->pending[pi];
  session_t* s = &app->sessions[p->session];
  int n = N_QUICK_REPLIES;
  if (b == BTN_UP || b == BTN_LEFT) p->cursor = (uint8_t)((p->cursor + n - 1) % n);
  else if (b == BTN_DOWN || b == BTN_RIGHT) p->cursor = (uint8_t)((p->cursor + 1) % n);
  else if (b == BTN_L1 || b == BTN_R1) cycle_pending(app, b == BTN_R1 ? 1 : -1);
  else if (b == BTN_CROSS && QUICK_REPLIES[p->cursor].instruction) {
    const quick_reply_t* q = &QUICK_REPLIES[p->cursor];
    char reason[200];
    snprintf(reason, sizeof(reason), "From the Tidbyt controller: %s", q->instruction);
    s->status = SESS_THINKING;
    s->stop_outcome = STOP_NONE;
    str_copy(s->detail, sizeof(s->detail), q->label);
    resolve(app, pi, hook_reply_continue(reason), q->label, fx);
    fx_pad(fx, app->lightbar, 60);
  } else if (b == BTN_CROSS || b == BTN_TRIANGLE) {
    s->status = SESS_DONE;
    resolve(app, pi, hook_reply_empty(), "that's all → Claude finishes", fx);
  }
}

bool app_answer_permission(app_t* app, uint32_t seq, bool allow, uint32_t now, fx_list_t* fx) {
  app->now_ms = now;
  for (int pi = 0; pi < APP_MAX_PENDING; pi++) {
    pending_t* p = &app->pending[pi];
    if (!p->used || p->seq != seq) continue;
    if (p->kind != PEND_PERMISSION) {
      LOG_W(TAG, "web answer for #%u refused: not a yes/no permission (answer it on the Tidbyt)", (unsigned)seq);
      return false;
    }
    if (allow) resolve(app, pi, hook_reply_permission_allow(NULL), "allow (web page)", fx);
    else resolve(app, pi, hook_reply_permission_deny("Denied from the Tidbyt web page", false), "deny (web page)", fx);
    fx_pad(fx, app->lightbar, allow ? 60 : 200);
    return true;
  }
  LOG_W(TAG, "web answer for #%u: no such prompt (already answered?)", (unsigned)seq);
  return false;
}

static void press_prompt(app_t* app, button_t b, uint32_t held, fx_list_t* fx) {
  int pi = app->focus_pending;
  pending_t* p = &app->pending[pi];
  if (b == BTN_CIRCLE) {  // ○ = back: the prompt stays waiting (marked ! in Home), nothing is answered
    app->view = VIEW_HOME;
    LOG_I(TAG, "back from prompt #%u; it stays waiting", (unsigned)p->seq);
    return;
  }
  if (p->kind == PEND_STOP) {
    press_quick_reply(app, pi, b, fx);
    return;
  }
  if (b == BTN_L1 || b == BTN_R1) {
    cycle_pending(app, b == BTN_R1 ? 1 : -1);
    return;
  }
  if (p->kind == PEND_PERMISSION) {
    // On-screen buttons YES · ALWAYS (only when Claude Code offered a rule) · NO; ←/→ move the underline,
    // ✕ presses the underlined one. Shortcuts: △ = NO, R2+✕ = ALWAYS.
    int n = app_permission_buttons(p);
    perm_button_t pick = PB_NONE;
    if (b == BTN_LEFT || b == BTN_UP) p->cursor = (uint8_t)((p->cursor + n - 1) % n);
    else if (b == BTN_RIGHT || b == BTN_DOWN) p->cursor = (uint8_t)((p->cursor + 1) % n);
    else if (b == BTN_TRIANGLE) pick = PB_NO;
    else if (b == BTN_CROSS) pick = (held & BTN_R2) && p->suggestions_json ? PB_ALWAYS : app_permission_button(p, p->cursor);
    if (b == BTN_LEFT || b == BTN_RIGHT || b == BTN_UP || b == BTN_DOWN)
      LOG_I(TAG, "prompt #%u focus → %d", (unsigned)p->seq, p->cursor);
    if (pick == PB_YES || pick == PB_ALWAYS) {
      resolve(app, pi, hook_reply_permission_allow(pick == PB_ALWAYS ? p->suggestions_json : NULL),
              pick == PB_ALWAYS ? "ALWAYS allow" : "allow", fx);
      fx_pad(fx, app->lightbar, 60);
    } else if (pick == PB_NO) {
      resolve(app, pi, hook_reply_permission_deny("Denied from the Tidbyt controller", false), "deny", fx);
      fx_pad(fx, app->lightbar, 200);
    }
    return;
  }
  // question
  hook_question_t* q = &p->questions[p->q_index];
  int n = q->n_options > 0 ? q->n_options : 1;
  switch (b) {
    case BTN_UP: p->cursor = (uint8_t)((p->cursor + n - 1) % n); break;
    case BTN_DOWN: p->cursor = (uint8_t)((p->cursor + 1) % n); break;
    case BTN_CROSS:
      if (q->multi) {
        p->chosen[p->q_index] ^= (uint8_t)(1u << p->cursor);
        break;
      }
      p->chosen[p->q_index] = (uint8_t)(1u << p->cursor);
      // single-select advances immediately
      __attribute__((fallthrough));
    case BTN_SQUARE:
      if (b == BTN_SQUARE && !(q->multi && p->chosen[p->q_index])) break;
      if (++p->q_index >= p->n_questions) finish_question(app, pi, fx);
      else p->cursor = 0;
      break;
    case BTN_TRIANGLE: resolve(app, pi, hook_reply_empty(), "declined (△) → terminal will ask", fx); break;
    default: break;
  }
}

const char* app_view_name(view_t v) {
  switch (v) {
    case VIEW_HOME: return "home";
    case VIEW_PROMPT: return "prompt";
    case VIEW_MENU: return "menu";
    case VIEW_DIAG: return "diag";
    case VIEW_SETUP: return "setup";
    case VIEW_STOP: return "stop";
    case VIEW_SNAKE: return "snake";
    case VIEW_PAIR: return "pair";
    case VIEW_NET: return "network";
    case VIEW_BOOT: return "boot";
    case VIEW_COMPUTERS: return "computers";
    case VIEW_PADSET: return "controller_settings";
    case VIEW_LANDER: return "lander";
    case VIEW_DUSTRUN: return "dustrun";
  }
  return "?";
}

int app_menu_items(const app_t* app, menu_item_t* out, int max) {
  int n = 0;
  for (int i = 0; i < APP_MAX_SESSIONS && n < max; i++)
    if (app->sessions[i].used) out[n++] = (menu_item_t){.kind = MENU_SESSION, .session = i};
  // STOP: only here, only for the session you're looking at, only while it works (then a confirm screen).
  const session_t* fs = app->focus_session >= 0 && app->sessions[app->focus_session].used ? &app->sessions[app->focus_session] : NULL;
  if (fs && (fs->status == SESS_THINKING || fs->status == SESS_TOOL) && !fs->stop_requested && n < max)
    out[n++] = (menu_item_t){.kind = MENU_STOP_SESSION, .session = app->focus_session};
  if (n < max) out[n++] = (menu_item_t){.kind = MENU_APP_CONTROLLER, .session = -1};
  if (n < max) out[n++] = (menu_item_t){.kind = MENU_APP_PAIR, .session = -1};
  if (n < max) out[n++] = (menu_item_t){.kind = MENU_APP_SNAKE, .session = -1};
  if (n < max) out[n++] = (menu_item_t){.kind = MENU_APP_LANDER, .session = -1};  // games together; settings stay last
  if (n < max) out[n++] = (menu_item_t){.kind = MENU_APP_DUSTRUN, .session = -1};
  if (n < max) out[n++] = (menu_item_t){.kind = MENU_APP_COMPUTERS, .session = -1};
  if (app->net_state[0] && n < max) out[n++] = (menu_item_t){.kind = MENU_INFO_NETWORK, .session = -1};  // ✕ = WiFi setup
  if (n < max) out[n++] = (menu_item_t){.kind = MENU_APP_PADSET, .session = -1};
  return n;
}

void app_set_network(app_t* app, const char* state, const char* ip, const char* host) {
  if (!state) state = "";
  if (!ip) ip = "";
  if (!host) host = "";
  if (!strcmp(app->net_state, state) && !strcmp(app->net_ip, ip) && !strcmp(app->net_host, host)) return;
  LOG_I(TAG, "network %s -> %s%s%s", app->net_state[0] ? app->net_state : "-", state[0] ? state : "-", ip[0] ? " " : "", ip);
  bool was_setup = !strcmp(app->net_state, "setup"), is_setup = !strcmp(state, "setup");
  if (is_setup && !was_setup && app->view != VIEW_PROMPT) {
    app->view = VIEW_SETUP;  // show the setup network + password the moment it's up
    LOG_I(TAG, "WiFi setup is on: showing the setup screen");
  } else if (was_setup && !is_setup && app->view == VIEW_SETUP) {
    app->view = VIEW_HOME;   // joined (the home screen shows the new address) or setup cancelled
  }
  str_copy(app->net_state, sizeof(app->net_state), state);
  str_copy(app->net_ip, sizeof(app->net_ip), ip);
  str_copy(app->net_host, sizeof(app->net_host), host);
}

void app_set_setup(app_t* app, const char* setup_ssid, const char* setup_pass, const char* setup_ip,
                   const char* wifi_ssid, const char* join_state, const char* join_ssid) {
  if (strcmp(app->join_state, join_state ? join_state : ""))
    LOG_I(TAG, "wifi join %s -> %s (%s)", app->join_state[0] ? app->join_state : "-", join_state && join_state[0] ? join_state : "-",
          join_ssid && join_ssid[0] ? join_ssid : "-");
  if (strcmp(app->wifi_ssid, wifi_ssid ? wifi_ssid : ""))
    LOG_I(TAG, "saved WiFi network: '%s'", wifi_ssid && wifi_ssid[0] ? wifi_ssid : "(none)");
  str_copy(app->setup_ssid, sizeof(app->setup_ssid), setup_ssid ? setup_ssid : "");
  str_copy(app->setup_pass, sizeof(app->setup_pass), setup_pass ? setup_pass : "");
  str_copy(app->setup_ip, sizeof(app->setup_ip), setup_ip ? setup_ip : "");
  str_copy(app->wifi_ssid, sizeof(app->wifi_ssid), wifi_ssid ? wifi_ssid : "");
  str_copy(app->join_state, sizeof(app->join_state), join_state ? join_state : "");
  str_copy(app->join_ssid, sizeof(app->join_ssid), join_ssid ? join_ssid : "");
}

void app_set_scan(app_t* app, int n, const char* const* ssid, const int8_t* rssi, const bool* secure) {
  if (n > APP_SCAN_MAX) n = APP_SCAN_MAX;
  if (n < 0) n = 0;
  for (int i = 0; i < n; i++) {
    str_copy(app->scan[i].ssid, sizeof(app->scan[i].ssid), ssid[i]);
    app->scan[i].rssi = rssi[i];
    app->scan[i].secure = secure[i];
  }
  if (n != app->n_scan) LOG_I(TAG, "wifi scan: %d network(s)", n);
  app->n_scan = n;
}

void app_wifi_setup(app_t* app, bool on, fx_list_t* fx) {
  LOG_I(TAG, "WiFi setup %s requested", on ? "ON" : "OFF");
  fx_wifi(fx, on ? WIFI_SETUP_ON : WIFI_SETUP_OFF, NULL, NULL);
  if (on) app->view = VIEW_SETUP;
  else if (app->view == VIEW_SETUP) app->view = VIEW_MENU;
}

void app_wifi_join(app_t* app, const char* ssid, const char* password, fx_list_t* fx) {
  LOG_I(TAG, "WiFi join requested for '%s' (password %s, not logged)", ssid, password && password[0] ? "given" : "empty");
  str_copy(app->join_ssid, sizeof(app->join_ssid), ssid);
  str_copy(app->join_state, sizeof(app->join_state), "joining");
  fx_wifi(fx, WIFI_JOIN, ssid, password ? password : "");
}

static void set_hint(app_t* app, const char* text, uint32_t now) {
  str_copy(app->hint, sizeof(app->hint), text);
  app->hint_until = now + 2500;
  LOG_I(TAG, "hint: %s", text);
}

int app_menu_resolve(const app_t* app, const menu_item_t* items, int n) {
  if (n <= 0) return 0;
  int cur = app->menu_cursor < 0 ? 0 : app->menu_cursor >= n ? n - 1 : app->menu_cursor;
  if (app->menu_sel_at < 0 || app->menu_sel_at != app->menu_cursor) return cur;
  if (cur < n && items[cur].kind == app->menu_sel.kind && items[cur].session == app->menu_sel.session) return cur;
  for (int i = 0; i < n; i++)
    if (items[i].kind == app->menu_sel.kind && items[i].session == app->menu_sel.session) return i;
  return cur;  // the item is gone (e.g. its session ended): stay on the same row
}

static void menu_remember(app_t* app, const menu_item_t* items, int n) {
  if (app->menu_cursor < 0 || app->menu_cursor >= n) return;
  app->menu_sel = items[app->menu_cursor];
  app->menu_sel_at = app->menu_cursor;
}

static void open_menu(app_t* app) {
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(app, items, APP_MENU_MAX);
  app->menu_cursor = 0;
  for (int i = 0; i < n; i++)
    if (items[i].kind == MENU_SESSION && items[i].session == app->focus_session) app->menu_cursor = i;
  app->view = VIEW_MENU;
  menu_remember(app, items, n);
  LOG_I(TAG, "menu open (%d items, cursor %d)", n, app->menu_cursor);
}

static void press_menu(app_t* app, button_t b, fx_list_t* fx) {
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(app, items, APP_MENU_MAX);
  int was = app->menu_cursor;
  app->menu_cursor = app_menu_resolve(app, items, n);  // rows may have moved since the last press
  if (app->menu_cursor != was) LOG_I(TAG, "menu: rows moved, selection follows its item (%d → %d)", was, app->menu_cursor);
  if (b == BTN_UP) app->menu_cursor = (app->menu_cursor + n - 1) % n;
  else if (b == BTN_DOWN) app->menu_cursor = (app->menu_cursor + 1) % n;
  menu_remember(app, items, n);
  if (b == BTN_CIRCLE) app->view = VIEW_HOME;
  else if (b == BTN_CROSS) {
    const menu_item_t* it = &items[app->menu_cursor];
    if (it->kind == MENU_APP_CONTROLLER) {
      app->view = VIEW_DIAG;
      LOG_I(TAG, "menu → controller test");
    } else if (it->kind == MENU_APP_PAIR) {
      app->view = VIEW_PAIR;
      app->pair_since = app->now_ms;
      app->forget_armed = false;
      fx_bt_pair(fx, true);
      LOG_I(TAG, "menu → pair controller: searching");
    } else if (it->kind == MENU_APP_SNAKE) {
      if (!app->snake.len || app->snake.state == SNAKE_DEAD) snake_reset(&app->snake, app->snake.rng ^ 0x5eed1234u ^ app->now_ms);
      else if (app->snake.state == SNAKE_PLAYING) app->snake.state = SNAKE_PAUSED;  // resume where you left it
      app->view = VIEW_SNAKE;
      LOG_I(TAG, "menu → snake (score %d)", app->snake.score);
    } else if (it->kind == MENU_APP_LANDER) {
      lander_t* g = &app->lander;
      if (!g->level || (g->state == LANDER_CRASHED && g->ships <= 0)) lander_reset(g, g->rng ^ 0x1a2d3e5u ^ app->now_ms);
      else if (g->state == LANDER_PLAYING) g->state = LANDER_PAUSED;  // resume where you left it (OPTIONS goes on)
      app->view = VIEW_LANDER;
      LOG_I(TAG, "menu → lander (level %d, score %d, %s)", g->level, g->score, g->state == LANDER_PAUSED ? "paused" : "ready");
    } else if (it->kind == MENU_APP_DUSTRUN) {
      dustrun_t* g = &app->dustrun;
      if (!g->lap || g->state == DUSTRUN_FINISHED || g->state == DUSTRUN_TIMEUP) dustrun_reset(g, g->rng ^ 0x2d57c3a9u ^ app->now_ms);
      else dustrun_pause(g);  // resume where you left it (OPTIONS / ✕ goes on)
      app->view = VIEW_DUSTRUN;
      LOG_I(TAG, "menu → dustrun (lap %d, %s)", g->lap, g->state == DUSTRUN_PAUSED ? "paused" : "title");
    } else if (it->kind == MENU_STOP_SESSION) {
      app->focus_session = it->session;
      app->view = VIEW_STOP;  // STOP CLAUDE?  ✕ stop · ○ back
      LOG_I(TAG, "menu → stop screen for %s/%.8s", app->sessions[it->session].host, app->sessions[it->session].id);
    } else if (it->kind == MENU_APP_COMPUTERS) {
      app->view = VIEW_COMPUTERS;
      app->computers_cursor = 0;
      app->computers_armed = false;
      LOG_I(TAG, "menu → computers (%d approved)", pair_client_count(app));
    } else if (it->kind == MENU_APP_PADSET) {
      app->view = VIEW_PADSET;
      pad_kind_t k = app_pad_kind(app);
      LOG_I(TAG, "menu → controller settings (%s%s, layout %s)", padmap_kind_id(k), app->pad.connected ? "" : ", not connected",
            padmap_layout_name(k, app_face_layout(app, k)));
    } else if (it->kind == MENU_INFO_NETWORK) {
      // Info only. The phone setup network is parked (§4a): it pauses the controller and phones can't join it
      // reliably; WiFi comes from the Mac over USB (tb.py wifi).
      LOG_I(TAG, "menu → NETWORK info (wifi=%s ip=%s)", app->net_state, app->net_ip[0] ? app->net_ip : "-");
      app->view = VIEW_NET;
    } else {
      app->focus_session = it->session;
      app->view = VIEW_HOME;
      int pi = oldest_pending(app, it->session);
      LOG_I(TAG, "menu → session %s/%.8s%s", app->sessions[it->session].host, app->sessions[it->session].id,
            pi >= 0 ? " (has a prompt)" : "");
      if (pi >= 0) open_prompt(app, pi);
    }
  }
}

// ------------------------------------------------------------------ controllers (kinds, layouts, settings)

pad_kind_t app_pad_kind(const app_t* app) {
  return app->pad.kind < PAD_KIND_COUNT ? (pad_kind_t)app->pad.kind : PAD_KIND_OTHER;
}

face_layout_t app_face_layout(const app_t* app, pad_kind_t kind) {
  if ((unsigned)kind >= PAD_KIND_COUNT) kind = PAD_KIND_OTHER;
  return app->face_layout[kind] == FACE_CONFIRM_RIGHT ? FACE_CONFIRM_RIGHT : FACE_CONFIRM_BOTTOM;
}

void app_set_face_layout(app_t* app, pad_kind_t kind, face_layout_t layout) {
  if ((unsigned)kind >= PAD_KIND_COUNT) {
    LOG_W(TAG, "face layout for unknown controller kind %d ignored", (int)kind);
    return;
  }
  app->face_layout[kind] = layout == FACE_CONFIRM_RIGHT ? FACE_CONFIRM_RIGHT : FACE_CONFIRM_BOTTOM;
  LOG_I(TAG, "face layout %s = %s (saved setting)", padmap_kind_id(kind), padmap_layout_name(kind, layout));
}

void app_on_pad_press(app_t* app, pad_kind_t kind, uint32_t raw, uint32_t raw_held, uint32_t now, fx_list_t* fx) {
  if ((unsigned)kind >= PAD_KIND_COUNT) kind = PAD_KIND_OTHER;
  face_layout_t layout = app_face_layout(app, kind);
  uint32_t b = padmap_to_roles(kind, layout, raw), held = padmap_to_roles(kind, layout, raw_held) | b;
  if (b != raw) LOG_I(TAG, "%s press 0x%05x → role 0x%05x (%s)", padmap_kind_id(kind), (unsigned)raw, (unsigned)b,
                      padmap_layout_name(kind, layout));
  // TODO(one controller per session): with several controllers, `kind` + a controller slot would pick the
  // session this press answers (planning.md). Today there is one controller and presses go to the app.
  for (uint32_t bit = 1; b; bit <<= 1)  // a role map is one bit → one bit, but stay safe if that ever changes
    if (b & bit) {
      b &= ~bit;
      app_on_press(app, (button_t)bit, held, now, fx);
    }
}

// CONTROLLER SETTINGS: the connected controller's name + kind; ←/→ (or △) flips which face button confirms,
// saved per controller kind. The d-pad and △ never swap, so you can't lose the way back. ○ = back to the menu.
static void press_padset(app_t* app, button_t b, fx_list_t* fx) {
  pad_kind_t k = app_pad_kind(app);
  if (b == BTN_CIRCLE) {
    open_menu(app);
    return;
  }
  if (b != BTN_LEFT && b != BTN_RIGHT && b != BTN_TRIANGLE) return;
  face_layout_t now_l = app_face_layout(app, k);
  face_layout_t next = now_l == FACE_CONFIRM_RIGHT ? FACE_CONFIRM_BOTTOM : FACE_CONFIRM_RIGHT;
  app->face_layout[k] = (uint8_t)next;
  LOG_I(TAG, "controller settings: %s confirm button %s → %s (%s = yes, %s = back)", padmap_kind_id(k),
        padmap_layout_name(k, now_l), padmap_layout_name(k, next), padmap_button_name(k, next, BTN_CROSS),
        padmap_button_name(k, next, BTN_CIRCLE));
  if (fx->n < FX_MAX) {
    fx_t* f = &fx->v[fx->n++];
    memset(f, 0, sizeof(*f));
    f->kind = FX_PAD_LAYOUT;
    f->pad_kind = (uint8_t)k;
    f->face_layout = (uint8_t)next;
  } else {
    LOG_E(TAG, "effect list full; face layout for %s not saved", padmap_kind_id(k));
  }
  fx_pad(fx, app->lightbar, 60);  // a tick (rumble on any controller that has it)
}

void app_on_press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  const view_t was = app->view;
  app->now_ms = now;
  app->held = held;
  LOG_I(TAG, "press 0x%05x held=0x%05x view=%s", (unsigned)b, (unsigned)held, app_view_name(app->view));
  if (pair_waiting(app)) {  // CONNECT <computer>? is on top of everything: ✕ yes, ○ no
    pair_press(app, b, now, fx);
    return;
  }
  if (b == BTN_PS) {
    open_menu(app);
  } else if (b == BTN_CREATE) {  // shortcut: controller test on/off
    app->view = app->view == VIEW_DIAG ? VIEW_HOME : VIEW_DIAG;
    LOG_I(TAG, "controller test %s", app->view == VIEW_DIAG ? "on" : "off");
  } else if (app->view == VIEW_PROMPT && app->focus_pending >= 0 && app->pending[app->focus_pending].used) {
    press_prompt(app, b, held, fx);
  } else if (app->view == VIEW_MENU) {
    press_menu(app, b, fx);
  } else if (app->view == VIEW_STOP) {
    session_t* fs = app->focus_session >= 0 && app->sessions[app->focus_session].used ? &app->sessions[app->focus_session] : NULL;
    if (b == BTN_CROSS && fs && (fs->status == SESS_THINKING || fs->status == SESS_TOOL)) {
      fs->stop_requested = true;
      LOG_I(TAG, "STOP confirmed for %s/%.8s (delivered on its next hook)", fs->host, fs->id);
      fx_pad(fx, 0xff2030, 250);
      app->view = VIEW_HOME;
    } else if (b == BTN_CROSS || b == BTN_CIRCLE) {
      LOG_I(TAG, "stop screen: %s", b == BTN_CIRCLE ? "back, nothing stopped" : "Claude already finished");
      app->view = VIEW_HOME;
    }
  } else if (app->view == VIEW_BOOT) {
    app->view = VIEW_HOME;  // a connected controller pressed something: skip the countdown
    LOG_I(TAG, "pairing window skipped");
  } else if (app->view == VIEW_NET) {
    if (b == BTN_CIRCLE) open_menu(app);
  } else if (app->view == VIEW_COMPUTERS) {
    // Approved computers: ↑/↓ select, △ then △ removes the selected one, ○ back.
    int idx[APP_MAX_CLIENTS], n = 0;
    for (int i = 0; i < APP_MAX_CLIENTS; i++)
      if (app->clients[i].used) idx[n++] = i;
    if (app->computers_cursor >= n) app->computers_cursor = n ? n - 1 : 0;
    if (b == BTN_CIRCLE) {
      app->computers_armed = false;
      open_menu(app);
    } else if (b == BTN_TRIANGLE && n && !app->computers_armed) {
      app->computers_armed = true;
      LOG_I(TAG, "computers: remove '%s'? (△ again)", app->clients[idx[app->computers_cursor]].name);
    } else if (b == BTN_TRIANGLE && n) {
      app->computers_armed = false;
      pair_forget(app, idx[app->computers_cursor], fx);
      if (app->computers_cursor > 0 && app->computers_cursor >= n - 1) app->computers_cursor--;
    } else {
      app->computers_armed = false;
      if (n && b == BTN_UP) app->computers_cursor = (app->computers_cursor + n - 1) % n;
      if (n && b == BTN_DOWN) app->computers_cursor = (app->computers_cursor + 1) % n;
    }
  } else if (app->view == VIEW_PAIR) {
    if (b == BTN_TRIANGLE && !app->forget_armed) {
      app->forget_armed = true;
      LOG_I(TAG, "pair controller: forget-all armed (△ again to confirm)");
    } else if (b == BTN_TRIANGLE) {
      app->forget_armed = false;
      app->forgot_at = now;
      if (fx->n < FX_MAX) {
        fx_t* f = &fx->v[fx->n++];
        memset(f, 0, sizeof(*f));
        f->kind = FX_BT_FORGET;
      }
      LOG_I(TAG, "pair controller: FORGET ALL controllers");
    } else if (app->forget_armed && b != BTN_CIRCLE) {
      app->forget_armed = false;  // any other button cancels
      LOG_I(TAG, "pair controller: forget-all cancelled");
    } else if (b == BTN_CIRCLE) {  // ○ = done (search off below, like every other way out)
      LOG_I(TAG, "pair controller: done");
      open_menu(app);
    }
  } else if (app->view == VIEW_SNAKE) {
    if (b == BTN_CIRCLE) {  // ○ = back to the menu; the game pauses
      if (app->snake.state == SNAKE_PLAYING) app->snake.state = SNAKE_PAUSED;
      LOG_I(TAG, "snake → menu (score %d)", app->snake.score);
      open_menu(app);
    } else {
      snake_press(&app->snake, b, now);
    }
  } else if (app->view == VIEW_LANDER) {
    if (b == BTN_CIRCLE) {  // ○ = back to the menu; the game pauses
      if (app->lander.state == LANDER_PLAYING) {
        app->lander.state = LANDER_PAUSED;
        app->lander.thrusting = false;
      }
      LOG_I(TAG, "lander → menu (level %d, score %d)", app->lander.level, app->lander.score);
      open_menu(app);
    } else {
      lander_press(&app->lander, b, now);
    }
  } else if (app->view == VIEW_DUSTRUN) {
    if (b == BTN_CIRCLE) {  // ○ = back to the menu; the race pauses
      dustrun_pause(&app->dustrun);
      LOG_I(TAG, "dustrun → menu (lap %d)", app->dustrun.lap);
      open_menu(app);
    } else {
      dustrun_press(&app->dustrun, b, now);
    }
  } else if (app->view == VIEW_PADSET) {
    press_padset(app, b, fx);
  } else if (app->view == VIEW_DIAG) {
    // Controller test: every button (○ too) is just being tested. Only PS (or Create) leaves.
  } else if (app->view == VIEW_SETUP) {
    if (b == BTN_CIRCLE) {  // ○ closes the app = the setup network goes away (radio too, if nothing is saved)
      if (strcmp(app->join_state, "joining")) app_wifi_setup(app, false, fx);
      else {
        LOG_I(TAG, "leaving the setup screen mid-join; setup closes when the join finishes");
        app->view = VIEW_MENU;
      }
    }
  } else {
    app->view = VIEW_HOME;
    session_t* fs = app->focus_session >= 0 && app->sessions[app->focus_session].used ? &app->sessions[app->focus_session] : NULL;
    bool working = fs && (fs->status == SESS_THINKING || fs->status == SESS_TOOL);
    if (b == BTN_SQUARE && fs) {
      fs->wait_for_me = !fs->wait_for_me;
      LOG_I(TAG, "session %s/%.8s: wait for me when done %s", fs->host, fs->id, fs->wait_for_me ? "ON" : "off");
      fx_pad(fx, app->lightbar, fs->wait_for_me ? 120 : 40);
    } else if (b == BTN_CIRCLE) open_menu(app);  // ○ = back, always (never stops Claude)
    else if (b == BTN_LEFT || b == BTN_L1) cycle_session(app, -1);
    else if (b == BTN_RIGHT || b == BTN_R1) cycle_session(app, 1);
    else if (b == BTN_CROSS) {
      int pi = oldest_pending(app, app->focus_session);
      if (pi < 0) pi = oldest_pending(app, -1);
      if (pi >= 0) open_prompt(app, pi);
      else if (fs) {  // nothing to answer. Stopping Claude is never one button away: PS menu → STOP <PROJECT>
        char tip[32];
        pad_kind_t k = app_pad_kind(app);
        face_layout_t lay = app_face_layout(app, k);
        if (working) snprintf(tip, sizeof(tip), "%s = MENU", padmap_button_name(k, lay, BTN_PS));
        else snprintf(tip, sizeof(tip), "%s = WAIT FOR ME", padmap_button_name(k, lay, BTN_SQUARE));
        set_hint(app, !working && fs->wait_for_me ? "WAITING FOR CLAUDE" : tip, now);
      }
    }
  }
  left_pair_app(app, was, fx);
  update_lightbar(app, fx);
}

void app_boot_window(app_t* app, uint32_t now, uint32_t ms, bool show) {
  if (show) app->view = VIEW_BOOT;
  app->boot_until = (now + ms) | 1;  // 0 = no window
  app->boot_window_ms = ms ? ms : 1;
  LOG_I(TAG, "power-on pairing window: %ums, %s", (unsigned)ms,
        show ? "PAIR? countdown (never paired)" : "searching quietly (paired controllers reconnect with PS)");
}

bool app_boot_searching(const app_t* app, uint32_t now) {
  return app->boot_until && !time_reached(now, app->boot_until) && !app->pad.connected;
}

void app_on_tick(app_t* app, uint32_t now, fx_list_t* fx) {
  app->now_ms = now;
  pair_tick(app, now);
  if (app->hint[0] && time_reached(now, app->hint_until)) {  // expired: drop it, so it can't come back at wrap
    LOG_I(TAG, "hint expired: %s", app->hint);
    app->hint[0] = 0;
  }
  if (app->boot_until && (time_reached(now, app->boot_until) || app->pad.connected)) {
    LOG_I(TAG, "pairing window over (%s)", app->pad.connected ? "controller connected" : "time up");
    app->boot_until = 0;
    if (app->view == VIEW_BOOT) app->view = VIEW_HOME;
  }
  // A prompt or PS took the screen mid-game: the game pauses (the menu row says PAUSED; nothing runs unseen).
  if (app->view != VIEW_SNAKE && app->snake.state == SNAKE_PLAYING) {
    app->snake.state = SNAKE_PAUSED;
    LOG_I(TAG, "snake paused: left the screen (%s)", app_view_name(app->view));
  }
  if (app->view != VIEW_LANDER && app->lander.state == LANDER_PLAYING) {
    app->lander.state = LANDER_PAUSED;
    app->lander.thrusting = false;
    LOG_I(TAG, "lander paused: left the screen (%s)", app_view_name(app->view));
  }
  if (app->view != VIEW_DUSTRUN && dustrun_running(&app->dustrun)) {
    dustrun_pause(&app->dustrun);
    LOG_I(TAG, "dustrun paused: left the screen (%s)", app_view_name(app->view));
  }
  if (app->view == VIEW_SNAKE) {
    int r = snake_tick(&app->snake, now);
    if (r > 0) fx_pad(fx, app->lightbar, 30);       // tiny tick when it eats
    else if (r < 0) fx_pad(fx, 0xff2030, 300);      // thud on a crash
  }
  if (app->view == VIEW_LANDER) {
    // Hold to burn: a real controller reports what is held (roles, through its face layout) + the left stick.
    // Keyboard / API presses carry no release, so the game pulses them instead (held 0).
    uint32_t held = 0;
    int stick = 0;
    if (app->pad.connected) {
      pad_kind_t k = app_pad_kind(app);
      held = padmap_to_roles(k, app_face_layout(app, k), app->pad.buttons);
      stick = app->pad.lx < -PAD_AXIS_MAX / 2 ? -1 : app->pad.lx > PAD_AXIS_MAX / 2 ? 1 : 0;
    }
    lander_set_held(&app->lander, held, stick, now);
    int ev = lander_tick(&app->lander, now);
    if (ev & LANDER_EV_CRASHED) fx_pad(fx, 0xff2030, 350);         // crash: a thud
    else if (ev & LANDER_EV_LANDED) fx_pad(fx, 0x3ddc84, 140);     // landed: a soft bump
    else if (ev & LANDER_EV_THRUST) fx_pad(fx, app->lightbar, 25); // engine lights: a tick
  }
  if (app->view == VIEW_DUSTRUN) {
    // Hold to drive: held roles (through the face layout), the left stick and the analog triggers.
    // Keyboard / API presses carry no release, so the game pulses them instead (all 0).
    uint32_t held = 0;
    int stick = 0, r2 = 0, l2 = 0;
    if (app->pad.connected) {
      pad_kind_t k = app_pad_kind(app);
      held = padmap_to_roles(k, app_face_layout(app, k), app->pad.buttons);
      stick = app->pad.lx;
      r2 = app->pad.r2;
      l2 = app->pad.l2;
    }
    dustrun_set_held(&app->dustrun, held, stick, r2, l2, now);
    int ev = dustrun_tick(&app->dustrun, now);
    if (ev & (DUSTRUN_EV_CRASH | DUSTRUN_EV_SCENERY)) fx_pad(fx, 0xff2030, 300);   // a hit: a thud
    else if (ev & DUSTRUN_EV_TIMEUP) fx_pad(fx, 0xff2030, 450);                    // game over: a long buzz
    else if (ev & DUSTRUN_EV_FINISH) fx_pad(fx, 0x3ddc84, 400);                    // the flag
    else if (ev & (DUSTRUN_EV_CHECKPOINT | DUSTRUN_EV_LAP)) fx_pad(fx, 0x3ddc84, 120);  // more time
    else if (ev & DUSTRUN_EV_GO) fx_pad(fx, app->lightbar, 90);
    else if (ev & DUSTRUN_EV_LIGHT) fx_pad(fx, app->lightbar, 30);
    else if (ev & DUSTRUN_EV_SAND) fx_pad(fx, app->lightbar, 45);                  // the sand: a grumble
  }
  for (int i = 0; i < APP_MAX_PENDING; i++)
    if (app->pending[i].used && time_reached(now, app->pending[i].deadline_ms))
      resolve(app, i, hook_reply_empty(), "device timeout → terminal will ask", fx);
  update_lightbar(app, fx);
}

void app_clear(app_t* app, fx_list_t* fx) {
  const view_t was = app->view;
  int n = 0;
  for (int si = 0; si < APP_MAX_SESSIONS; si++)
    if (app->sessions[si].used) {
      remove_session(app, si, fx);  // answers that session's prompts with {}
      n++;
    }
  for (int i = 0; i < APP_MAX_PENDING; i++)  // orphans (shouldn't exist, but never leave a hook hanging)
    if (app->pending[i].used) resolve(app, i, hook_reply_empty(), "cleared", fx);
  app->view = VIEW_HOME;
  app->focus_session = app->focus_pending = -1;
  left_pair_app(app, was, fx);
  LOG_I(TAG, "cleared %d session(s)", n);
  update_lightbar(app, fx);
}

void app_on_request_closed(app_t* app, uint32_t req_id, uint32_t now, fx_list_t* fx) {
  (void)now;
  for (int i = 0; i < APP_MAX_PENDING; i++)
    if (app->pending[i].used && app->pending[i].req_id == req_id) {
      LOG_I(TAG, "client closed parked req=%u (answered elsewhere?)", (unsigned)req_id);
      resolve(app, i, NULL, "client went away", fx);
    }
  update_lightbar(app, fx);
}
