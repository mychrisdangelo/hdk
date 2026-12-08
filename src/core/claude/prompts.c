// The Claude app's parked requests: a PermissionRequest or an AskUserQuestion waits here — its HTTP request open
// in the shell — until a button (or the web page) answers it, the client goes away, or the deadline passes (then
// {} → the terminal asks as usual). Also the DONE · NEXT? polls: a finished session's asyncRewake Stop hook
// (POST /hooks/next) waits here for a quick reply, in its own small table. Owns app->pending, focus_pending,
// app->polls, focus_poll.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/app_internal.h"
#include "core/log.h"
#include "core/util.h"

static const char* TAG = "prompts";

int app_pending_count(const app_t* app) {
  int n = 0;
  for (int i = 0; i < APP_MAX_PENDING; i++) n += app->pending[i].used;
  return n;
}

int prompts_for_session(const app_t* app, int si) {
  int n = 0;
  for (int i = 0; i < APP_MAX_PENDING; i++) n += app->pending[i].used && app->pending[i].session == si;
  return n;
}

int prompts_oldest(const app_t* app, int session_or_minus1) {
  int best = -1;
  for (int i = 0; i < APP_MAX_PENDING; i++) {
    const pending_t* p = &app->pending[i];
    if (!p->used || (session_or_minus1 >= 0 && p->session != session_or_minus1)) continue;
    if (best < 0 || p->seq < app->pending[best].seq) best = i;
  }
  return best;
}

void prompts_open(app_t* app, int pi) {
  app->view = VIEW_PROMPT;
  app->focus_pending = pi;
  app->focus_session = app->pending[pi].session;
  LOG_I(TAG, "showing prompt #%u (%s %s)", (unsigned)app->pending[pi].seq,
        app->pending[pi].kind == PEND_PERMISSION ? "permission" : "question", app->pending[pi].tool);
}

static void pending_release(app_t* app, int pi) {
  pending_t* p = &app->pending[pi];
  free(p->tool_input_json);
  free(p->suggestions_json);
  int si = p->session;
  memset(p, 0, sizeof(*p));
  if (si >= 0 && app->sessions[si].used && !prompts_for_session(app, si) && app->sessions[si].status == SESS_NEEDS_YOU)
    app->sessions[si].status = SESS_THINKING;
  if (app->view == VIEW_PROMPT && app->focus_pending == pi) {
    int next = prompts_oldest(app, -1);
    if (next >= 0) prompts_open(app, next);
    else app->view = VIEW_HOME;
  }
}

void prompts_resolve(app_t* app, int pi, char* body, const char* why, fx_list_t* fx) {
  pending_t* p = &app->pending[pi];
  LOG_I(TAG, "resolve #%u req=%u (%s): %s", (unsigned)p->seq, (unsigned)p->req_id, p->tool, why);
  if (body) fx_reply_json(fx, p->req_id, 200, body);
  pending_release(app, pi);
}

void prompts_park(app_t* app, const hook_t* h, int si, uint32_t req_id, pend_kind_t kind, uint32_t now, fx_list_t* fx) {
  int pi = -1;
  for (int i = 0; i < APP_MAX_PENDING && pi < 0; i++)
    if (!app->pending[i].used) pi = i;
  if (pi < 0) {
    LOG_W(TAG, "pending table full; answering {} so the terminal asks instead");
    fx_reply_json(fx, req_id, 200, hook_reply_empty());
    return;
  }
  pending_t* p = &app->pending[pi];
  memset(p, 0, sizeof(*p));
  p->used = true;
  p->req_id = req_id;
  p->session = si;
  p->kind = kind;
  str_copy(p->tool, sizeof(p->tool), h->tool_name);
  str_copy(p->detail, sizeof(p->detail), h->detail);
  str_copy(p->summary, sizeof(p->summary), h->summary);
  if (h->tool_input_json) p->tool_input_json = strdup(h->tool_input_json);
  if (h->suggestions_json) p->suggestions_json = strdup(h->suggestions_json);
  // ExitPlanMode: an allow must echo the input (the plan) as updatedInput. sessions.c only parks it untrimmed.
  p->echo_input = kind == PEND_PERMISSION && hook_tool_needs_input_echo(h->tool_name) && p->tool_input_json &&
                  !h->input_trimmed;
  p->n_questions = h->n_questions;
  memcpy(p->questions, h->questions, sizeof(p->questions));
  p->created_ms = now;
  p->deadline_ms = now + app->decide_timeout_ms;
  p->seq = ++app->seq;
  app->sessions[si].status = SESS_NEEDS_YOU;
  LOG_I(TAG, "parked #%u req=%u %s %s '%.40s' (timeout %us)", (unsigned)p->seq, (unsigned)req_id,
        kind == PEND_PERMISSION ? "permission" : "question", p->tool, p->detail,
        (unsigned)(app->decide_timeout_ms / 1000));
  const view_t was = app->view;
  if (app->view != VIEW_PROMPT) prompts_open(app, pi);
  app_view_left(app, was, fx);
  fx_pad(fx, app_status_color(SESS_NEEDS_YOU), 120);
  app->lightbar = app_status_color(SESS_NEEDS_YOU);
}

