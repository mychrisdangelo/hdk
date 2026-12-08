// The Tidbyt's own HTTPS identity: an EC P-256 key + a self-signed certificate, made on the device (first boot, or a
// rotation) and kept in NVS "cttls" ("key" PEM, "crt" PEM, "serial"). Computers never trust it through a CA; they
// pin its public key (curl --pinnedpubkey sha256//<pin>) after a pairing code bound to it (core/pairing.h).
// The private key never leaves the device: not logged, not on any API, not in health.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
  char* key_pem;   // malloc'd (PSRAM), NUL-terminated; length includes the NUL (esp-tls wants that)
  size_t key_len;
  char* crt_pem;
  size_t crt_len;
  char pin[45];        // base64 SHA-256 of the DER SubjectPublicKeyInfo
  uint32_t serial;     // 1 = first key; each rotation +1
  uint32_t gen_ms;     // 0 = loaded from NVS
} tls_key_t;

// Load the saved key, or make (and save) one. `cn` names the certificate ("claude-tidbyt-2374"). 0 on success.
int tls_key_load_or_make(tls_key_t* k, const char* cn);
// Make a new key with serial+1, save it (replacing the old one), and return it in k. 0 on success; on failure the old
// key stays in NVS and k is untouched.
int tls_key_rotate(tls_key_t* k, const char* cn);
void tls_key_free(tls_key_t* k);  // wipes the private key bytes before freeing

// HTTPS ONLY (the core's app->tls.https_only), NVS "cttls"/"only". load: false when never saved.
bool tls_only_load(void);
void tls_only_save(bool on);
