#include "core/hooks.h"

#include <cJSON.h>

#include "core/jsontrim.h"
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"

static const char* TAG = "hooks";

static const struct {
  const char* name;
  hook_kind_t kind;
} KINDS[] = {
    {"SessionStart", HOOK_SESSION_START},       {"UserPromptSubmit", HOOK_USER_PROMPT_SUBMIT},
    {"PreToolUse", HOOK_PRE_TOOL_USE},          {"PostToolUse", HOOK_POST_TOOL_USE},
    {"PostToolUseFailure", HOOK_POST_TOOL_USE_FAILURE}, {"PermissionRequest", HOOK_PERMISSION_REQUEST},
    {"Notification", HOOK_NOTIFICATION},        {"Stop", HOOK_STOP},
    {"SessionEnd", HOOK_SESSION_END},           {"SubagentStart", HOOK_SUBAGENT_START},
    {"SubagentStop", HOOK_SUBAGENT_STOP},       {"StopFailure", HOOK_STOP_FAILURE},
    {"PermissionDenied", HOOK_PERMISSION_DENIED},
};

bool hook_tool_needs_input_echo(const char* tool_name) { return tool_name && !strcmp(tool_name, "ExitPlanMode"); }

const char* hook_kind_name(hook_kind_t k) {
  for (size_t i = 0; i < sizeof(KINDS) / sizeof(KINDS[0]); i++)
    if (KINDS[i].kind == k) return KINDS[i].name;
  return "Unknown";
}

static const char* jstr(const cJSON* o, const char* key) {
  const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, key);
  return cJSON_IsString(v) ? v->valuestring : NULL;
}

// Best one-line summary of a tool call for a 64px screen.
static void summarize_tool_input(const cJSON* in, char* out, size_t n) {
  static const char* KEYS[] = {"command", "file_path", "path", "pattern", "url", "query", "skill", "description", "prompt"};
  for (size_t i = 0; i < sizeof(KEYS) / sizeof(KEYS[0]); i++) {
    const char* v = jstr(in, KEYS[i]);
    if (v && *v) {
      // file paths: show the basename, it's what fits
      str_copy(out, n, (!strcmp(KEYS[i], "file_path") || !strcmp(KEYS[i], "path")) ? path_basename(v) : v);
      return;
    }
  }
  const cJSON* it;
  cJSON_ArrayForEach(it, in) {
    if (cJSON_IsString(it) && it->valuestring[0]) {
      str_copy(out, n, it->valuestring);
      return;
    }
  }
  out[0] = 0;
}

// First line of s, display-safe and bounded ("Exit code 1\nError: …" → "Exit code 1").
static void first_line(char* out, size_t n, const char* s) {
  size_t i = 0;
  if (s)
    for (; s[i] && s[i] != '\n' && s[i] != '\r' && i + 1 < n; i++) out[i] = s[i] == '\t' ? ' ' : s[i];
  out[i] = 0;
}

// A string cut by the transports' trimming ends in "…[+N]" (core/jsontrim.c, tools/bridge.py). Such an input
// must never be echoed back as updatedInput: it would replace the real one.
static bool has_trim_marker(const char* s) {
  for (const char* p = s ? strstr(s, "\xe2\x80\xa6[+") : NULL; p; p = strstr(p + 1, "\xe2\x80\xa6[+")) {
    const char* d = p + 5;
    if (*d < '0' || *d > '9') continue;
    while (*d >= '0' && *d <= '9') d++;
    if (d[0] == ']' && d[1] == '"') return true;
  }
  return false;
}

// Stop / SubagentStop background_tasks[]: count, how many are agents, and the first few by name.
static void parse_background_tasks(const cJSON* bg, hook_t* h) {
  h->background_tasks = cJSON_IsArray(bg) ? cJSON_GetArraySize(bg) : -1;
  if (!cJSON_IsArray(bg)) return;
  const cJSON* t;
  cJSON_ArrayForEach(t, bg) {
    const char* type = jstr(t, "type");
    if (type && (!strcmp(type, "subagent") || !strcmp(type, "teammate"))) h->bg_agents++;
    if (h->n_bg >= HOOK_MAX_BG) continue;
    hook_bg_task_t* dst = &h->bg[h->n_bg++];
    str_copy(dst->type, sizeof(dst->type), type);  // "" when Claude Code didn't say
    static const char* KEYS[] = {"description", "command", "agent_type", "name", "tool", "id"};
    const char* label = NULL;
    for (size_t k = 0; k < sizeof(KEYS) / sizeof(KEYS[0]) && !(label && *label); k++) label = jstr(t, KEYS[k]);
    str_copy(dst->label, sizeof(dst->label), label ? label : "");
  }
}