// ---------------------------------------------------------------- answering

static const quick_reply_t QUICK_REPLIES[] = {
    {"KEEP GOING", "Keep going."},
    {"RUN THE TESTS", "Run the tests and fix anything that fails."},
    {"COMMIT IT", "Commit this work with a clear commit message."},
    {"EXPLAIN", "Briefly explain what you just did and what is left, in a few sentences."},
    {"THAT'S ALL", NULL},
};
#define N_QUICK_REPLIES ((int)(sizeof(QUICK_REPLIES) / sizeof(QUICK_REPLIES[0])))

int app_quick_replies(const quick_reply_t** out) {
  *out = QUICK_REPLIES;
  return N_QUICK_REPLIES;
}

int app_permission_buttons(const pending_t* p) { return p->suggestions_json ? 3 : 2; }

bool app_always_is_accept_edits(const pending_t* p) {
  return p->suggestions_json && strstr(p->suggestions_json, "\"setMode\"") && strstr(p->suggestions_json, "\"acceptEdits\"");
}

perm_button_t app_permission_button(const pending_t* p, int i) {
  if (p->suggestions_json) return i == 0 ? PB_YES : i == 1 ? PB_ALWAYS : PB_NO;
  return i == 0 ? PB_YES : PB_NO;
}

// YES (or ALWAYS) to a permission prompt. A MODE picked in the PS menu for this session rides along as a setMode
// update: a hook can change Claude Code's permission mode only inside a permission answer.
// ExitPlanMode (p->echo_input) also carries the plan back as updatedInput, or Claude Code ignores the allow.
static char* allow_reply(app_t* app, const pending_t* p, const char* suggestions) {
  session_t* s = p->session >= 0 && app->sessions[p->session].used ? &app->sessions[p->session] : NULL;
  const char* echo = p->echo_input ? p->tool_input_json : NULL;
  if (echo) LOG_I(TAG, "allow #%u (%s) echoes its input as updatedInput", (unsigned)p->seq, p->tool);
  if (!s || !s->mode_next[0]) return hook_reply_permission_allow_ex(suggestions, NULL, echo);
  LOG_I(TAG, "allow #%u also switches %.8s to mode %s (picked in the menu)", (unsigned)p->seq, s->id, s->mode_next);
  char* body = hook_reply_permission_allow_ex(suggestions, s->mode_next, echo);
  s->mode_next[0] = 0;  // sent; the session's next hooks report the mode it really is in
  return body;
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
  if (best >= 0) prompts_open(app, best);
}

static void finish_question(app_t* app, int pi, fx_list_t* fx) {
  pending_t* p = &app->pending[pi];
  CORE_PSRAM_BSS static char answers[HOOK_MAX_QUESTIONS][HOOK_MAX_OPTIONS * 50];  // static: small task stack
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
  prompts_resolve(app, pi, body ? body : hook_reply_empty(), "answered from controller", fx);
}

// ---------------------------------------------------------------- DONE · NEXT? polls

int prompts_poll_for_session(const app_t* app, int si) {
  for (int i = 0; i < APP_MAX_POLLS; i++)
    if (app->polls[i].used && app->polls[i].session == si) return i;
  return -1;
}

