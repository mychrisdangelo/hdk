// HTTPS with a pinned key, the core's half: SHA-256/base64, pinned pairing (commit → nonce → reveal → code bound to
// the Tidbyt's key pin), HTTPS ONLY, which computers still use plain HTTP, key rotation's confirm. The shells' half
// (the key, the TLS server, curl's pin check) is covered by test/integration/test_https.py through tools/tls_front.py.
#include "../harness.h"
#include "core/api_json.h"
#include "core/pairing.h"
#include "core/sha256.h"

#define PIN "okn3dhGjZBkLwPa9Ca5yJl838NndcGK1aEolgXBZvUs="
#define NC "00112233445566778899aabbccddeeff"
#define NC_COMMIT "5947d7c33d783f94b3b4c1a96ebc8991ed28f1b069b71e03376cba8caa98a720"  // sha256(NC as text)

static char body[8192];
static int last_tls_op = -1, tls_fx;
static bool last_only;

// One request with every link flag; returns the status, body in `body`, notes FX_TLS.
static int call(const char* method, const char* path, const char* b, const char* token, bool secure, bool trusted,
                bool setup_link) {
  http_req_t r = {.method = method, .path = path, .body = b, .body_len = b ? strlen(b) : 0, .token = token,
                  .req_id = next_id++, .secure = secure, .trusted = trusted, .setup_link = setup_link, .host = "mac-a"};
  router_handle(&app, &r, now, &fx);
  fx_t* f = reply_for(r.req_id);
  int st = f ? f->status : -1;
  snprintf(body, sizeof(body), "%.*s", f ? (int)f->body_len : 0, f && f->body ? f->body : "");
  for (int i = 0; i < fx.n; i++)
    if (fx.v[i].kind == FX_TLS) {
      tls_fx++;
      last_tls_op = fx.v[i].tls_op;
      last_only = fx.v[i].https_only;
    }
  fx_free(&fx);
  return st;
}

static void field(const char* key, char* out, size_t n) {
  char pat[32];
  snprintf(pat, sizeof(pat), "\"%s\":\"", key);
  const char* p = strstr(body, pat);
  out[0] = 0;
  if (!p) return;
  p += strlen(pat);
  size_t k = 0;
  while (*p && *p != '"' && k + 1 < n) out[k++] = *p++;
  out[k] = 0;
}

static void with_key(void) {
  app.tls.on = true;
  app.tls.port = 443;
  snprintf(app.tls.pin, sizeof(app.tls.pin), "%s", PIN);
  snprintf(app.token, sizeof(app.token), "dev-token");  // like the device on WiFi
  tls_fx = 0;
  last_tls_op = -1;
}

static void test_sha256_and_base64_vectors(void) {
  uint8_t d[SHA256_LEN];
  char hex[SHA256_HEX_LEN + 1], b64[SHA256_B64_LEN + 1];
  sha256("abc", 3, d);
  hex_encode(d, sizeof(d), hex);
  TEST_ASSERT_EQUAL_STRING("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", hex);
  base64_encode(d, sizeof(d), b64);
  TEST_ASSERT_EQUAL_STRING("ungWv48Bz+pBQUDeXa4iI7ADYaOWF3qctBD/YfIAFa0=", b64);
  sha256("", 0, d);
  hex_encode(d, sizeof(d), hex);
  TEST_ASSERT_EQUAL_STRING("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", hex);
  static char a1000[1000];
  memset(a1000, 'a', sizeof(a1000));
  sha256_t c;  // in uneven pieces: crosses block boundaries
  sha256_init(&c);
  sha256_update(&c, a1000, 1);
  sha256_update(&c, a1000 + 1, 63);
  sha256_update(&c, a1000 + 64, 100);
  sha256_update(&c, a1000 + 164, 836);
  sha256_final(&c, d);
  hex_encode(d, sizeof(d), hex);
  TEST_ASSERT_EQUAL_STRING("41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3", hex);
  base64_encode((const uint8_t*)"ab", 2, b64);
  TEST_ASSERT_EQUAL_STRING("YWI=", b64);
  TEST_ASSERT_TRUE(is_hex_n(NC, 32));
  TEST_ASSERT_FALSE(is_hex_n("0011zz", 6));
  TEST_ASSERT_FALSE(is_hex_n(NC, 31));
}