static void parse_questions(const cJSON* in, hook_t* h) {
  const cJSON* qs = cJSON_GetObjectItemCaseSensitive(in, "questions");
  const cJSON* q;
  h->n_questions = 0;
  cJSON_ArrayForEach(q, qs) {
    if (h->n_questions >= HOOK_MAX_QUESTIONS) break;
    hook_question_t* dst = &h->questions[h->n_questions++];
    memset(dst, 0, sizeof(*dst));
    str_copy(dst->text, sizeof(dst->text), jstr(q, "question"));
    str_copy(dst->header, sizeof(dst->header), jstr(q, "header"));
    dst->multi = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(q, "multiSelect"));
    const cJSON* opt;
    cJSON_ArrayForEach(opt, cJSON_GetObjectItemCaseSensitive(q, "options")) {
      if (dst->n_options >= HOOK_MAX_OPTIONS) break;
      str_copy(dst->options[dst->n_options++], sizeof(dst->options[0]), jstr(opt, "label"));
    }
  }
}

int hook_parse(const char* body, size_t len, hook_t* h, const char** err) {
  memset(h, 0, sizeof(*h));
  cJSON* root = json_parse_bounded(body, len);
  if (!root || !cJSON_IsObject(root)) {
    *err = "invalid JSON";
    cJSON_Delete(root);
    return 1;
  }
  const char* ev = jstr(root, "hook_event_name");
  if (!ev) {
    *err = "missing hook_event_name";
    cJSON_Delete(root);
    return 1;
  }
  str_copy(h->event_name, sizeof(h->event_name), ev);
  for (size_t i = 0; i < sizeof(KINDS) / sizeof(KINDS[0]); i++)
    if (!strcmp(KINDS[i].name, ev)) h->kind = KINDS[i].kind;
  str_copy(h->session_id, sizeof(h->session_id), jstr(root, "session_id"));
  str_copy(h->cwd_base, sizeof(h->cwd_base), path_basename(jstr(root, "cwd")));
  str_copy(h->cwd, sizeof(h->cwd), jstr(root, "cwd"));
  h->cwd_trimmed = jstr(root, "cwd") && strlen(jstr(root, "cwd")) >= sizeof(h->cwd);
  str_copy(h->branch, sizeof(h->branch), jstr(root, "tidbyt_branch"));
  str_copy(h->title, sizeof(h->title), jstr(root, "tidbyt_title"));
  str_copy(h->say, sizeof(h->say), jstr(root, "tidbyt_say"));
  str_copy(h->tool_name, sizeof(h->tool_name), jstr(root, "tool_name"));

  str_copy(h->permission_mode, sizeof(h->permission_mode), jstr(root, "permission_mode"));
  parse_background_tasks(cJSON_GetObjectItemCaseSensitive(root, "background_tasks"), h);
  str_copy(h->agent_id, sizeof(h->agent_id), jstr(root, "agent_id"));
  const char* at = jstr(root, "agent_type");
  h->has_agent_type = at != NULL;
  str_copy(h->agent_type, sizeof(h->agent_type), at);
  const cJSON* in = cJSON_GetObjectItemCaseSensitive(root, "tool_input");
  if (cJSON_IsObject(in)) {
    summarize_tool_input(in, h->detail, sizeof(h->detail));
    const char* d = jstr(in, "description");  // e.g. Bash: "Run unit tests" for a long pipeline
    if (d && *d && strcmp(d, h->detail)) str_copy(h->summary, sizeof(h->summary), d);
    h->tool_input_json = cJSON_PrintUnformatted(in);
    h->input_trimmed = has_trim_marker(h->tool_input_json);
    if (!strcmp(h->tool_name, "AskUserQuestion")) parse_questions(in, h);
  }
  switch (h->kind) {
    case HOOK_USER_PROMPT_SUBMIT:
      str_copy(h->detail, sizeof(h->detail), jstr(root, "prompt"));
      str_copy(h->say, sizeof(h->say), jstr(root, "prompt"));
      break;
    case HOOK_NOTIFICATION:
      str_copy(h->detail, sizeof(h->detail), jstr(root, "message"));
      str_copy(h->notification_type, sizeof(h->notification_type), jstr(root, "notification_type"));
      break;
    case HOOK_STOP:
      str_copy(h->detail, sizeof(h->detail), jstr(root, "last_assistant_message"));
      str_copy(h->say, sizeof(h->say), jstr(root, "last_assistant_message"));
      break;
    case HOOK_SUBAGENT_STOP: str_copy(h->detail, sizeof(h->detail), jstr(root, "last_assistant_message")); break;
    case HOOK_STOP_FAILURE: {  // last_assistant_message is the API error text here ("API Error: Rate limit reached")
      str_copy(h->error, sizeof(h->error), jstr(root, "error"));
      const char* msg = jstr(root, "last_assistant_message");
      str_copy(h->detail, sizeof(h->detail), msg && *msg ? msg : jstr(root, "error_details"));
      break;
    }
    case HOOK_POST_TOOL_USE_FAILURE:
      first_line(h->error, sizeof(h->error), jstr(root, "error"));
      h->is_interrupt = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "is_interrupt"));
      break;
    case HOOK_PERMISSION_DENIED: first_line(h->error, sizeof(h->error), jstr(root, "reason")); break;
    case HOOK_SESSION_END: str_copy(h->reason, sizeof(h->reason), jstr(root, "reason")); break;
    case HOOK_SESSION_START: str_copy(h->source, sizeof(h->source), jstr(root, "source")); break;
    case HOOK_PERMISSION_REQUEST: {
      const cJSON* sug = cJSON_GetObjectItemCaseSensitive(root, "permission_suggestions");
      if (cJSON_IsArray(sug) && cJSON_GetArraySize(sug) > 0) h->suggestions_json = cJSON_PrintUnformatted(sug);
      break;
    }
    default: break;
  }
  cJSON_Delete(root);
  if (!h->session_id[0]) {
    *err = "missing session_id";
    hook_free(h);
    return 1;
  }
  if (h->input_trimmed) LOG_I(TAG, "%s %s: tool_input was trimmed in transit (not echoable)", h->event_name, h->tool_name);
  LOG_D(TAG, "parsed %s session=%.8s tool=%s", h->event_name, h->session_id, h->tool_name);
  return 0;
}

