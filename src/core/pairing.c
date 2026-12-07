#include "core/pairing.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "core/app_internal.h"
#include "core/log.h"

static const char* TAG = "pair";

static bool reached(uint32_t now, uint32_t t) { return (int32_t)(now - t) >= 0; }

static uint32_t rnd(app_t* app) {
  if (app->rng) return app->rng();
  static uint32_t x = 0x9e3779b9u;  // tests / no shell RNG: deterministic, NOT for real tokens
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  return x;
}

static void hex(app_t* app, char* out, int nchars) {
  static const char H[] = "0123456789abcdef";
  for (int i = 0; i < nchars; i += 8) {
    uint32_t r = rnd(app);
    for (int j = 0; j < 8 && i + j < nchars; j++, r >>= 4) out[i + j] = H[r & 15];
  }
  out[nchars] = 0;
}

static void clean_name(const char* in, char* out, size_t n) {
  size_t k = 0;
  for (; in && *in && k + 1 < n; in++)
    if (isalnum((unsigned char)*in) || *in == '-' || *in == '_' || *in == '.' || *in == ' ') out[k++] = *in;
  out[k] = 0;
  if (!k) snprintf(out, n, "COMPUTER");
}

bool pair_waiting(const app_t* app) { return app->pair.state == PAIR_WAITING; }

int pair_client_count(const app_t* app) {
  int n = 0;
  for (int i = 0; i < APP_MAX_CLIENTS; i++) n += app->clients[i].used;
  return n;
}

int pair_start(app_t* app, const char* name, uint32_t now, char* out, size_t n) {
  pair_tick(app, now);
  if (app->pair.state == PAIR_WAITING) {
    LOG_W(TAG, "connect request from '%s' refused: '%s' is still waiting on the Tidbyt", name ? name : "?", app->pair.name);
    snprintf(out, n, "{\"error\":\"busy: another computer is asking right now; try again in a minute\"}");
    return 409;
  }
  if (app->pair.cooldown_until && !reached(now, app->pair.cooldown_until)) {
    LOG_W(TAG, "connect request refused: cooling down after a NO");
    snprintf(out, n, "{\"error\":\"declined on the Tidbyt a moment ago; try again in a few seconds\"}");
    return 429;
  }
  memset(&app->pair, 0, sizeof(app->pair));
  app->pair.state = PAIR_WAITING;
  clean_name(name, app->pair.name, sizeof(app->pair.name));
  hex(app, app->pair.id, 16);
  snprintf(app->pair.code, sizeof(app->pair.code), "%04u", (unsigned)(rnd(app) % 10000));
  app->pair.deadline = now + APP_PAIR_TTL_MS;
  LOG_I(TAG, "connect request from '%s' (code %s): waiting for ✕ / ○ on the controller", app->pair.name, app->pair.code);
  // yes / no: the buttons of the controller in use, so the script says "press A" on a Switch pad
  snprintf(out, n, "{\"pair_id\":\"%s\",\"code\":\"%s\",\"expires_s\":%u,\"yes\":\"%s\",\"no\":\"%s\"}", app->pair.id,
           app->pair.code, (unsigned)(APP_PAIR_TTL_MS / 1000), app_button_label(app, BTN_CROSS),
           app_button_label(app, BTN_CIRCLE));
  return 202;
}