static void test_pair_code_matches_connect_py(void) {
  char code[5];
  pair_code_pinned(PIN, NC, "ffeeddccbbaa99887766554433221100", code);
  TEST_ASSERT_EQUAL_STRING("2849", code);  // web/connect.py pair_code(), same inputs
  pair_code_pinned("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=", NC, "ffeeddccbbaa99887766554433221100", code);
  TEST_ASSERT_NOT_EQUAL(0, strcmp("2849", code));  // another key, another code
}

static void test_pinned_pairing_binds_the_code_to_the_key(void) {
  with_key();
  // not over HTTPS: no pinned pairing (the pin would mean nothing)
  TEST_ASSERT_EQUAL_INT(400, call("POST", "/api/v1/pair", "{\"name\":\"mac-a\",\"commit\":\"" NC_COMMIT "\"}", NULL, false, false, false));
  TEST_ASSERT_EQUAL_INT(400, call("POST", "/api/v1/pair", "{\"name\":\"mac-a\",\"commit\":\"zz\"}", NULL, true, false, false));
  TEST_ASSERT_EQUAL_INT(202, call("POST", "/api/v1/pair", "{\"name\":\"mac-a\",\"commit\":\"" NC_COMMIT "\"}", NULL, true, false, false));
  char id[24], nd[40], path[64], code[8];
  field("pair_id", id, sizeof(id));
  field("nonce", nd, sizeof(nd));
  TEST_ASSERT_TRUE(is_hex_n(nd, 32));
  TEST_ASSERT_NULL(strstr(body, "\"code\""));  // no code before the reveal
  TEST_ASSERT_TRUE(pair_waiting(&app));
  press(BTN_CROSS, 0);  // nothing to compare yet: ✕ does nothing
  fx_free(&fx);
  TEST_ASSERT_TRUE(pair_waiting(&app));
  TEST_ASSERT_EQUAL_STRING("", app.pair.token);
  snprintf(path, sizeof(path), "/api/v1/pair/%s", id);
  TEST_ASSERT_EQUAL_INT(400, call("POST", path, "{\"reveal\":\"" NC "\"}", NULL, false, false, false));  // plain HTTP
  TEST_ASSERT_EQUAL_INT(200, call("POST", path, "{\"reveal\":\"" NC "\"}", NULL, true, false, false));
  field("code", code, sizeof(code));
  char want[5];
  pair_code_pinned(PIN, NC, nd, want);
  TEST_ASSERT_EQUAL_STRING(want, code);
  TEST_ASSERT_EQUAL_STRING(want, app.pair.code);  // what the Tidbyt shows
  TEST_ASSERT_EQUAL_INT(409, call("POST", path, "{\"reveal\":\"" NC "\"}", NULL, true, false, false));  // once
  press(BTN_CROSS, 0);
  fx_free(&fx);
  TEST_ASSERT_EQUAL_INT(404, call("GET", path, NULL, NULL, false, false, false));  // the token never goes over HTTP
  TEST_ASSERT_EQUAL_INT(200, call("GET", path, NULL, NULL, true, false, false));
  char tok[40];
  field("token", tok, sizeof(tok));
  TEST_ASSERT_EQUAL_INT(32, (int)strlen(tok));
  TEST_ASSERT_EQUAL_INT(1, pair_client_count(&app));
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/state", NULL, tok, true, false, false));
}

