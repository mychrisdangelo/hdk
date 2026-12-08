// SHA-256 (FIPS 180-4) + the encodings pinned HTTPS needs, in pure C so the core (pairing codes, pin strings) runs
// the same in unit tests, the simulator and on the device. Not constant-time-sensitive here: it hashes public values
// (public-key fingerprints, nonces the computer chose and the commitment it sent).
#pragma once
#include <stddef.h>
#include <stdint.h>

#define SHA256_LEN 32
#define SHA256_HEX_LEN 64  // + 1 for the NUL
#define SHA256_B64_LEN 44  // base64 of 32 bytes (with one '='), + 1 for the NUL

typedef struct {
  uint32_t h[8];
  uint64_t bits;
  uint8_t buf[64];
  size_t n;
} sha256_t;

void sha256_init(sha256_t* c);
void sha256_update(sha256_t* c, const void* data, size_t len);
void sha256_final(sha256_t* c, uint8_t out[SHA256_LEN]);
void sha256(const void* data, size_t len, uint8_t out[SHA256_LEN]);

// Lower-case hex of `len` bytes into out (2*len+1 bytes).
void hex_encode(const uint8_t* in, size_t len, char* out);
// Standard base64 (RFC 4648, with padding) into out (4*ceil(len/3)+1 bytes) — the form curl's --pinnedpubkey
// sha256//<base64> takes.
void base64_encode(const uint8_t* in, size_t len, char* out);
// true when s is exactly n lower/upper-case hex characters.
int is_hex_n(const char* s, size_t n);