static void poll_answer(app_t* app, int i, const char* text, const char* why, fx_list_t* fx) {
  poll_t* p = &app->polls[i];
  LOG_I(TAG, "poll #%u req=%u released (%s): %s", (unsigned)p->seq, (unsigned)p->req_id, why,
        text && *text ? "reply sent → Claude wakes" : "nothing");
  if (text) {  // text/plain: the hook one-liner prints a non-empty answer to stderr and exits 2 (asyncRewake)
    char* body = strdup(text);
    if (body) fx_push_reply(fx, p->req_id, 200, "text/plain", body, strlen(body));
    else LOG_E(TAG, "poll #%u: out of memory for the reply", (unsigned)p->seq);
  }
  memset(p, 0, sizeof(*p));
  if (app->view == VIEW_NEXT && app->focus_poll == i) app->view = VIEW_HOME;
}

void prompts_poll_release_session(app_t* app, int si, const char* why, fx_list_t* fx) {
  for (int i = 0; i < APP_MAX_POLLS; i++)
    if (app->polls[i].used && (si < 0 || app->polls[i].session == si)) poll_answer(app, i, "", why, fx);
}

bool prompts_poll_reply_session(app_t* app, int si, const char* text, const char* why, fx_list_t* fx) {
  int i = prompts_poll_for_session(app, si);
  if (i < 0) return false;
  poll_answer(app, i, text, why, fx);
  return true;
}

void prompts_poll_release_host(app_t* app, const char* host_in, const char* why, fx_list_t* fx) {
  char host[sizeof(app->sessions[0].host)];  // stored (truncated) form, like sessions_get_or_create
  str_copy(host, sizeof(host), host_in);
  for (int i = 0; i < APP_MAX_POLLS; i++)
    if (app->polls[i].used && !strcmp(app->sessions[app->polls[i].session].host, host)) poll_answer(app, i, "", why, fx);
}

void prompts_poll_park(app_t* app, int si, uint32_t req_id, uint32_t now, fx_list_t* fx) {
  prompts_poll_release_session(app, si, "a newer Stop for this session", fx);
  int slot = -1;
  for (int i = 0; i < APP_MAX_POLLS && slot < 0; i++)
    if (!app->polls[i].used) slot = i;
  if (slot < 0) {  // full: the oldest finished session gives way (it keeps showing DONE, just no NEXT?)
    slot = 0;
    for (int i = 1; i < APP_MAX_POLLS; i++)
      if (app->polls[i].seq < app->polls[slot].seq) slot = i;
    LOG_W(TAG, "%d NEXT? polls held: releasing the oldest (session %.8s)", APP_MAX_POLLS,
          app->sessions[app->polls[slot].session].id);
    poll_answer(app, slot, "", "poll table full", fx);
  }
  poll_t* p = &app->polls[slot];
  *p = (poll_t){.used = true, .req_id = req_id, .session = si, .created_ms = now,
                .deadline_ms = now + APP_POLL_TIMEOUT_MS, .seq = ++app->seq};
  LOG_I(TAG, "poll #%u req=%u: %s/%.8s done, NEXT? held (%us)", (unsigned)p->seq, (unsigned)req_id,
        app->sessions[si].host, app->sessions[si].id, (unsigned)(APP_POLL_TIMEOUT_MS / 1000));
}

void prompts_poll_open(app_t* app, int i) {
  app->view = VIEW_NEXT;
  app->focus_poll = i;
  app->focus_session = app->polls[i].session;
  LOG_I(TAG, "showing NEXT? #%u", (unsigned)app->polls[i].seq);
}