static void test_pinned_pairing_wrong_reveal_ends_it(void) {
  with_key();
  TEST_ASSERT_EQUAL_INT(202, call("POST", "/api/v1/pair", "{\"name\":\"mac-a\",\"commit\":\"" NC_COMMIT "\"}", NULL, true, false, false));
  char id[24], path[64];
  field("pair_id", id, sizeof(id));
  snprintf(path, sizeof(path), "/api/v1/pair/%s", id);
  TEST_ASSERT_EQUAL_INT(400, call("POST", path, "{\"reveal\":\"ffeeddccbbaa99887766554433221100\"}", NULL, true, false, false));
  TEST_ASSERT_FALSE(pair_waiting(&app));  // a reveal that doesn't match its commitment: the request is gone
  TEST_ASSERT_EQUAL_INT(404, call("POST", path, "{\"reveal\":\"" NC "\"}", NULL, true, false, false));
  app.tls.pin[0] = 0;  // no key (sim without a TLS front, key failed): no pinned pairing
  TEST_ASSERT_EQUAL_INT(503, call("POST", "/api/v1/pair", "{\"name\":\"mac-a\",\"commit\":\"" NC_COMMIT "\"}", NULL, true, false, false));
}

static void test_legacy_pairing_still_works_over_both(void) {
  with_key();
  TEST_ASSERT_EQUAL_INT(202, call("POST", "/api/v1/pair", "{\"name\":\"old-mac\"}", NULL, false, false, false));
  char code[8];
  field("code", code, sizeof(code));
  TEST_ASSERT_EQUAL_INT(4, (int)strlen(code));
  TEST_ASSERT_FALSE(app.pair.pinned);
}

static void test_https_only_refuses_plain_http_from_the_lan(void) {
  with_key();
  app.tls.on = false;
  TEST_ASSERT_EQUAL_INT(409, call("POST", "/api/v1/tls", "{\"https_only\":true}", "dev-token", true, false, false));  // no server
  app.tls.on = true;
  TEST_ASSERT_EQUAL_INT(401, call("POST", "/api/v1/tls", "{\"https_only\":true}", NULL, true, false, false));
  TEST_ASSERT_EQUAL_INT(400, call("POST", "/api/v1/tls", "{\"https_only\":1}", "dev-token", true, false, false));
  TEST_ASSERT_EQUAL_INT(200, call("POST", "/api/v1/tls", "{\"https_only\":true}", "dev-token", true, false, false));
  TEST_ASSERT_TRUE(app.tls.https_only);
  TEST_ASSERT_EQUAL_INT(1, tls_fx);
  TEST_ASSERT_EQUAL_INT(TLS_SAVE_ONLY, last_tls_op);
  TEST_ASSERT_TRUE(last_only);
  // plain HTTP from the LAN: a key gets nothing
  TEST_ASSERT_EQUAL_INT(403, call("GET", "/api/v1/state", NULL, "dev-token", false, false, false));
  TEST_ASSERT_NOT_NULL(strstr(body, "HTTPS only"));
  TEST_ASSERT_EQUAL_INT(403, call("POST", "/api/v1/pair", "{\"name\":\"x\"}", NULL, false, false, false));
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/", NULL, NULL, false, false, false));  // the page moves to https://
  TEST_ASSERT_NOT_NULL(strstr(body, "'https://'"));
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/health", NULL, "dev-token", false, false, false));
  TEST_ASSERT_NOT_NULL(strstr(body, "\"authed\":false"));  // "are you there" only
  TEST_ASSERT_NOT_NULL(strstr(body, "\"https\":443"));
  // HTTPS, the USB cable and the setup network are not plain LAN HTTP
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/state", NULL, "dev-token", true, false, false));
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/state", NULL, NULL, false, true, false));
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/setup", NULL, NULL, false, false, true));
  // turning it off again: over HTTPS or USB (plain HTTP can't, it is refused like everything else)
  TEST_ASSERT_EQUAL_INT(403, call("POST", "/api/v1/tls", "{\"https_only\":false}", "dev-token", false, false, false));
  TEST_ASSERT_EQUAL_INT(200, call("POST", "/api/v1/tls", "{\"https_only\":false}", NULL, false, true, false));
  TEST_ASSERT_FALSE(app.tls.https_only);
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/state", NULL, "dev-token", false, false, false));
}

