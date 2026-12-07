#include "core/tether.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"

static const char* TAG = "tether";

uint32_t tether_crc32(const void* data, size_t len) {
  static uint32_t table[256];
  static bool ready;
  if (!ready) {
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      table[i] = c;
    }
    ready = true;
  }
  uint32_t c = 0xFFFFFFFFu;
  const uint8_t* p = data;
  for (size_t i = 0; i < len; i++) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
  return c ^ 0xFFFFFFFFu;
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

size_t b64_encode(const uint8_t* in, size_t n, char* out) {
  size_t o = 0;
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
    out[o++] = B64[v >> 18 & 63];
    out[o++] = B64[v >> 12 & 63];
    out[o++] = i + 1 < n ? B64[v >> 6 & 63] : '=';
    out[o++] = i + 2 < n ? B64[v & 63] : '=';
  }
  return o;
}

static int b64_val(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

int b64_decode(const char* in, size_t n, uint8_t* out, size_t cap) {
  if (n % 4) return -1;
  size_t o = 0;
  for (size_t i = 0; i < n; i += 4) {
    int v[4], pad = 0;
    for (int k = 0; k < 4; k++) {
      if (in[i + k] == '=' && i + 4 == n && k >= 2) {
        v[k] = 0;
        pad++;
      } else if (pad || (v[k] = b64_val(in[i + k])) < 0) {
        return -1;
      }
    }
    uint32_t w = (uint32_t)v[0] << 18 | (uint32_t)v[1] << 12 | (uint32_t)v[2] << 6 | (uint32_t)v[3];
    size_t take = 3 - (size_t)pad;
    if (o + take > cap) return -1;
    out[o++] = (uint8_t)(w >> 16);
    if (take > 1) out[o++] = (uint8_t)(w >> 8);
    if (take > 2) out[o++] = (uint8_t)w;
  }
  return (int)o;
}

int tether_encode(char kind, uint32_t tag, const void* msg, size_t len, tether_emit_fn emit, void* ctx) {
  const uint8_t* p = msg;
  uint32_t crc = tether_crc32(msg, len);
  int n = len ? (int)((len + TETHER_CHUNK - 1) / TETHER_CHUNK) : 1;
  char line[TETHER_LINE_MAX];
  for (int i = 0; i < n; i++) {
    size_t off = (size_t)i * TETHER_CHUNK, take = len - off < TETHER_CHUNK ? len - off : TETHER_CHUNK;
    if (!len) take = 0;
    int h = snprintf(line, sizeof(line), TETHER_MAGIC "%c %u %d %d %08x ", kind, (unsigned)tag, i, n, (unsigned)crc);
    size_t o = (size_t)h + b64_encode(p + off, take, line + h);
    if (!take) line[o++] = '-';  // empty message: one chunk with a "-" payload
    line[o++] = '\n';
    emit(ctx, line, o);
  }
  return n;
}

void tether_rx_init(tether_rx_t* rx, size_t max_msg) {
  memset(rx, 0, sizeof(*rx));
  rx->max_msg = max_msg;
}

static void slot_free(tether_rx_t* rx, int i) {
  free(rx->slot[i].buf);
  memset(&rx->slot[i], 0, sizeof(rx->slot[i]));
}

void tether_rx_free(tether_rx_t* rx) {
  for (int i = 0; i < TETHER_RX_SLOTS; i++) slot_free(rx, i);
}

static tether_ev_t bad(const char* why) {
  tether_ev_t e = {.kind = TEV_BAD};
  snprintf(e.text, sizeof(e.text), "%.47s", why);
  return e;
}

tether_ev_t tether_rx_line(tether_rx_t* rx, const char* line, size_t len, uint32_t now_ms) {
  tether_ev_t ev = {.kind = TEV_NONE};
  // the magic may follow a partial log line that had no newline yet
  const char* m = NULL;
  for (size_t i = 0; i + 5 <= len; i++)
    if (!memcmp(line + i, TETHER_MAGIC, 5)) m = line + i;
  if (!m) return ev;
  char buf[TETHER_LINE_MAX + 1];
  size_t n = len - (size_t)(m - line) - 5;
  if (n > TETHER_LINE_MAX) return bad("line too long");
  memcpy(buf, m + 5, n);
  buf[n] = 0;
  while (n && (buf[n - 1] == '\r' || buf[n - 1] == ' ')) buf[--n] = 0;

  char kind = buf[0];
  unsigned tag = 0;
  if (!strcmp(buf, "R")) return (tether_ev_t){.kind = TEV_RESET};
  if (!strncmp(buf, "HELLO ", 6)) {
    ev.kind = TEV_HELLO;
    snprintf(ev.text, sizeof(ev.text), "%.47s", buf + 6);
    return ev;
  }
  if (kind == 'C' && sscanf(buf, "C %u", &tag) == 1) return (tether_ev_t){.kind = TEV_CLOSE, .tag = tag};
  if (kind == 'E') {
    int off = 0;
    if (sscanf(buf, "E %u %n", &tag, &off) < 1) return bad("bad E line");
    ev.kind = TEV_ERROR;
    ev.tag = tag;
    snprintf(ev.text, sizeof(ev.text), "%.47s", buf + off);
    return ev;
  }
  if (kind != 'Q' && kind != 'A') return bad("unknown kind");
  unsigned idx, cnt, crc;
  int off = 0;
  if (sscanf(buf + 2, "%u %u %u %8x %n", &tag, &idx, &cnt, &crc, &off) < 4 || !off) return bad("bad header");
  const char* b64 = buf + 2 + off;
  size_t b64n = strlen(b64);
  if (cnt == 0 || idx >= cnt || (size_t)cnt * TETHER_CHUNK > rx->max_msg + TETHER_CHUNK) {
    ev = bad("too big / bad index");
    ev.tag = tag;
    return ev;
  }

  // find or open the reassembly slot for this tag
  int s = -1;
  for (int i = 0; i < TETHER_RX_SLOTS; i++)
    if (rx->slot[i].used && rx->slot[i].tag == tag && rx->slot[i].kind == kind) s = i;
  if (s >= 0 && (rx->slot[s].crc != crc || rx->slot[s].n != cnt)) {  // a new message reusing the tag
    LOG_W(TAG, "tag %u restarted; dropping partial message", tag);
    slot_free(rx, s);
    s = -1;
  }
  if (s < 0) {
    if (idx != 0) {
      ev = bad("chunk without start");
      ev.tag = tag;
      return ev;
    }
    int oldest = 0;
    for (int i = 0; i < TETHER_RX_SLOTS && s < 0; i++)
      if (!rx->slot[i].used) s = i;
      else if (rx->slot[i].seen_ms < rx->slot[oldest].seen_ms) oldest = i;
    if (s < 0) {
      LOG_W(TAG, "all %d slots busy; evicting tag %u", TETHER_RX_SLOTS, (unsigned)rx->slot[oldest].tag);
      slot_free(rx, oldest);
      s = oldest;
    }
    rx->slot[s].used = true;
    rx->slot[s].kind = kind;
    rx->slot[s].tag = tag;
    rx->slot[s].crc = crc;
    rx->slot[s].n = (uint16_t)cnt;
    rx->slot[s].buf = malloc((size_t)cnt * TETHER_CHUNK + 1);
    if (!rx->slot[s].buf) {
      slot_free(rx, s);
      ev = bad("out of memory");
      ev.tag = tag;
      return ev;
    }
  }
  if (idx != rx->slot[s].got) {  // lost or garbled chunk: the whole message is void
    slot_free(rx, s);
    ev = bad("chunk out of order (lost line?)");
    ev.tag = tag;
    return ev;
  }
  int got = 0;
  if (!(cnt == 1 && b64n == 1 && b64[0] == '-')) {
    got = b64_decode(b64, b64n, rx->slot[s].buf + rx->slot[s].len, TETHER_CHUNK);
    if (got < 0 || (idx + 1 < cnt && got != TETHER_CHUNK)) {
      slot_free(rx, s);
      ev = bad("bad base64 / short chunk");
      ev.tag = tag;
      return ev;
    }
  }
  rx->slot[s].len += (size_t)got;
  rx->slot[s].got++;
  rx->slot[s].seen_ms = now_ms;
  if (rx->slot[s].got < cnt) return ev;  // TEV_NONE: need more

  uint32_t actual = tether_crc32(rx->slot[s].buf, rx->slot[s].len);
  if (actual != crc) {
    slot_free(rx, s);
    ev = bad("crc mismatch");
    ev.tag = tag;
    return ev;
  }
  ev.kind = TEV_MSG;
  ev.msg_kind = kind;
  ev.tag = tag;
  ev.data = rx->slot[s].buf;
  ev.len = rx->slot[s].len;
  ev.data[ev.len] = 0;
  rx->slot[s].buf = NULL;  // ownership → caller
  slot_free(rx, s);
  return ev;
}

bool tether_req_relayed(char** method) {
  if (!method || !*method || (*method)[0] != '!') return false;
  (*method)++;
  return true;
}

int tether_req_split(char* msg, size_t len, char** method, char** path, char** host, char** token) {
  char* nl = memchr(msg, '\n', len);
  if (!nl) return -1;
  *nl = 0;
  char* f[4] = {0};
  char* save = NULL;
  int k = 0;
  for (char* t = strtok_r(msg, " ", &save); t && k < 4; t = strtok_r(NULL, " ", &save)) f[k++] = t;
  if (k != 4) return -1;
  *method = f[0];
  *path = f[1];
  *host = strcmp(f[2], "-") ? f[2] : NULL;
  *token = strcmp(f[3], "-") ? f[3] : NULL;
  return (int)(nl + 1 - msg);
}
