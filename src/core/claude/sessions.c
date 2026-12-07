// The Claude app's sessions: every Claude Code session that sent a hook, on any computer (host = X-Tidbyt-Host).
// Hooks in (app_on_hook) → session state; the home screen's and the STOP screen's buttons.
// Owns app->sessions, focus_session.
#include <stdio.h>
#include <string.h>

#include "core/app_internal.h"
#include "core/log.h"
#include "core/padmap.h"
#include "core/util.h"

static const char* TAG = "sessions";

#define STOP_REASON "Stopped from the Tidbyt (PS menu → STOP)"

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

int app_session_count(const app_t* app) {
  int n = 0;
  for (int i = 0; i < APP_MAX_SESSIONS; i++) n += app->sessions[i].used;
  return n;
}

session_t* sessions_focused(app_t* app) {
  return app->focus_session >= 0 && app->sessions[app->focus_session].used ? &app->sessions[app->focus_session] : NULL;
}

bool sessions_working(const session_t* s) { return s && (s->status == SESS_THINKING || s->status == SESS_TOOL); }

bool app_session_quiet(const session_t* s, uint32_t now) {
  // Signed difference: wraps cleanly at 2^32 ms (49.7 days of uptime), and a `now` slightly before the last
  // hook (a frame timed just before it arrived) means "just heard from", not "silent for 49 days".
  return s->used && (s->status == SESS_THINKING || s->status == SESS_TOOL) &&
         (int32_t)(now - s->updated_ms) > (int32_t)APP_QUIET_MS;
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

static int find_session(const app_t* app, const char* host, const char* id) {
  for (int i = 0; i < APP_MAX_SESSIONS; i++)
    if (app->sessions[i].used && !strcmp(app->sessions[i].host, host) && !strcmp(app->sessions[i].id, id)) return i;
  return -1;
}

int sessions_get_or_create(app_t* app, const char* host_in, const char* id_in, uint32_t now) {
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
      if (!prompts_for_session(app, i) && (si < 0 || app->sessions[i].updated_ms < app->sessions[si].updated_ms)) si = i;
    if (si < 0) {
      LOG_E(TAG, "session table full and every session has pending prompts");
      return -1;
    }
    LOG_W(TAG, "evicting session %s/%.8s to make room", app->sessions[si].host, app->sessions[si].id);
    menu_forget_session(app, si);  // its slot becomes another session: no menu may still point at it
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

void sessions_remove(app_t* app, int si, fx_list_t* fx) {
  for (int i = 0; i < APP_MAX_PENDING; i++)
    if (app->pending[i].used && app->pending[i].session == si)
      prompts_resolve(app, i, hook_reply_empty(), "session ended", fx);
  LOG_I(TAG, "session %s/%.8s ended", app->sessions[si].host, app->sessions[si].id);
  memset(&app->sessions[si], 0, sizeof(app->sessions[si]));
  menu_forget_session(app, si);
  if (app->focus_session == si) focus_any_session(app);
}

void sessions_cycle(app_t* app, int dir) {
  for (int step = 1; step <= APP_MAX_SESSIONS; step++) {
    int i = ((app->focus_session < 0 ? 0 : app->focus_session) + dir * step + APP_MAX_SESSIONS * 2) % APP_MAX_SESSIONS;
    if (app->sessions[i].used) {
      app->focus_session = i;
      LOG_I(TAG, "focus session %s/%.8s", app->sessions[i].host, app->sessions[i].id);
      return;
    }
  }
}

int app_set_focus(app_t* app, const char* host, const char* session_id, const char* label, uint32_t now) {
  if (!session_id || !session_id[0]) return -1;
  int si = -1;
  char sid[sizeof(app->sessions[0].id)];  // stored form (see sessions_get_or_create)
  str_copy(sid, sizeof(sid), session_id);
  for (int i = 0; i < APP_MAX_SESSIONS && si < 0; i++)  // session ids are UUIDs: unique across machines
    if (app->sessions[i].used && !strcmp(app->sessions[i].id, sid)) si = i;
  if (si < 0) si = sessions_get_or_create(app, host && host[0] ? host : "local", session_id, now);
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

// ---------------------------------------------------------------- hooks in

void app_on_hook(app_t* app, const hook_t* h, const char* host, uint32_t req_id, bool decide, uint32_t now,
                 fx_list_t* fx) {
  if (!host || !host[0]) host = "local";
  int si = sessions_get_or_create(app, host, h->session_id, now);
  if (si < 0) {
    fx_reply_json(fx, req_id, 200, hook_reply_empty());
    return;
  }
  session_t* s = &app->sessions[si];
  s->updated_ms = now;
  if (h->cwd_base[0]) str_copy(s->project, sizeof(s->project), h->cwd_base);
  LOG_I(TAG, "hook %s%s %s/%.8s tool=%s", h->event_name, decide ? " (decide)" : "", host, h->session_id, h->tool_name);

  // STOP was confirmed while this session was working: the first hook that can stop Claude does.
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
      fx_reply_json(fx, req_id, 200,
                    h->kind == HOOK_PERMISSION_REQUEST ? hook_reply_permission_deny(STOP_REASON, true)
                                                       : hook_reply_stop(h->kind, STOP_REASON));
      app_update_lightbar(app, fx);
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
  bool hold_stop = h->kind == HOOK_STOP && s->wait_for_me && !prompts_for_session(app, si);
  if (decide && h->kind == HOOK_STOP && !hold_stop) {
    // falls through to the status update below, which replies {}
    LOG_I(TAG, "Stop for %.8s: finish normally (%s)", h->session_id, s->wait_for_me ? "a prompt is already open" : "□ off");
  } else if (decide) {
    if (h->kind == HOOK_PERMISSION_REQUEST) prompts_park(app, h, si, req_id, PEND_PERMISSION, now, fx);
    else if (h->kind == HOOK_PRE_TOOL_USE && !strcmp(h->tool_name, "AskUserQuestion") && h->n_questions > 0)
      prompts_park(app, h, si, req_id, PEND_QUESTION, now, fx);
    else if (hold_stop) {  // Claude finished: hold the turn open for a quick reply
      s->tool[0] = 0;
      if (h->detail[0]) str_copy(s->detail, sizeof(s->detail), h->detail);
      if (h->background_tasks >= 0) s->bg_tasks = (int16_t)h->background_tasks;
      prompts_park(app, h, si, req_id, PEND_STOP, now, fx);
    } else {
      LOG_I(TAG, "decide endpoint got %s/%s: nothing to decide", h->event_name, h->tool_name);
      fx_reply_json(fx, req_id, 200, hook_reply_empty());
    }
    return;
  }

  bool waiting = prompts_for_session(app, si) > 0;
  if (h->permission_mode[0] && strcmp(s->mode, h->permission_mode)) {
    LOG_I(TAG, "session %.8s mode %s -> %s", s->id, s->mode[0] ? s->mode : "?", h->permission_mode);
    str_copy(s->mode, sizeof(s->mode), h->permission_mode);
  }
  if (s->mode_next[0] && !strcmp(s->mode, s->mode_next)) {  // switched some other way (shift+tab): nothing to send
    LOG_I(TAG, "session %.8s is already in %s: menu mode change dropped", s->id, s->mode);
    s->mode_next[0] = 0;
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
      fx_reply_json(fx, req_id, 200, hook_reply_empty());
      sessions_remove(app, si, fx);
      app_update_lightbar(app, fx);
      return;
    default: LOG_I(TAG, "ignoring %s", h->event_name); break;
  }
  fx_reply_json(fx, req_id, 200, hook_reply_empty());
  app_update_lightbar(app, fx);
}

// ---------------------------------------------------------------- buttons: home + STOP CLAUDE?

// Home (the focused session): □ wait-for-me, ←/→ (L1/R1) other sessions, ✕ answer the oldest prompt, ○ menu.
void claude_press_home(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  app->view = VIEW_HOME;
  session_t* fs = sessions_focused(app);
  bool working = sessions_working(fs);
  if (b == BTN_SQUARE && fs) {
    fs->wait_for_me = !fs->wait_for_me;
    LOG_I(TAG, "session %s/%.8s: wait for me when done %s", fs->host, fs->id, fs->wait_for_me ? "ON" : "off");
    fx_pad(fx, app->lightbar, fs->wait_for_me ? 120 : 40);
  } else if (b == BTN_CIRCLE) menu_open(app);  // ○ = back, always (never stops Claude)
  else if (b == BTN_LEFT || b == BTN_L1) sessions_cycle(app, -1);
  else if (b == BTN_RIGHT || b == BTN_R1) sessions_cycle(app, 1);
  else if (b == BTN_CROSS) {
    int pi = prompts_oldest(app, app->focus_session);
    if (pi < 0) pi = prompts_oldest(app, -1);
    if (pi >= 0) prompts_open(app, pi);
    else if (fs) {  // nothing to answer. Stopping Claude is never one button away: PS menu → the session → STOP
      char tip[32];
      pad_kind_t k = app_pad_kind(app);
      face_layout_t lay = app_face_layout(app, k);
      if (working) snprintf(tip, sizeof(tip), "%s = MENU", padmap_button_name(k, lay, BTN_PS));
      else snprintf(tip, sizeof(tip), "%s = WAIT FOR ME", padmap_button_name(k, lay, BTN_SQUARE));
      app_set_hint(app, !working && fs->wait_for_me ? "WAITING FOR CLAUDE" : tip, now);
    }
  }
}

// STOP CLAUDE?  ✕ stop (delivered on the session's next hook) · ○ back.
void claude_press_stop(app_t* app, button_t b, uint32_t now, fx_list_t* fx) {
  (void)now;
  session_t* fs = sessions_focused(app);
  if (b == BTN_CROSS && sessions_working(fs)) {
    fs->stop_requested = true;
    LOG_I(TAG, "STOP confirmed for %s/%.8s (delivered on its next hook)", fs->host, fs->id);
    fx_pad(fx, 0xff2030, 250);
    app->view = VIEW_HOME;
  } else if (b == BTN_CROSS || b == BTN_CIRCLE) {
    LOG_I(TAG, "stop screen: %s", b == BTN_CIRCLE ? "back, nothing stopped" : "Claude already finished");
    app->view = VIEW_HOME;
  }
}

// Forget every session; parked prompts are answered {} (the terminal asks instead). POST /api/v1/reset.
void app_clear(app_t* app, fx_list_t* fx) {
  const view_t was = app->view;
  int n = 0;
  for (int si = 0; si < APP_MAX_SESSIONS; si++)
    if (app->sessions[si].used) {
      sessions_remove(app, si, fx);  // answers that session's prompts with {}
      n++;
    }
  for (int i = 0; i < APP_MAX_PENDING; i++)  // orphans (shouldn't exist, but never leave a hook hanging)
    if (app->pending[i].used) prompts_resolve(app, i, hook_reply_empty(), "cleared", fx);
  app->view = VIEW_HOME;
  app->focus_session = app->focus_pending = -1;
  app_view_left(app, was, fx);
  LOG_I(TAG, "cleared %d session(s)", n);
  app_update_lightbar(app, fx);
}
