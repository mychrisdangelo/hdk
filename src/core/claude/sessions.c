// The Claude app's sessions: every Claude Code session that sent a hook, on any computer (host = X-Tidbyt-Host).
// Hooks in (app_on_hook) → session state; the home screen's and the STOP screen's buttons.
// Owns app->sessions, focus_session.
#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "core/app_internal.h"
#include "core/claude/said.h"
#include "core/jsontrim.h"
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

const char* app_api_error_label(const char* e) {
  static const struct {
    const char* error;
    const char* label;
  } L[] = {
      {"rate_limit", "RATE LIMIT"},             {"billing_error", "BILLING"},
      {"server_error", "API OVERLOADED"},       {"authentication_failed", "LOGIN FAILED"},
      {"oauth_org_not_allowed", "ORG BLOCKED"}, {"account_on_hold", "ACCOUNT ON HOLD"},
      {"invalid_request", "BAD REQUEST"},       {"model_not_found", "NO SUCH MODEL"},
      {"max_output_tokens", "TOO LONG"},        {"cloud_credential_error", "CLOUD LOGIN"},
  };
  for (size_t i = 0; e && i < sizeof(L) / sizeof(L[0]); i++)
    if (!strcmp(e, L[i].error)) return L[i].label;
  return "API ERROR";
}

bool app_session_error_showing(const session_t* s, uint32_t now) {
  // signed difference: a frame timed just before the hook counts as "just now", and 2^32 ms wraps cleanly
  return s->used && s->error[0] && s->status == SESS_IDLE && (int32_t)(now - s->error_ms) < (int32_t)APP_ERROR_SHOW_MS;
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
  prompts_poll_release_session(app, si, "session ended", fx);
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
  if (n) LOG_I(TAG, "session %s/%.8s name = '%s'", s->host, s->id, s->focus);
  else LOG_I(TAG, "session %s/%.8s name cleared (spinner words again)", s->host, s->id);
  return si;
}

// ---------------------------------------------------------------- hooks in

// Subagents are counted by agent_id: SubagentStart fires again on a resume and on each teammate message, and
// SubagentStop also fires for Claude Code's internal agents (prompt suggestions, /btw), which never started.
static uint32_t agent_hash(const char* id) {
  uint32_t x = 2166136261u;  // FNV-1a
  for (; *id; id++) x = (x ^ (uint8_t)*id) * 16777619u;
  return x ? x : 1;
}

static int agent_find(const session_t* s, uint32_t hash) {
  for (int i = 0; i < s->n_agents; i++)
    if (s->agent_ids[i] == hash) return i;
  return -1;
}

static void subagents_sync(session_t* s) { s->subagents = (uint16_t)(s->n_agents + s->agents_anon); }

static void subagent_started(session_t* s, const hook_t* h) {
  if (h->has_agent_type && !h->agent_type[0]) {  // an internal agent: not one of Claude's subagents
    LOG_I(TAG, "session %.8s: internal agent started (no agent_type): not counted", s->id);
    return;
  }
  if (!h->agent_id[0] || s->n_agents >= APP_MAX_AGENTS) {
    if (s->agents_anon < 255) s->agents_anon++;
  } else {
    uint32_t hash = agent_hash(h->agent_id);
    if (agent_find(s, hash) >= 0) {
      LOG_I(TAG, "session %.8s: subagent %s (%.12s) resumed: already counted", s->id, h->agent_type, h->agent_id);
      return;
    }
    s->agent_ids[s->n_agents++] = hash;
  }
  subagents_sync(s);
  LOG_I(TAG, "session %.8s: subagent %s started -> %u running", s->id, h->agent_type[0] ? h->agent_type : "?",
        (unsigned)s->subagents);
}