void hook_free(hook_t* h) {
  free(h->tool_input_json);
  free(h->suggestions_json);
  h->tool_input_json = h->suggestions_json = NULL;
}

static char* dup_str(const char* s) {
  size_t n = strlen(s) + 1;
  char* p = malloc(n);
  if (p) memcpy(p, s, n);
  return p;
}

char* hook_reply_empty(void) { return dup_str("{}"); }

static char* print_and_free(cJSON* root) {
  char* s = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  if (!s) LOG_E(TAG, "reply: out of memory");
  return s;
}

static cJSON* hso(cJSON* root, const char* event) {
  cJSON* o = cJSON_AddObjectToObject(root, "hookSpecificOutput");
  cJSON_AddStringToObject(o, "hookEventName", event);
  return o;
}

char* hook_reply_permission_allow_ex(const char* suggestions_json, const char* mode, const char* updated_input_json) {
  cJSON* root = cJSON_CreateObject();
  cJSON* d = cJSON_AddObjectToObject(hso(root, "PermissionRequest"), "decision");
  cJSON_AddStringToObject(d, "behavior", "allow");
  if (updated_input_json) {
    cJSON* in = json_parse_bounded(updated_input_json, strlen(updated_input_json));
    if (cJSON_IsObject(in)) {
      cJSON_AddItemToObject(d, "updatedInput", in);
      LOG_I(TAG, "allow + updatedInput (%u bytes echoed)", (unsigned)strlen(updated_input_json));
    } else {
      cJSON_Delete(in);
      LOG_W(TAG, "allow: tool_input not re-parseable; no updatedInput (Claude Code may still ask)");
    }
  }
  bool with_mode = mode && mode[0];
  cJSON* ups = suggestions_json ? json_parse_bounded(suggestions_json, strlen(suggestions_json)) : NULL;
  if (suggestions_json && !cJSON_IsArray(ups)) {
    LOG_W(TAG, "could not re-parse permission_suggestions; %s", with_mode ? "allow + mode only" : "plain allow");
    cJSON_Delete(ups);
    ups = NULL;
  }
  if (with_mode) {
    if (!ups) ups = cJSON_CreateArray();
    cJSON* m = cJSON_CreateObject();  // PermissionUpdate: switch this session's permission mode
    cJSON_AddStringToObject(m, "type", "setMode");
    cJSON_AddStringToObject(m, "mode", mode);
    cJSON_AddStringToObject(m, "destination", "session");
    cJSON_AddItemToArray(ups, m);
    LOG_I(TAG, "allow + setMode %s (session)", mode);
  }
  if (ups) cJSON_AddItemToObject(d, "updatedPermissions", ups);
  return print_and_free(root);
}

