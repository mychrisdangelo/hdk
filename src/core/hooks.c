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
    {"SubagentStop", HOOK_SUBAGENT_STOP},
};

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
  str_copy(h->tool_name, sizeof(h->tool_name), jstr(root, "tool_name"));

  str_copy(h->permission_mode, sizeof(h->permission_mode), jstr(root, "permission_mode"));
  const cJSON* bg = cJSON_GetObjectItemCaseSensitive(root, "background_tasks");
  h->background_tasks = cJSON_IsArray(bg) ? cJSON_GetArraySize(bg) : -1;
  const cJSON* in = cJSON_GetObjectItemCaseSensitive(root, "tool_input");
  if (cJSON_IsObject(in)) {
    summarize_tool_input(in, h->detail, sizeof(h->detail));
    const char* d = jstr(in, "description");  // e.g. Bash: "Run unit tests" for a long pipeline
    if (d && *d && strcmp(d, h->detail)) str_copy(h->summary, sizeof(h->summary), d);
    h->tool_input_json = cJSON_PrintUnformatted(in);
    if (!strcmp(h->tool_name, "AskUserQuestion")) parse_questions(in, h);
  }
  switch (h->kind) {
    case HOOK_USER_PROMPT_SUBMIT: str_copy(h->detail, sizeof(h->detail), jstr(root, "prompt")); break;
    case HOOK_NOTIFICATION:
      str_copy(h->detail, sizeof(h->detail), jstr(root, "message"));
      str_copy(h->notification_type, sizeof(h->notification_type), jstr(root, "notification_type"));
      break;
    case HOOK_STOP:
    case HOOK_SUBAGENT_STOP: str_copy(h->detail, sizeof(h->detail), jstr(root, "last_assistant_message")); break;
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

char* hook_reply_permission_allow(const char* suggestions_json) {
  cJSON* root = cJSON_CreateObject();
  cJSON* d = cJSON_AddObjectToObject(hso(root, "PermissionRequest"), "decision");
  cJSON_AddStringToObject(d, "behavior", "allow");
  if (suggestions_json) {
    cJSON* sug = json_parse_bounded(suggestions_json, strlen(suggestions_json));
    if (sug) cJSON_AddItemToObject(d, "updatedPermissions", sug);
    else LOG_W(TAG, "could not re-parse permission_suggestions; plain allow");
  }
  return print_and_free(root);
}

char* hook_reply_permission_allow_mode(const char* suggestions_json, const char* mode) {
  if (!mode || !mode[0]) return hook_reply_permission_allow(suggestions_json);
  cJSON* root = cJSON_CreateObject();
  cJSON* d = cJSON_AddObjectToObject(hso(root, "PermissionRequest"), "decision");
  cJSON_AddStringToObject(d, "behavior", "allow");
  cJSON* ups = suggestions_json ? json_parse_bounded(suggestions_json, strlen(suggestions_json)) : NULL;
  if (suggestions_json && !cJSON_IsArray(ups)) {
    LOG_W(TAG, "could not re-parse permission_suggestions; allow + mode only");
    cJSON_Delete(ups);
    ups = NULL;
  }
  if (!ups) ups = cJSON_CreateArray();
  cJSON* m = cJSON_CreateObject();  // PermissionUpdate: switch this session's permission mode
  cJSON_AddStringToObject(m, "type", "setMode");
  cJSON_AddStringToObject(m, "mode", mode);
  cJSON_AddStringToObject(m, "destination", "session");
  cJSON_AddItemToArray(ups, m);
  cJSON_AddItemToObject(d, "updatedPermissions", ups);
  LOG_I(TAG, "allow + setMode %s (session)", mode);
  return print_and_free(root);
}

char* hook_reply_permission_deny(const char* message, bool interrupt) {
  cJSON* root = cJSON_CreateObject();
  cJSON* d = cJSON_AddObjectToObject(hso(root, "PermissionRequest"), "decision");
  cJSON_AddStringToObject(d, "behavior", "deny");
  cJSON_AddStringToObject(d, "message", message ? message : "Denied from the Tidbyt");
  if (interrupt) cJSON_AddBoolToObject(d, "interrupt", true);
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