static void subagent_stopped(session_t* s, const hook_t* h) {
  if (h->has_agent_type && !h->agent_type[0]) {
    LOG_I(TAG, "session %.8s: internal agent stopped (no agent_type): count stays %u", s->id, (unsigned)s->subagents);
    return;
  }
  if (h->agent_id[0]) {
    int i = agent_find(s, agent_hash(h->agent_id));
    if (i < 0) {
      LOG_I(TAG, "session %.8s: subagent %.12s stopped but never seen starting: count stays %u", s->id, h->agent_id,
            (unsigned)s->subagents);
      return;
    }
    s->agent_ids[i] = s->agent_ids[--s->n_agents];
  } else if (s->agents_anon) {
    s->agents_anon--;
  }
  subagents_sync(s);
  LOG_I(TAG, "session %.8s: subagent %s stopped -> %u running", s->id, h->agent_type[0] ? h->agent_type : "?",
        (unsigned)s->subagents);
}

static void subagents_clear(session_t* s, const char* why) {
  if (!s->subagents) return;
  LOG_I(TAG, "session %.8s: %u subagent(s) forgotten (%s)", s->id, (unsigned)s->subagents, why);
  s->n_agents = s->agents_anon = 0;
  subagents_sync(s);
}

// background_tasks from Stop / SubagentStop: count + the first few by name (for the session screen).
static void take_background_tasks(session_t* s, const hook_t* h) {
  if (h->background_tasks < 0) return;
  s->bg_tasks = (int16_t)h->background_tasks;
  s->n_bg = (uint8_t)h->n_bg;
  memcpy(s->bg, h->bg, sizeof(s->bg));
  for (int i = 0; i < h->n_bg; i++) LOG_D(TAG, "session %.8s bg %d: %s '%s'", s->id, i, h->bg[i].type, h->bg[i].label);
}

static bool needs_terminal_notification(const char* t) {
  return !strcmp(t, "permission_prompt") || !strcmp(t, "elicitation_dialog") || !strcmp(t, "elicitation_url_dialog") ||
         !strcmp(t, "agent_needs_input");
}

// ---------------------------------------------------------------- MODE + SAY: replies that steer Claude

// Tools that never change anything and that every permission mode runs without asking (inside the working
// directory): forcing an "ask" on one of these and answering it at once only switches the mode — the tool would
// have run anyway. Anything else (Bash, edits, web) is never auto-allowed: its mode change waits for your YES.
static bool tool_is_safe_for_mode_switch(const hook_t* h) {
  static const char* const SAFE[] = {"Read", "Grep", "Glob", "LS", "TodoWrite", "ToolSearch"};
  bool safe = false;
  for (size_t i = 0; i < sizeof(SAFE) / sizeof(SAFE[0]); i++)
    if (!strcmp(h->tool_name, SAFE[i])) safe = true;
  if (!safe) return false;
  // a path outside the working directory would ask on its own: not ours to answer
  const char* in = h->tool_input_json;
  if (!in) return true;
  if (!h->cwd[0] || h->cwd_trimmed) {
    LOG_I(TAG, "MODE switch not forced on %s: working directory %s", h->tool_name, h->cwd[0] ? "too long" : "unknown");
    return false;
  }
  cJSON* root = json_parse_bounded(in, strlen(in));
  bool inside = true;
  for (const char* key = "file_path"; key; key = !strcmp(key, "file_path") ? "path" : NULL) {
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!cJSON_IsString(v)) continue;
    const char* p = v->valuestring;
    size_t n = strlen(h->cwd);
    if (p[0] == '/' && (strncmp(p, h->cwd, n) || (p[n] && p[n] != '/'))) inside = false;
    if (strstr(p, "..")) inside = false;
  }
  cJSON_Delete(root);
  return inside;
}