int pair_poll(app_t* app, const char* id, uint32_t now, char* out, size_t n, fx_list_t* fx) {
  pair_tick(app, now);
  if (!id || app->pair.state == PAIR_NONE || strcmp(id, app->pair.id)) {
    snprintf(out, n, "{\"error\":\"unknown or finished request: start again\"}");
    return 404;
  }
  pair_req_t* p = &app->pair;
  if (p->state == PAIR_WAITING) {
    snprintf(out, n, "{\"state\":\"waiting\",\"code\":\"%s\",\"expires_s\":%u}", p->code,
             (unsigned)((int32_t)(p->deadline - now) > 0 ? (p->deadline - now) / 1000 : 0));
    return 200;
  }
  if (p->state == PAIR_APPROVED) {  // hand the token over exactly once, and only now keep the computer
    int slot = -1;
    for (int i = 0; i < APP_MAX_CLIENTS && slot < 0; i++)
      if (!app->clients[i].used) slot = i;
    if (slot < 0) {  // full: replace the oldest approval
      slot = 0;
      for (int i = 1; i < APP_MAX_CLIENTS; i++)
        if (app->clients[i].seq < app->clients[slot].seq) slot = i;
      LOG_W(TAG, "computer list full: replacing '%s'", app->clients[slot].name);
    }
    client_t* c = &app->clients[slot];
    memset(c, 0, sizeof(*c));
    c->used = true;
    snprintf(c->name, sizeof(c->name), "%s", p->name);
    memcpy(c->token, p->token, sizeof(c->token));
    c->seq = ++app->client_seq;
    app->client_seen[slot] = 0;
    app->client_used[slot] = 0;
    app->client_host[slot][0] = 0;
    fx_clients_save(fx);
    snprintf(out, n, "{\"state\":\"approved\",\"token\":\"%s\",\"name\":\"%s\"}", p->token, p->name);
    LOG_I(TAG, "'%s' connected (computer %d of %d; token handed over, not logged)", p->name, pair_client_count(app),
          APP_MAX_CLIENTS);
    memset(p->token, 0, sizeof(p->token));
    p->state = PAIR_NONE;
    return 200;
  }
  const char* st = p->state == PAIR_DENIED ? "denied" : "expired";
  snprintf(out, n, "{\"state\":\"%s\"}", st);
  LOG_I(TAG, "'%s' told: %s", p->name, st);
  p->state = PAIR_NONE;
  return 200;
}

void pair_press(app_t* app, button_t b, uint32_t now, fx_list_t* fx) {
  pair_req_t* p = &app->pair;
  if (p->state != PAIR_WAITING) return;
  if (b == BTN_CROSS) {
    hex(app, p->token, 32);
    p->state = PAIR_APPROVED;
    p->deadline = now + APP_PAIR_TTL_MS;  // the computer collects its token by then
    LOG_I(TAG, "✕ YES: '%s' approved", p->name);
    fx_pad(fx, 0x30ff60, 120);
  } else if (b == BTN_CIRCLE) {
    p->state = PAIR_DENIED;
    p->deadline = now + APP_PAIR_TTL_MS;
    p->cooldown_until = now + APP_PAIR_COOLDOWN_MS;
    LOG_I(TAG, "○ NO: '%s' refused", p->name);
  } else {
    LOG_I(TAG, "connect screen: only ✕ (yes) or ○ (no)");
  }
}

void pair_tick(app_t* app, uint32_t now) {
  pair_req_t* p = &app->pair;
  if (p->state == PAIR_NONE || !reached(now, p->deadline)) return;
  if (p->state == PAIR_WAITING) {
    LOG_I(TAG, "'%s' not answered in %us: expired", p->name, (unsigned)(APP_PAIR_TTL_MS / 1000));
    p->state = PAIR_EXPIRED;
    p->deadline = now + APP_PAIR_TTL_MS;
    return;
  }
  LOG_I(TAG, "'%s' never collected its answer: dropped", p->name);
  memset(p->token, 0, sizeof(p->token));
  p->state = PAIR_NONE;
}

int pair_client_for_token(const app_t* app, const char* token) {
  if (!token || strlen(token) != 32) return -1;
  int found = -1;
  for (int i = 0; i < APP_MAX_CLIENTS; i++) {  // compare all, constant time per entry
    if (!app->clients[i].used) continue;
    unsigned char d = 0;
    for (int k = 0; k < 32; k++) d |= (unsigned char)(token[k] ^ app->clients[i].token[k]);
    if (!d && found < 0) found = i;
  }
  return found;
}

void pair_forget(app_t* app, int idx, fx_list_t* fx) {
  if (idx < 0 || idx >= APP_MAX_CLIENTS || !app->clients[idx].used) return;
  LOG_I(TAG, "removed computer '%s' (its token stops working now)", app->clients[idx].name);
  prompts_poll_release_host(app, app->clients[idx].name, "computer removed", fx);
  // renamed? its hooks still send the original host name: release what they parked under that too
  if (app->client_host[idx][0] && strcmp(app->client_host[idx], app->clients[idx].name))
    prompts_poll_release_host(app, app->client_host[idx], "computer removed", fx);
  memset(&app->clients[idx], 0, sizeof(app->clients[idx]));
  app->client_seen[idx] = 0;
  app->client_used[idx] = 0;
  app->client_host[idx][0] = 0;
  fx_clients_save(fx);
}