static void test_tls_lists_computers_still_on_http(void) {
  with_key();
  client_t c[2] = {{.used = true, .name = "old-mac", .token = "0123456789abcdef0123456789abcdef", .seq = 1},
                   {.used = true, .name = "new-mac", .token = "fedcba9876543210fedcba9876543210", .seq = 2}};
  pair_load(&app, c, 2);
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/state", NULL, "0123456789abcdef0123456789abcdef", false, false, false));
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/state", NULL, "fedcba9876543210fedcba9876543210", true, false, false));
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/tls", NULL, "fedcba9876543210fedcba9876543210", true, false, false));
  cJSON* r = cJSON_Parse(body);
  TEST_ASSERT_NOT_NULL(r);
  TEST_ASSERT_EQUAL_STRING(PIN, cJSON_GetStringValue(cJSON_GetObjectItem(r, "pin")));
  const cJSON* still = cJSON_GetObjectItem(r, "still_http");
  TEST_ASSERT_EQUAL_INT(1, cJSON_GetArraySize(still));
  TEST_ASSERT_EQUAL_STRING("old-mac", cJSON_GetStringValue(cJSON_GetArrayItem(still, 0)));
  const cJSON* cs = cJSON_GetObjectItem(r, "computers");
  TEST_ASSERT_EQUAL_STRING("http", cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(cs, 0), "link")));
  TEST_ASSERT_EQUAL_STRING("https", cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(cs, 1), "link")));
  cJSON_Delete(r);
  TEST_ASSERT_EQUAL_INT(401, call("GET", "/api/v1/tls", NULL, NULL, true, false, false));  // needs a key
}

static void test_rotation_needs_confirm(void) {
  with_key();
  TEST_ASSERT_EQUAL_INT(401, call("POST", "/api/v1/tls/rotate", "{\"confirm\":\"rotate\"}", NULL, true, false, false));
  TEST_ASSERT_EQUAL_INT(400, call("POST", "/api/v1/tls/rotate", "{}", "dev-token", true, false, false));
  TEST_ASSERT_EQUAL_INT(0, tls_fx);
  TEST_ASSERT_EQUAL_INT(202, call("POST", "/api/v1/tls/rotate", "{\"confirm\":\"rotate\"}", "dev-token", true, false, false));
  TEST_ASSERT_EQUAL_INT(TLS_ROTATE, last_tls_op);
  TEST_ASSERT_TRUE(app.tls.rotating);
  TEST_ASSERT_EQUAL_INT(409, call("POST", "/api/v1/tls/rotate", "{\"confirm\":\"rotate\"}", "dev-token", true, false, false));
}

static void test_health_reports_tls(void) {
  with_key();
  app.tls.handshakes = 7;
  app.tls.hs_us_avg = 312000;
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/health", NULL, "dev-token", true, false, false));
  cJSON* r = cJSON_Parse(body);
  TEST_ASSERT_NOT_NULL(r);  // still valid JSON with the extra section
  const cJSON* t = cJSON_GetObjectItem(r, "tls");
  TEST_ASSERT_EQUAL_STRING(PIN, cJSON_GetStringValue(cJSON_GetObjectItem(t, "pin")));
  TEST_ASSERT_EQUAL_INT(7, cJSON_GetObjectItem(t, "handshakes")->valueint);
  TEST_ASSERT_EQUAL_INT(312000, cJSON_GetObjectItem(t, "hs_us_avg")->valueint);
  TEST_ASSERT_EQUAL_INT(443, cJSON_GetObjectItem(r, "https")->valueint);
  cJSON_Delete(r);
}