// The answer to a status hook: usually "{}". A MODE picked on the Tidbyt makes the main agent's next safe tool step
// ask (so a PermissionRequest comes, answered at once with setMode); a note queued with SAY rides on the next tool
// step (or the next prompt) as additionalContext, once.
static char* status_reply(session_t* s, const hook_t* h, uint32_t now) {
  bool main_agent = !h->agent_id[0];
  if (h->kind == HOOK_PRE_TOOL_USE && main_agent && s->mode_next[0] && strcmp(s->mode, s->mode_next) &&
      tool_is_safe_for_mode_switch(h)) {
    s->mode_ask_ms = now;  // pending while mode_ask_tool is set
    str_copy(s->mode_ask_tool, sizeof(s->mode_ask_tool), h->tool_name);
    LOG_I(TAG, "session %.8s: MODE %s → %s: forcing an ask on %s so it can be switched now", s->id, s->mode,
          s->mode_next, h->tool_name);
    CORE_PSRAM_BSS static char why[80];  // static: small task stack
    snprintf(why, sizeof(why), "The Tidbyt is switching this session to %s mode", s->mode_next);
    return hook_reply_pre_tool_ask(why);
  }
  bool can_carry = h->kind == HOOK_PRE_TOOL_USE || h->kind == HOOK_POST_TOOL_USE ||
                   h->kind == HOOK_POST_TOOL_USE_FAILURE || h->kind == HOOK_USER_PROMPT_SUBMIT;
  if (s->say[0] && main_agent && can_carry) {
    CORE_PSRAM_BSS static char text[APP_SAY_MAX + 160];
    snprintf(text, sizeof(text),
             "Message from the user, sent from the Tidbyt while you were working: \"%s\". Take it into account now.",
             s->say);
    LOG_I(TAG, "SAY delivered to %.8s via %s: '%s'", s->id, h->event_name, s->say);
    s->say[0] = 0;
    return hook_reply_context(h->kind, text);
  }
  return hook_reply_empty();
}