void pair_load(app_t* app, const client_t* clients, int n) {
  int k = 0;
  for (int i = 0; i < n && k < APP_MAX_CLIENTS; i++) {
    if (!clients[i].used || strlen(clients[i].token) != 32) continue;
    app->clients[k] = clients[i];
    app->clients[k].name[sizeof(app->clients[k].name) - 1] = 0;
    if (app->clients[k].seq > app->client_seq) app->client_seq = app->clients[k].seq;
    k++;
  }
  LOG_I(TAG, "%d approved computer(s) loaded", k);
}

void pair_touch(app_t* app, const char* token, const char* host, const char* path, uint32_t now) {
  int slot = pair_client_for_token(app, token);
  if (slot < 0) return;
  if (!app->client_seen[slot]) LOG_I(TAG, "computer '%s' is here (first request since boot)", app->clients[slot].name);
  app->client_seen[slot] = now ? now : 1;  // 0 = never
  uint8_t used = path && !strncmp(path, "/hooks", 6) ? CLIENT_USED_HOOKS : CLIENT_USED_PAGE;
  if (!(app->client_used[slot] & used))
    LOG_I(TAG, "computer '%s' uses its key for %s", app->clients[slot].name,
          used == CLIENT_USED_HOOKS ? "Claude Code hooks" : "the web page");
  app->client_used[slot] |= used;
  if (used == CLIENT_USED_HOOKS && host && *host && strcmp(app->client_host[slot], host)) {
    snprintf(app->client_host[slot], sizeof(app->client_host[slot]), "%s", host);
    LOG_I(TAG, "computer '%s': its hooks say host '%s'", app->clients[slot].name, app->client_host[slot]);
  }
}

bool pair_name_ok(const char* in, char* out, size_t n) {
  if (!in || !out || n < 2) return false;
  while (*in == ' ') in++;  // trim the front
  size_t k = 0;
  for (; *in; in++) {
    unsigned char c = (unsigned char)*in;
    if (c < 0x20 || c > 0x7e) return false;  // printable ASCII only (the LED font, NVS, logs)
    if (k + 1 >= n || k >= APP_CLIENT_NAME_MAX) return false;  // too long: say so, don't cut it silently
    out[k++] = (char)c;
  }
  while (k && out[k - 1] == ' ') k--;  // …and the end
  out[k] = 0;
  return k > 0;
}

bool pair_rename(app_t* app, int idx, const char* name, fx_list_t* fx) {
  if (idx < 0 || idx >= APP_MAX_CLIENTS || !app->clients[idx].used) {
    LOG_W(TAG, "rename: no computer in slot %d", idx);
    return false;
  }
  char clean[sizeof(app->clients[idx].name)];
  if (!pair_name_ok(name, clean, sizeof(clean))) {
    LOG_W(TAG, "rename of '%s' refused: need 1-%d printable characters", app->clients[idx].name, APP_CLIENT_NAME_MAX);
    return false;
  }
  if (!strcmp(clean, app->clients[idx].name)) {
    LOG_I(TAG, "rename: '%s' unchanged", clean);
    return true;
  }
  // its hooks still send the old host name: remember it, so "forget" can still release what they parked
  if (!app->client_host[idx][0] && (app->client_used[idx] & CLIENT_USED_HOOKS))
    memcpy(app->client_host[idx], app->clients[idx].name, sizeof(app->client_host[idx]));  // both 24, terminated
  _Static_assert(sizeof(((app_t*)0)->client_host[0]) == sizeof(((client_t*)0)->name), "host = name size");
  LOG_I(TAG, "computer '%s' renamed '%s'", app->clients[idx].name, clean);
  snprintf(app->clients[idx].name, sizeof(app->clients[idx].name), "%s", clean);
  fx_clients_save(fx);
  return true;
}