static void test_connect_screen_waits_for_the_code(void) {
  with_key();
  TEST_ASSERT_EQUAL_INT(202, call("POST", "/api/v1/pair", "{\"name\":\"mac-a\",\"commit\":\"" NC_COMMIT "\"}", NULL, true, false, false));
  fb_t fb;
  app_render(&app, &fb, now);  // "CODE ----" + TLS: draws without a code
  TEST_ASSERT_TRUE(app.pair.pinned);
  TEST_ASSERT_EQUAL_STRING("", app.pair.code);
}

static void test_the_computer_can_withdraw_its_request(void) {
  with_key();
  TEST_ASSERT_EQUAL_INT(202, call("POST", "/api/v1/pair", "{\"name\":\"mac-a\",\"commit\":\"" NC_COMMIT "\"}", NULL, true, false, false));
  char id[24], path[64];
  field("pair_id", id, sizeof(id));
  snprintf(path, sizeof(path), "/api/v1/pair/%s", id);
  TEST_ASSERT_EQUAL_INT(200, call("POST", path, "{\"reveal\":\"" NC "\"}", NULL, true, false, false));
  TEST_ASSERT_EQUAL_INT(400, call("DELETE", path, NULL, NULL, false, false, false));  // not over plain HTTP
  TEST_ASSERT_TRUE(pair_waiting(&app));
  TEST_ASSERT_EQUAL_INT(404, call("DELETE", "/api/v1/pair/0000000000000000", NULL, NULL, true, false, false));
  TEST_ASSERT_TRUE(pair_waiting(&app));
  TEST_ASSERT_EQUAL_INT(200, call("DELETE", path, NULL, NULL, true, false, false));  // the code didn't match
  TEST_ASSERT_FALSE(pair_waiting(&app));  // CONNECT? is gone: ✕ can't approve it any more
  press(BTN_CROSS, 0);
  fx_free(&fx);
  TEST_ASSERT_EQUAL_INT(0, pair_client_count(&app));
  TEST_ASSERT_EQUAL_INT(404, call("GET", path, NULL, NULL, true, false, false));
}

static void test_https_only_revokes_a_key_sent_in_cleartext(void) {
  with_key();
  client_t c[2] = {{.used = true, .name = "old-mac", .token = "0123456789abcdef0123456789abcdef", .seq = 1},
                   {.used = true, .name = "new-mac", .token = "fedcba9876543210fedcba9876543210", .seq = 2}};
  pair_load(&app, c, 2);
  TEST_ASSERT_EQUAL_INT(200, call("POST", "/api/v1/tls", "{\"https_only\":true}", "dev-token", true, false, false));
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/health", NULL, "0123456789abcdef0123456789abcdef", false, false, false));
  TEST_ASSERT_EQUAL_INT(1, pair_client_count(&app));  // old-mac's key crossed the WiFi readable: revoked
  TEST_ASSERT_EQUAL_INT(401, call("GET", "/api/v1/state", NULL, "0123456789abcdef0123456789abcdef", true, false, false));
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/state", NULL, "fedcba9876543210fedcba9876543210", true, false, false));
  // a wrong token over plain HTTP revokes nothing; the firmware's developer token can't be revoked (logged)
  call("GET", "/api/v1/state", NULL, "ffffffffffffffffffffffffffffffff", false, false, false);
  call("GET", "/api/v1/state", NULL, "dev-token", false, false, false);
  TEST_ASSERT_EQUAL_INT(1, pair_client_count(&app));
  // with HTTPS ONLY off, plain HTTP keys keep working (nothing revoked)
  TEST_ASSERT_EQUAL_INT(200, call("POST", "/api/v1/tls", "{\"https_only\":false}", NULL, false, true, false));
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/state", NULL, "fedcba9876543210fedcba9876543210", false, false, false));
  TEST_ASSERT_EQUAL_INT(1, pair_client_count(&app));
}