// DONE · NEXT?  ↑/↓ choose, ✕ send; △ / THAT'S ALL = nothing (Claude stays done); ○ back (the poll stays).
void prompts_poll_press(app_t* app, button_t b, uint32_t now, fx_list_t* fx) {
  int i = app->focus_poll;
  poll_t* p = &app->polls[i];
  session_t* s = &app->sessions[p->session];
  int n = N_QUICK_REPLIES;
  if (b == BTN_UP || b == BTN_LEFT) p->cursor = (uint8_t)((p->cursor + n - 1) % n);
  else if (b == BTN_DOWN || b == BTN_RIGHT) p->cursor = (uint8_t)((p->cursor + 1) % n);
  else if (b == BTN_CIRCLE) {
    app->view = VIEW_HOME;
    LOG_I(TAG, "back from NEXT? #%u; it stays open", (unsigned)p->seq);
  } else if (b == BTN_CROSS && QUICK_REPLIES[p->cursor].instruction) {
    const quick_reply_t* q = &QUICK_REPLIES[p->cursor];
    // Claude gets this as a system reminder from a background hook: say plainly that it is the user's instruction.
    CORE_PSRAM_BSS static char text[200];  // static: small task stack
    snprintf(text, sizeof(text), "The user replied from the Tidbyt: %s", q->instruction);
    s->status = SESS_THINKING;
    s->turn_ms = now;
    s->stop_outcome = STOP_NONE;
    str_copy(s->detail, sizeof(s->detail), q->label);
    poll_answer(app, i, text, q->label, fx);
    fx_pad(fx, app->lightbar, 60);
  } else if (b == BTN_CROSS || b == BTN_TRIANGLE) {
    poll_answer(app, i, "", "that's all → Claude stays done", fx);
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
    if (allow) prompts_resolve(app, pi, allow_reply(app, p, NULL), "allow (web page)", fx);
    else prompts_resolve(app, pi, hook_reply_permission_deny("Denied from the Tidbyt web page", false), "deny (web page)", fx);
    fx_pad(fx, app->lightbar, allow ? 60 : 200);
    return true;
  }
  LOG_W(TAG, "web answer for #%u: no such prompt (already answered?)", (unsigned)seq);
  return false;
}

void prompts_press(app_t* app, button_t b, uint32_t held, fx_list_t* fx) {
  int pi = app->focus_pending;
  pending_t* p = &app->pending[pi];
  if (b == BTN_CIRCLE) {  // ○ = back: the prompt stays waiting (marked ! in Home), nothing is answered
    app->view = VIEW_HOME;
    LOG_I(TAG, "back from prompt #%u; it stays waiting", (unsigned)p->seq);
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
      prompts_resolve(app, pi, allow_reply(app, p, pick == PB_ALWAYS ? p->suggestions_json : NULL),
                      pick == PB_ALWAYS ? "ALWAYS allow" : "allow", fx);
      fx_pad(fx, app->lightbar, 60);
    } else if (pick == PB_NO) {
      prompts_resolve(app, pi, hook_reply_permission_deny("Denied from the Tidbyt controller", false), "deny", fx);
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
    case BTN_TRIANGLE: prompts_resolve(app, pi, hook_reply_empty(), "declined (△) → terminal will ask", fx); break;
    default: break;
  }
}

// ---------------------------------------------------------------- deadlines, hang-ups, reset

void prompts_tick(app_t* app, uint32_t now, fx_list_t* fx) {
  for (int i = 0; i < APP_MAX_PENDING; i++)
    if (app->pending[i].used && app_time_reached(now, app->pending[i].deadline_ms))
      prompts_resolve(app, i, hook_reply_empty(), "device timeout → terminal will ask", fx);
  for (int i = 0; i < APP_MAX_POLLS; i++)
    if (app->polls[i].used && app_time_reached(now, app->polls[i].deadline_ms)) poll_answer(app, i, "", "deadline", fx);
}

void app_on_request_closed(app_t* app, uint32_t req_id, uint32_t now, fx_list_t* fx) {
  (void)now;
  for (int i = 0; i < APP_MAX_PENDING; i++)
    if (app->pending[i].used && app->pending[i].req_id == req_id) {
      LOG_I(TAG, "client closed parked req=%u (answered elsewhere?)", (unsigned)req_id);
      prompts_resolve(app, i, NULL, "client went away", fx);
    }
  for (int i = 0; i < APP_MAX_POLLS; i++)
    if (app->polls[i].used && app->polls[i].req_id == req_id) poll_answer(app, i, NULL, "client went away", fx);
  app_update_lightbar(app, fx);
}