char* hook_reply_permission_allow(const char* suggestions_json) {
  return hook_reply_permission_allow_ex(suggestions_json, NULL, NULL);
}

char* hook_reply_permission_allow_mode(const char* suggestions_json, const char* mode) {
  return hook_reply_permission_allow_ex(suggestions_json, mode, NULL);
}

char* hook_reply_permission_deny(const char* message, bool interrupt) {
  cJSON* root = cJSON_CreateObject();
  cJSON* d = cJSON_AddObjectToObject(hso(root, "PermissionRequest"), "decision");
  cJSON_AddStringToObject(d, "behavior", "deny");
  cJSON_AddStringToObject(d, "message", message ? message : "Denied from the Tidbyt");
  if (interrupt) cJSON_AddBoolToObject(d, "interrupt", true);
  return print_and_free(root);
}

char* hook_reply_pre_tool_ask(const char* reason) {
  cJSON* root = cJSON_CreateObject();
  cJSON* h = hso(root, "PreToolUse");
  cJSON_AddStringToObject(h, "permissionDecision", "ask");
  cJSON_AddStringToObject(h, "permissionDecisionReason", reason ? reason : "Asked by the Tidbyt");
  LOG_I(TAG, "PreToolUse → ask (%s)", reason ? reason : "-");
  return print_and_free(root);
}

char* hook_reply_context(hook_kind_t kind, const char* text) {
  if (kind != HOOK_PRE_TOOL_USE && kind != HOOK_POST_TOOL_USE && kind != HOOK_POST_TOOL_USE_FAILURE &&
      kind != HOOK_USER_PROMPT_SUBMIT) {
    LOG_W(TAG, "additionalContext not supported on %s: empty reply", hook_kind_name(kind));
    return hook_reply_empty();
  }
  cJSON* root = cJSON_CreateObject();
  cJSON_AddStringToObject(hso(root, hook_kind_name(kind)), "additionalContext", text ? text : "");
  LOG_I(TAG, "%s → additionalContext (%u bytes)", hook_kind_name(kind), (unsigned)strlen(text ? text : ""));
  return print_and_free(root);
}

char* hook_reply_continue(const char* instruction) {
  cJSON* root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "decision", "block");
  cJSON_AddStringToObject(root, "reason", instruction);
  return print_and_free(root);
}

char* hook_reply_stop(hook_kind_t kind, const char* reason) {
  cJSON* root = cJSON_CreateObject();
  cJSON_AddBoolToObject(root, "continue", false);
  cJSON_AddStringToObject(root, "stopReason", reason);
  if (kind == HOOK_PRE_TOOL_USE) {
    cJSON* h = hso(root, "PreToolUse");
    cJSON_AddStringToObject(h, "permissionDecision", "deny");
    cJSON_AddStringToObject(h, "permissionDecisionReason", reason);
  }
  return print_and_free(root);
}

char* hook_reply_question(const char* tool_input_json, const char* const* answers, int n_answers) {
  cJSON* input = json_parse_bounded(tool_input_json ? tool_input_json : "{}", strlen(tool_input_json ? tool_input_json : "{}"));
  if (!input) {
    LOG_E(TAG, "question reply: tool_input not parseable");
    return NULL;
  }
  cJSON_DeleteItemFromObjectCaseSensitive(input, "answers");
  cJSON* ans = cJSON_AddObjectToObject(input, "answers");
  const cJSON* q;
  int i = 0;
  cJSON_ArrayForEach(q, cJSON_GetObjectItemCaseSensitive(input, "questions")) {
    if (i >= n_answers) break;
    const char* text = jstr(q, "question");
    if (text && answers[i]) cJSON_AddStringToObject(ans, text, answers[i]);
    i++;
  }
  cJSON* root = cJSON_CreateObject();
  cJSON* o = hso(root, "PreToolUse");
  cJSON_AddStringToObject(o, "permissionDecision", "allow");
  cJSON_AddItemToObject(o, "updatedInput", input);
  return print_and_free(root);
}