static void test_turning_https_only_on_revokes_keys_already_sent_in_cleartext(void) {
  with_key();
  client_t c[3] = {{.used = true, .name = "old-mac", .token = "0123456789abcdef0123456789abcdef", .seq = 1},
                   {.used = true, .name = "new-mac", .token = "fedcba9876543210fedcba9876543210", .seq = 2},
                   {.used = true, .name = "quiet-mac", .token = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", .seq = 3}};
  pair_load(&app, c, 3);
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/state", NULL, "0123456789abcdef0123456789abcdef", false, false, false));
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/state", NULL, "fedcba9876543210fedcba9876543210", true, false, false));
  // new-mac turns HTTPS ONLY on over HTTPS: old-mac's key already crossed the WiFi readable → revoked at once
  TEST_ASSERT_EQUAL_INT(200, call("POST", "/api/v1/tls", "{\"https_only\":true}", "fedcba9876543210fedcba9876543210", true, false, false));
  TEST_ASSERT_EQUAL_INT(401, call("GET", "/api/v1/state", NULL, "0123456789abcdef0123456789abcdef", true, false, false));
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/state", NULL, "fedcba9876543210fedcba9876543210", true, false, false));
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/state", NULL, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", true, false, false));  // never seen in clear
  TEST_ASSERT_EQUAL_INT(2, pair_client_count(&app));
}

static void test_the_computer_turning_https_only_on_is_never_locked_out(void) {
  with_key();
  client_t c[1] = {{.used = true, .name = "mac", .token = "0123456789abcdef0123456789abcdef", .seq = 1}};
  pair_load(&app, c, 1);
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/state", NULL, "0123456789abcdef0123456789abcdef", false, false, false));
  TEST_ASSERT_EQUAL_INT(200, call("POST", "/api/v1/tls", "{\"https_only\":true}", "0123456789abcdef0123456789abcdef", true, false, false));
  TEST_ASSERT_EQUAL_INT(1, pair_client_count(&app));
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/state", NULL, "0123456789abcdef0123456789abcdef", true, false, false));
}

static void test_rotation_revokes_every_computer(void) {
  with_key();
  client_t c[2] = {{.used = true, .name = "mac-a", .token = "0123456789abcdef0123456789abcdef", .seq = 1},
                   {.used = true, .name = "mac-b", .token = "fedcba9876543210fedcba9876543210", .seq = 2}};
  pair_load(&app, c, 2);
  TEST_ASSERT_EQUAL_INT(202, call("POST", "/api/v1/tls/rotate", "{\"confirm\":\"rotate\"}", "fedcba9876543210fedcba9876543210", true, false, false));
  TEST_ASSERT_NOT_NULL(strstr(body, "\"revoked\":2"));
  TEST_ASSERT_EQUAL_INT(0, pair_client_count(&app));
  TEST_ASSERT_EQUAL_INT(401, call("GET", "/api/v1/state", NULL, "fedcba9876543210fedcba9876543210", true, false, false));
  TEST_ASSERT_EQUAL_INT(200, call("GET", "/api/v1/state", NULL, "dev-token", true, false, false));  // the firmware's own
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_sha256_and_base64_vectors);
  RUN_TEST(test_pair_code_matches_connect_py);
  RUN_TEST(test_pinned_pairing_binds_the_code_to_the_key);
  RUN_TEST(test_pinned_pairing_wrong_reveal_ends_it);
  RUN_TEST(test_legacy_pairing_still_works_over_both);
  RUN_TEST(test_https_only_refuses_plain_http_from_the_lan);
  RUN_TEST(test_tls_lists_computers_still_on_http);
  RUN_TEST(test_rotation_needs_confirm);
  RUN_TEST(test_health_reports_tls);
  RUN_TEST(test_connect_screen_waits_for_the_code);
  RUN_TEST(test_the_computer_can_withdraw_its_request);
  RUN_TEST(test_https_only_revokes_a_key_sent_in_cleartext);
  RUN_TEST(test_turning_https_only_on_revokes_keys_already_sent_in_cleartext);
  RUN_TEST(test_the_computer_turning_https_only_on_is_never_locked_out);
  RUN_TEST(test_rotation_revokes_every_computer);
  return UNITY_END();
}