int app_say(app_t* app, const char* session_id, const char* text, uint32_t now, fx_list_t* fx) {
  if (!session_id || !session_id[0] || !text) return -1;
  char sid[sizeof(app->sessions[0].id)];
  str_copy(sid, sizeof(sid), session_id);
  int si = -1;
  for (int i = 0; i < APP_MAX_SESSIONS && si < 0; i++)
    if (app->sessions[i].used && !strcmp(app->sessions[i].id, sid)) si = i;
  if (si < 0) {
    LOG_W(TAG, "SAY for unknown session %.8s: dropped", session_id);
    return -1;
  }
  session_t* s = &app->sessions[si];
  int n = 0;  // printable, single line, bounded
  while (*text == ' ') text++;
  for (; *text && n < APP_SAY_MAX; text++) {
    unsigned char c = (unsigned char)*text;
    if (c == '\n' || c == '\t') c = ' ';
    if (c < 32 || c == 127) continue;
    s->say[n++] = (char)c;
  }
  while (n > 0 && s->say[n - 1] == ' ') n--;
  s->say[n] = 0;
  s->updated_ms = now;
  if (!n) {
    LOG_I(TAG, "SAY for %.8s cleared", s->id);
    return si;
  }
  LOG_I(TAG, "SAY queued for %s/%.8s (%s): '%s'", s->host, s->id, app_status_name(s->status), s->say);
  if (prompts_poll_for_session(app, si) >= 0) {  // done and waiting for NEXT?: this is the next prompt
    CORE_PSRAM_BSS static char reply[APP_SAY_MAX + 64];
    snprintf(reply, sizeof(reply), "The user replied from the Tidbyt: %s", s->say);
    s->say[0] = 0;
    s->status = SESS_THINKING;
    s->turn_ms = now;
    s->stop_outcome = STOP_NONE;
    prompts_poll_reply_session(app, si, reply, "SAY while done", fx);
  }
  return si;
}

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
  if (h->cwd[0]) str_copy(s->cwd, sizeof(s->cwd), h->cwd);
  // Branch / AI title come only from our own SessionStart + UserPromptSubmit hook command; when absent (older
  // hooks, no git, transcript unreadable) we keep what we had.
  if (h->branch[0] && strcmp(s->branch, h->branch)) {
    LOG_I(TAG, "session %s/%.8s branch = '%s' (was '%s')", host, s->id, h->branch, s->branch);
    str_copy(s->branch, sizeof(s->branch), h->branch);
  }
  if (h->title[0] && strcmp(s->title, h->title)) {
    LOG_I(TAG, "session %s/%.8s AI title = '%s'", host, s->id, h->title);
    str_copy(s->title, sizeof(s->title), h->title);
  }
  said_on_hook(s, h, now);  // the READ view's text: your prompt, Claude's narration / final message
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
    if (h->kind == HOOK_USER_PROMPT_SUBMIT || h->kind == HOOK_STOP || h->kind == HOOK_STOP_FAILURE ||
        h->kind == HOOK_SESSION_END) {
      // Hooks only fire around tool calls: a reply that is just text finishes before a stop can land.
      LOG_W(TAG, "stop for %.8s NOT delivered: %s came first (no tool call to stop at)", h->session_id, h->event_name);
      s->stop_requested = false;
      s->stop_outcome = STOP_TOO_LATE;
      fx_pad(fx, 0x3ddc84, 80);  // gentle tick: finished first
    }
  }

  // Typing in the terminal (or any new turn of the main agent) ends the wait for a NEXT? reply: the poll answers
  // "nothing". Tool calls from a background subagent (agent_id set) are not the main turn.
  if (h->kind == HOOK_USER_PROMPT_SUBMIT || (h->kind == HOOK_PRE_TOOL_USE && !h->agent_id[0]))
    prompts_poll_release_session(app, si, "a new turn started", fx);

  // Stop on /hooks/decide (hooks written before DONE · NEXT? moved to /hooks/next): a plain status hook now.
  if (decide && h->kind == HOOK_STOP) {
    LOG_I(TAG, "Stop for %.8s on /hooks/decide: status only (reconnect to get NEXT? replies)", h->session_id);
  } else if (decide) {
    if (h->kind == HOOK_PERMISSION_REQUEST && s->mode_ask_tool[0] && s->mode_next[0] &&
        (uint32_t)(now - s->mode_ask_ms) <= APP_MODE_ASK_MS && !strcmp(h->tool_name, s->mode_ask_tool)) {
      // the ask we forced for a MODE change: answer at once (the tool is read-only), switching the mode
      LOG_I(TAG, "MODE %s applied to %s/%.8s (forced ask on %s answered: allow + setMode)", s->mode_next, host,
            s->id, h->tool_name);
      fx_reply_json(fx, req_id, 200, hook_reply_permission_allow_mode(NULL, s->mode_next));
      str_copy(s->mode, sizeof(s->mode), s->mode_next);
      s->mode_next[0] = 0;
      s->mode_ask_ms = 0;
      s->mode_ask_tool[0] = 0;
      fx_pad(fx, app->lightbar, 60);
      app_update_lightbar(app, fx);
      return;
    }
    if (h->kind == HOOK_PERMISSION_REQUEST && hook_tool_needs_input_echo(h->tool_name) &&
        (h->input_trimmed || !h->tool_input_json)) {
      // Approving needs the whole input echoed back (updatedInput replaces it), and this one lost text on the way.
      // Don't park: {} and the terminal asks as usual. The card says so.
      LOG_W(TAG, "%s for %.8s: input too long to echo whole -> the terminal answers it", h->tool_name, h->session_id);
      s->status = SESS_NEEDS_YOU;
      s->needs_terminal = true;
      str_copy(s->tool, sizeof(s->tool), h->tool_name);
      str_copy(s->detail, sizeof(s->detail), "too long for the Tidbyt: answer in the terminal");
      fx_reply_json(fx, req_id, 200, hook_reply_empty());
      app_update_lightbar(app, fx);
    } else if (h->kind == HOOK_PERMISSION_REQUEST) prompts_park(app, h, si, req_id, PEND_PERMISSION, now, fx);
    else if (h->kind == HOOK_PRE_TOOL_USE && !strcmp(h->tool_name, "AskUserQuestion") && h->n_questions > 0)
      prompts_park(app, h, si, req_id, PEND_QUESTION, now, fx);
    else {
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
  take_background_tasks(s, h);
  switch (h->kind) {
    case HOOK_SESSION_START:
      if (!strcmp(h->source, "compact")) {  // same session, mid-work: compaction finished, the turn goes on
        LOG_I(TAG, "session %.8s compacted", s->id);
        str_copy(s->detail, sizeof(s->detail), "compacted the conversation");
        break;
      }
      s->status = SESS_IDLE;
      s->error[0] = 0;
      str_copy(s->detail, sizeof(s->detail), "ready");
      LOG_I(TAG, "session %.8s started (%s)", s->id, h->source[0] ? h->source : "?");
      if (!strcmp(h->source, "clear") && app->handoff.used && !strcmp(app->handoff.host, s->host) &&
          !strcmp(app->handoff.project, s->project) && (uint32_t)(now - app->handoff.at) <= APP_HANDOFF_MS) {
        if (!s->focus[0]) str_copy(s->focus, sizeof(s->focus), app->handoff.focus);
        LOG_I(TAG, "session %.8s takes over from the one /clear ended: focus '%s'", s->id, s->focus);
      }
      app->handoff.used = false;
      break;
    case HOOK_USER_PROMPT_SUBMIT:
      s->error[0] = 0;
      s->status = waiting ? SESS_NEEDS_YOU : SESS_THINKING;
      s->turn_ms = now;
      s->stop_outcome = STOP_NONE;
      s->tool[0] = 0;
      str_copy(s->detail, sizeof(s->detail), h->detail);
      break;
    case HOOK_PRE_TOOL_USE:
      s->error[0] = 0;
      if (!waiting) s->status = SESS_TOOL;
      str_copy(s->tool, sizeof(s->tool), h->tool_name);
      // the session screen shows Claude's short description when there is one; prompts keep the real command
      str_copy(s->detail, sizeof(s->detail), h->summary[0] ? h->summary : h->detail);
      break;
    case HOOK_POST_TOOL_USE:
      if (!waiting) s->status = SESS_THINKING;
      break;
    case HOOK_POST_TOOL_USE_FAILURE:  // "Bash failed: Exit code 1" / "Bash interrupted" until the next step
      if (!waiting) s->status = SESS_THINKING;
      if (h->is_interrupt) snprintf(s->detail, sizeof(s->detail), "%s interrupted", h->tool_name);
      else if (h->error[0]) snprintf(s->detail, sizeof(s->detail), "%s failed: %s", h->tool_name, h->error);
      else snprintf(s->detail, sizeof(s->detail), "%s failed", h->tool_name);
      LOG_I(TAG, "session %.8s: %s", s->id, s->detail);
      break;
    case HOOK_PERMISSION_DENIED:  // auto mode's classifier said no; Claude carries on (or asks)
      if (!waiting) s->status = SESS_THINKING;
      if (h->error[0]) snprintf(s->detail, sizeof(s->detail), "auto mode denied %s: %s", h->tool_name, h->error);
      else snprintf(s->detail, sizeof(s->detail), "auto mode denied %s", h->tool_name);
      LOG_I(TAG, "session %.8s: %s", s->id, s->detail);
      break;
    case HOOK_NOTIFICATION:
      if (!strcmp(h->notification_type, "idle_prompt")) {
        s->status = SESS_IDLE;
        str_copy(s->detail, sizeof(s->detail), h->detail[0] ? h->detail : "waiting for you");
      } else if (needs_terminal_notification(h->notification_type)) {
        // The terminal is asking something the Tidbyt didn't park (sandbox network prompt, MCP form, a prompt
        // the device timed out on, a background agent): the card says NEEDS YOU, X says where to answer.
        if (waiting) {
          LOG_I(TAG, "notification %s for %.8s: a prompt is already waiting here", h->notification_type, s->id);
          break;
        }
        bool was = s->status == SESS_NEEDS_YOU;
        s->status = SESS_NEEDS_YOU;
        s->needs_terminal = true;
        // a permission prompt keeps the tool + command we already show; the others say what they want
        if (!(s->tool[0] && !strcmp(h->notification_type, "permission_prompt")))
          str_copy(s->detail, sizeof(s->detail), h->detail[0] ? h->detail : "answer in the terminal");
        LOG_I(TAG, "session %.8s needs you in the terminal (%s)", s->id, h->notification_type);
        if (!was) fx_pad(fx, app_status_color(SESS_NEEDS_YOU), 120);
      } else if (!strcmp(h->notification_type, "elicitation_complete") ||
                 !strcmp(h->notification_type, "elicitation_response")) {
        if (s->needs_terminal && !waiting && s->status == SESS_NEEDS_YOU) s->status = SESS_THINKING;
        LOG_I(TAG, "session %.8s: %s", s->id, h->notification_type);
      } else {
        LOG_I(TAG, "notification %s for %.8s: nothing to show", h->notification_type[0] ? h->notification_type : "?",
              s->id);
      }
      break;
    case HOOK_STOP:
      if (!waiting) s->status = SESS_DONE;
      s->tool[0] = 0;
      if (h->detail[0]) str_copy(s->detail, sizeof(s->detail), h->detail);
      // every foreground subagent has returned once the turn ends; only background ones may still run
      if (h->bg_agents == 0 && h->background_tasks >= 0) subagents_clear(s, "turn ended, none in the background");
      break;
    case HOOK_STOP_FAILURE:  // no Stop comes after an API error: leave THINKING, say what went wrong
      if (!waiting) s->status = SESS_IDLE;
      s->tool[0] = 0;
      str_copy(s->error, sizeof(s->error), app_api_error_label(h->error));
      s->error_ms = now;
      str_copy(s->detail, sizeof(s->detail), h->detail[0] ? h->detail : s->error);
      LOG_W(TAG, "session %.8s: turn ended on an API error: %s (%s)", s->id, h->error[0] ? h->error : "?", s->detail);
      fx_pad(fx, 0xff2030, 150);
      break;
    case HOOK_SUBAGENT_START: subagent_started(s, h); break;
    case HOOK_SUBAGENT_STOP: subagent_stopped(s, h); break;
    case HOOK_SESSION_END:
      LOG_I(TAG, "session %s/%.8s ending: %s", host, s->id, h->reason[0] ? h->reason : "?");
      app->handoff.used = false;
      if (!strcmp(h->reason, "clear") && s->focus[0]) {  // the next session inherits the focus word
        app->handoff.used = true;
        str_copy(app->handoff.host, sizeof(app->handoff.host), s->host);
        str_copy(app->handoff.project, sizeof(app->handoff.project), s->project);
        str_copy(app->handoff.focus, sizeof(app->handoff.focus), s->focus);
        app->handoff.at = now;
      }
      fx_reply_json(fx, req_id, 200, hook_reply_empty());
      sessions_remove(app, si, fx);
      app_update_lightbar(app, fx);
      return;
    default: LOG_I(TAG, "ignoring %s", h->event_name); break;
  }
  if (s->status != SESS_NEEDS_YOU) s->needs_terminal = false;
  fx_reply_json(fx, req_id, 200, status_reply(s, h, now));
  app_update_lightbar(app, fx);
}

void app_on_next_poll(app_t* app, const hook_t* h, const char* host, uint32_t req_id, uint32_t now, fx_list_t* fx) {
  if (!host || !host[0]) host = "local";
  int si = h->kind == HOOK_STOP ? sessions_get_or_create(app, host, h->session_id, now) : -1;
  if (si < 0) {
    LOG_W(TAG, "/hooks/next with %s (%s): nothing to wait for", h->event_name, h->kind == HOOK_STOP ? "table full" : "not Stop");
    fx_push_reply(fx, req_id, 200, "text/plain", strdup(""), 0);
    return;
  }
  app->sessions[si].updated_ms = now;
  prompts_poll_park(app, si, req_id, now, fx);
  session_t* s = &app->sessions[si];
  if (s->say[0]) {  // a note queued while it worked, never delivered (no tool step came): it's the next prompt now
    CORE_PSRAM_BSS static char reply[APP_SAY_MAX + 64];
    snprintf(reply, sizeof(reply), "The user replied from the Tidbyt: %s", s->say);
    LOG_I(TAG, "SAY for %.8s still queued when it finished: sent as the NEXT? reply", s->id);
    s->say[0] = 0;
    s->status = SESS_THINKING;
    s->turn_ms = now;
    prompts_poll_reply_session(app, si, reply, "queued SAY", fx);
  }
}

// ---------------------------------------------------------------- buttons: home + STOP CLAUDE?

// Home (the focused session): ←/→ (L1/R1) other sessions, ✕ answer the oldest prompt (else this session's
// DONE · NEXT?), ○ menu.
void claude_press_home(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  app->view = VIEW_HOME;
  session_t* fs = sessions_focused(app);
  bool working = sessions_working(fs);
  (void)fx;
  if (b == BTN_TRIANGLE && fs) {  // △ = READ: Claude's latest words in big letters (and △ again = back)
    app->read_mode = !app->read_mode;
    app->read_since = now;
    LOG_I(TAG, "READ view %s (session %.8s, you %u chars, Claude %u chars)", app->read_mode ? "on" : "off", fs->id,
          (unsigned)strlen(fs->you), (unsigned)strlen(fs->said));
  } else if (b == BTN_CIRCLE && app->read_mode) {  // ○ in READ = back to the normal session screen
    app->read_mode = false;
    LOG_I(TAG, "READ view off (○)");
  } else if (app->read_mode && (b == BTN_UP || b == BTN_DOWN)) {  // ↑ faster · ↓ slower
    bool changed = settings_step_speed(&app->set, b == BTN_UP ? 1 : -1);  // the same TEXT SPEED as SETTINGS
    char tip[32];
    snprintf(tip, sizeof(tip), "SPEED %s", settings_speed_name(app->set.text_speed));
    app_set_hint(app, tip, now);
    LOG_I(TAG, "READ speed %s%s", settings_speed_name(app->set.text_speed), changed ? " (saved)" : " (already at the end)");
    if (changed) fx_settings(fx, &app->set);
  } else if (b == BTN_CIRCLE) menu_open(app);  // ○ = back, always (never stops Claude)
  else if (b == BTN_LEFT || b == BTN_L1) {
    sessions_cycle(app, -1);
    app->read_since = now;  // READ: the next session's words from the start
  } else if (b == BTN_RIGHT || b == BTN_R1) {
    sessions_cycle(app, 1);
    app->read_since = now;
  } else if (b == BTN_CROSS) {
    int pi = prompts_oldest(app, app->focus_session);
    if (pi < 0) pi = prompts_oldest(app, -1);
    int poll = prompts_poll_for_session(app, app->focus_session);
    if (pi >= 0) prompts_open(app, pi);
    else if (poll >= 0) prompts_poll_open(app, poll);  // DONE · NEXT?
    else if (fs) {  // nothing to answer. Stopping Claude is never one button away: PS menu → the session → STOP
      char tip[32];
      pad_kind_t k = app_pad_kind(app);
      face_layout_t lay = app_face_layout(app, k);
      if (fs->status == SESS_NEEDS_YOU && fs->needs_terminal) snprintf(tip, sizeof(tip), "ANSWER IN TERMINAL");
      else if (working) snprintf(tip, sizeof(tip), "%s = MENU", padmap_button_name(k, lay, BTN_PS));
      else snprintf(tip, sizeof(tip), "NOTHING TO ANSWER");
      app_set_hint(app, tip, now);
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
  prompts_poll_release_session(app, -1, "cleared", fx);
  app->view = VIEW_HOME;
  app->focus_session = app->focus_pending = -1;
  app_view_left(app, was, fx);
  LOG_I(TAG, "cleared %d session(s)", n);
  app_update_lightbar(app, fx);
}
