// USB tether wire protocol v1: HTTP requests/answers carried over a serial line that is ALSO the
// device log stream. Everything is newline-terminated ASCII so log lines can interleave between
// (not inside) our lines; every message carries a CRC32 so corruption is detected, never acted on.
//
//   host → device   @TB1 Q <tag> <idx> <n> <crc32> <b64>   request chunk  (msg = "METHOD PATH HOST TOKEN\n" body)
//                   @TB1 C <tag>                           HTTP client went away (cancel parked request)
//                   @TB1 R                                 bridge (re)started: forget every tether request
//   device → host   @TB1 A <tag> <idx> <n> <crc32> <b64>   answer chunk   (msg = "STATUS CONTENT-TYPE\n" body)
//                   @TB1 E <tag> <reason>                  request could not be handled (bad crc, too big…)
//                   @TB1 HELLO <api> <boot_id>             device booted / acknowledged R
//
// HOST / TOKEN are "-" when absent. Chunks carry TETHER_CHUNK raw bytes (last may be shorter).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TETHER_MAGIC "@TB1 "
#define TETHER_CHUNK 192          // raw bytes per line → 256 base64 chars
#define TETHER_LINE_MAX 320       // longest line we ever emit
#define TETHER_RX_SLOTS 4         // messages being reassembled at once

uint32_t tether_crc32(const void* data, size_t len);  // standard CRC-32 (same as zlib.crc32)
size_t b64_encode(const uint8_t* in, size_t n, char* out);                  // returns chars written (no NUL)
int b64_decode(const char* in, size_t n, uint8_t* out, size_t cap);         // strict; returns bytes or -1

typedef void (*tether_emit_fn)(void* ctx, const char* line, size_t len);  // line includes trailing '\n'
// Encodes one message as chunk lines of `kind` ('Q' or 'A'). Returns number of lines.
int tether_encode(char kind, uint32_t tag, const void* msg, size_t len, tether_emit_fn emit, void* ctx);

typedef enum { TEV_NONE, TEV_MSG, TEV_CLOSE, TEV_RESET, TEV_HELLO, TEV_ERROR, TEV_BAD } tether_ev_kind_t;
typedef struct {
  tether_ev_kind_t kind;
  char msg_kind;     // 'Q' / 'A' for TEV_MSG
  uint32_t tag;
  uint8_t* data;     // TEV_MSG: malloc'd, NUL-terminated (len excludes NUL); caller frees
  size_t len;
  char text[48];     // TEV_ERROR reason / TEV_HELLO boot id / TEV_BAD why
} tether_ev_t;

typedef struct {
  struct {
    bool used;
    char kind;
    uint32_t tag, crc;
    uint16_t n, got;
    uint8_t* buf;
    size_t len;
    uint32_t seen_ms;
  } slot[TETHER_RX_SLOTS];
  size_t max_msg;
} tether_rx_t;

void tether_rx_init(tether_rx_t* rx, size_t max_msg);
void tether_rx_free(tether_rx_t* rx);
// Feed one line (without the '\n'). Non-tether lines (logs) return TEV_NONE. A tag that is still
// incomplete after `stale_ms` is dropped when a new message needs its slot.
tether_ev_t tether_rx_line(tether_rx_t* rx, const char* line, size_t len, uint32_t now_ms);

// A METHOD starting with '!' ("!POST") = the bridge relayed it from another machine (bridge.py --relay): it is a
// network request, NOT the cable, so it is never trusted (needs a token, never the setup network's rights).
// Strips the '!' in place and returns true for such requests. Old firmware rejects "!POST", which fails safe.
bool tether_req_relayed(char** method);

// Request header "METHOD PATH HOST TOKEN\n": parses in place (writes NULs). Returns body offset or -1.
int tether_req_split(char* msg, size_t len, char** method, char** path, char** host, char** token);
