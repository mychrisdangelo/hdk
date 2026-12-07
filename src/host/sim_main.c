// Claude Tidbyt simulator: the real core (router + reducer + views) behind a POSIX HTTP server.
//
//   python3 tools/tb.py sim [--port 8064] [--listen 127.0.0.1] [--token T] [--timeout-ms N] [--term] [--record DIR]
//
// --term draws the 64x32 screen in this terminal (half-block truecolor) and reads the keyboard as the
// controller: arrows=d-pad  x/space/enter=✕  o=○  t=△  s=□  q/e=L1/R1  a=R2+✕ (always)  p=PS.
// Without --term it runs headless (logs to stderr) and is driven via HTTP (/api/v1/input).
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "core/app.h"
#include "core/log.h"
#include "core/router.h"

static const char* TAG = "sim";

#define MAX_CONNS 64
#define MAX_REQ (4 * 1024 * 1024)  // Write/Edit tool_input can be large

typedef struct {
  int fd;
  char* buf;
  size_t len, cap;
  bool parked;
  uint32_t req_id;
} conn_t;

static conn_t conns[MAX_CONNS];
static app_t app;
static uint32_t next_req = 1;
static bool term_mode;
static struct termios saved_tio;
static bool tio_saved;
static volatile sig_atomic_t quit;
static const char* record_dir;  // --record DIR: save every hook body (fixture capture)
static unsigned record_n;

static uint32_t now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static void restore_term(void) {
  if (tio_saved) tcsetattr(STDIN_FILENO, TCSANOW, &saved_tio);
  if (term_mode) printf("\x1b[0m\x1b[?25h\n");
}

static void on_signal(int sig) {
  (void)sig;
  quit = 1;
}

// ---------------------------------------------------------------- connections

static void conn_close(conn_t* c) {
  if (c->fd >= 0) close(c->fd);
  free(c->buf);
  memset(c, 0, sizeof(*c));
  c->fd = -1;
}

static conn_t* conn_by_req(uint32_t id) {
  for (int i = 0; i < MAX_CONNS; i++)
    if (conns[i].fd >= 0 && conns[i].req_id == id) return &conns[i];
  return NULL;
}

static const char* reason(int status) {
  switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 404: return "Not Found";
    default: return "Error";
  }
}

static void write_all(int fd, const char* p, size_t n) {
  while (n) {
    ssize_t w = write(fd, p, n);
    if (w < 0 && errno == EINTR) continue;
    if (w <= 0) {
      LOG_W(TAG, "write failed: %s", strerror(errno));
      return;
    }
    p += w;
    n -= (size_t)w;
  }
}

static void run_effects(fx_list_t* fx) {
  for (int i = 0; i < fx->n; i++) {
    fx_t* f = &fx->v[i];
    if (f->kind == FX_PAD) {
      LOG_I(TAG, "pad: lightbar #%02x%02x%02x rumble=%ums", f->r, f->g, f->b, f->rumble_ms);
      continue;
    }
    conn_t* c = conn_by_req(f->req_id);
    if (!c) {
      LOG_W(TAG, "reply for req %u but client is gone", (unsigned)f->req_id);
      continue;
    }
    char hdr[256];
    int n = snprintf(hdr, sizeof(hdr),
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                     f->status, reason(f->status), f->content_type, f->body_len);
    write_all(c->fd, hdr, (size_t)n);
    write_all(c->fd, f->body, f->body_len);
    LOG_I(TAG, "-> req %u %d (%zu bytes)%s", (unsigned)f->req_id, f->status, f->body_len,
          c->parked ? " [was parked]" : "");
    conn_close(c);
  }
  fx_free(fx);
}

// Returns pointer to header value (in-place, NUL-terminated by caller's copy) or NULL.
static const char* header(char* headers, const char* name, char* out, size_t n) {
  size_t nl = strlen(name);
  for (char* line = headers; line && *line;) {
    char* eol = strstr(line, "\r\n");
    if (!eol) break;
    if ((size_t)(eol - line) > nl && !strncasecmp(line, name, nl) && line[nl] == ':') {
      const char* v = line + nl + 1;
      while (*v == ' ') v++;
      size_t len = (size_t)(eol - v);
      if (len >= n) len = n - 1;
      memcpy(out, v, len);
      out[len] = 0;
      return out;
    }
    line = eol + 2;
  }
  return NULL;
}

// Try to handle a complete request in c->buf. Returns true when the request was dispatched.
static bool try_dispatch(conn_t* c) {
  char* end = memmem(c->buf, c->len, "\r\n\r\n", 4);
  if (!end) return false;
  size_t head_len = (size_t)(end - c->buf) + 4;
  char headers[8192];
  size_t hl = head_len < sizeof(headers) - 1 ? head_len : sizeof(headers) - 1;
  memcpy(headers, c->buf, hl);
  headers[hl] = 0;
  char cl[32], token[64], host[64];
  size_t body_len = header(headers, "Content-Length", cl, sizeof(cl)) ? (size_t)strtoul(cl, NULL, 10) : 0;
  if (c->len < head_len + body_len) return false;

  char method[8] = "", path[256] = "";
  sscanf(headers, "%7s %255s", method, path);
  char* q = strchr(path, '?');
  if (q) *q = 0;
  c->req_id = next_req++;
  if (record_dir && !strncmp(path, "/hooks", 6)) {
    char fn[512], ev[48] = "unknown";
    const char* e = memmem(c->buf + head_len, body_len, "\"hook_event_name\":\"", 19);
    if (e) sscanf(e + 19, "%47[^\"]", ev);
    snprintf(fn, sizeof(fn), "%s/%03u-%s%s.json", record_dir, ++record_n, ev, strcmp(path, "/hooks") ? "-decide" : "");
    FILE* f = fopen(fn, "wb");
    if (f) {
      fwrite(c->buf + head_len, 1, body_len, f);
      fclose(f);
      LOG_I(TAG, "recorded %s", fn);
    } else LOG_W(TAG, "cannot record to %s", fn);
  }
  http_req_t req = {
      .method = method,
      .path = path,
      .body = c->buf + head_len,
      .body_len = body_len,
      .token = header(headers, "X-Tidbyt-Token", token, sizeof(token)),
      .host = header(headers, "X-Tidbyt-Host", host, sizeof(host)),
      .req_id = c->req_id,
  };
  fx_list_t fx = {.n = 0};
  router_handle(&app, &req, now_ms(), &fx);
  bool replied = false;
  for (int i = 0; i < fx.n; i++) replied |= fx.v[i].kind == FX_REPLY && fx.v[i].req_id == c->req_id;
  if (!replied) {
    c->parked = true;
    LOG_I(TAG, "req %u parked (waiting for a button)", (unsigned)c->req_id);
  }
  run_effects(&fx);
  return true;
}

static void on_readable(conn_t* c) {
  if (c->len + 65536 > c->cap) {
    size_t cap = c->cap ? c->cap * 2 : 131072;
    if (cap > MAX_REQ + 65536) cap = MAX_REQ + 65536;
    char* nb = realloc(c->buf, cap);
    if (!nb) {
      conn_close(c);
      return;
    }
    c->buf = nb;
    c->cap = cap;
  }
  ssize_t n = read(c->fd, c->buf + c->len, c->cap - c->len);
  if (n <= 0) {
    if (c->parked) {
      fx_list_t fx = {.n = 0};
      app_on_request_closed(&app, c->req_id, now_ms(), &fx);
      run_effects(&fx);
    }
    conn_close(c);
    return;
  }
  c->len += (size_t)n;
  if (c->parked) return;  // ignore pipelined bytes while parked
  if (c->len > MAX_REQ) {
    LOG_W(TAG, "request too large; dropping");
    conn_close(c);
    return;
  }
  try_dispatch(c);
}

// ---------------------------------------------------------------- terminal screen + keyboard

static void draw_term(uint32_t t) {
  static fb_t fb;
  app_render(&app, &fb, t);
  char out[64 * 16 * 48 + 64];
  size_t o = 0;
  o += (size_t)snprintf(out + o, sizeof(out) - o, "\x1b[H");
  for (int y = 0; y < FB_H; y += 2) {
    for (int x = 0; x < FB_W; x++) {
      rgb_t a = fb_get(&fb, x, y), b = fb_get(&fb, x, y + 1);
      o += (size_t)snprintf(out + o, sizeof(out) - o, "\x1b[38;2;%d;%d;%dm\x1b[48;2;%d;%d;%dm\xe2\x96\x80", a.r, a.g,
                            a.b, b.r, b.g, b.b);
    }
    o += (size_t)snprintf(out + o, sizeof(out) - o, "\x1b[0m\r\n");
  }
  o += (size_t)snprintf(out + o, sizeof(out) - o,
                        "\x1b[0m\x1b[2m arrows  x=✕ o=○ t=△ s=□  q/e=L1/R1  a=R2+✕  p=PS  ^C quit  "
                        "| %d sessions %d waiting \x1b[0m\x1b[K",
                        app_session_count(&app), app_pending_count(&app));
  write_all(STDOUT_FILENO, out, o);
}

static void on_key(void) {
  unsigned char k[8];
  ssize_t n = read(STDIN_FILENO, k, sizeof(k));
  if (n <= 0) return;
  button_t b = 0;
  uint32_t held = 0;
  if (n >= 3 && k[0] == 27 && k[1] == '[') {
    b = k[2] == 'A' ? BTN_UP : k[2] == 'B' ? BTN_DOWN : k[2] == 'C' ? BTN_RIGHT : k[2] == 'D' ? BTN_LEFT : 0;
  } else
    switch (k[0]) {
      case 'x': case ' ': case '\r': case '\n': b = BTN_CROSS; break;
      case 'o': b = BTN_CIRCLE; break;
      case 't': b = BTN_TRIANGLE; break;
      case 's': b = BTN_SQUARE; break;
      case 'q': b = BTN_L1; break;
      case 'e': b = BTN_R1; break;
      case 'a': b = BTN_CROSS; held = BTN_R2; break;
      case 'p': b = BTN_PS; break;
      default: break;
    }
  if (!b) return;
  fx_list_t fx = {.n = 0};
  app_on_press(&app, b, held | b, now_ms(), &fx);
  app.held = 0;
  run_effects(&fx);
}

// ---------------------------------------------------------------- main

int main(int argc, char** argv) {
  int port = 8064;
  const char* listen_addr = "127.0.0.1";
  const char* token = getenv("TIDBYT_TOKEN");
  long timeout_ms = 0;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--port") && i + 1 < argc) port = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--listen") && i + 1 < argc) listen_addr = argv[++i];
    else if (!strcmp(argv[i], "--token") && i + 1 < argc) token = argv[++i];
    else if (!strcmp(argv[i], "--timeout-ms") && i + 1 < argc) timeout_ms = atol(argv[++i]);
    else if (!strcmp(argv[i], "--term")) term_mode = true;
    else if (!strcmp(argv[i], "--record") && i + 1 < argc) record_dir = argv[++i];
    else {
      fprintf(stderr, "usage: %s [--port N] [--listen ADDR] [--token T] [--timeout-ms N] [--term] [--record DIR]\n", argv[0]);
      return 2;
    }
  }
  signal(SIGPIPE, SIG_IGN);
  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);
  for (int i = 0; i < MAX_CONNS; i++) conns[i].fd = -1;

  if (term_mode) {
    if (!isatty(STDIN_FILENO)) {
      fprintf(stderr, "--term needs an interactive terminal\n");
      return 2;
    }
    if (!freopen("logs/sim.log", "a", stderr)) fprintf(stdout, "(could not open logs/sim.log; logs suppressed)\n");
    tcgetattr(STDIN_FILENO, &saved_tio);
    tio_saved = true;
    struct termios raw = saved_tio;
    raw.c_lflag &= (tcflag_t) ~(ICANON | ECHO);
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);
    printf("\x1b[2J\x1b[?25l");
  }
  atexit(restore_term);

  app_init(&app, now_ms());
  snprintf(app.transport, sizeof(app.transport), "sim");
  if (token && *token) snprintf(app.token, sizeof(app.token), "%s", token);
  if (timeout_ms > 0) app.decide_timeout_ms = (uint32_t)timeout_ms;

  int lfd = socket(AF_INET, SOCK_STREAM, 0);
  int one = 1;
  setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  struct sockaddr_in sa = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
  if (inet_pton(AF_INET, listen_addr, &sa.sin_addr) != 1 || bind(lfd, (struct sockaddr*)&sa, sizeof(sa)) ||
      listen(lfd, 32)) {
    LOG_E(TAG, "cannot listen on %s:%d: %s", listen_addr, port, strerror(errno));
    return 1;
  }
  LOG_I(TAG, "sim ready http://%s:%d (auth=%s, decide timeout=%us)", listen_addr, port, app.token[0] ? "token" : "none",
        (unsigned)(app.decide_timeout_ms / 1000));
  if (!term_mode) {
    printf("sim ready http://%s:%d\n", listen_addr, port);
    fflush(stdout);
  }

  uint32_t last_draw = 0;
  while (!quit) {
    struct pollfd pfd[MAX_CONNS + 2];
    int idx[MAX_CONNS + 2], n = 0;
    pfd[n] = (struct pollfd){.fd = lfd, .events = POLLIN};
    idx[n++] = -1;
    if (term_mode) {
      pfd[n] = (struct pollfd){.fd = STDIN_FILENO, .events = POLLIN};
      idx[n++] = -2;
    }
    for (int i = 0; i < MAX_CONNS; i++)
      if (conns[i].fd >= 0) {
        pfd[n] = (struct pollfd){.fd = conns[i].fd, .events = POLLIN};
        idx[n++] = i;
      }
    int r = poll(pfd, (nfds_t)n, 33);
    if (r < 0 && errno != EINTR) {
      LOG_E(TAG, "poll: %s", strerror(errno));
      break;
    }
    for (int k = 0; r > 0 && k < n; k++) {
      if (!(pfd[k].revents & (POLLIN | POLLHUP | POLLERR))) continue;
      if (idx[k] == -1) {
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) continue;
        int slot = -1;
        for (int i = 0; i < MAX_CONNS && slot < 0; i++)
          if (conns[i].fd < 0) slot = i;
        if (slot < 0) {
          LOG_W(TAG, "too many connections; rejecting");
          close(cfd);
          continue;
        }
        conns[slot].fd = cfd;
      } else if (idx[k] == -2) {
        on_key();
      } else {
        on_readable(&conns[idx[k]]);
      }
    }
    uint32_t t = now_ms();
    fx_list_t fx = {.n = 0};
    app_on_tick(&app, t, &fx);
    run_effects(&fx);
    if (term_mode && t - last_draw >= 50) {
      draw_term(t);
      last_draw = t;
    }
  }
  LOG_I(TAG, "sim shutting down");
  for (int i = 0; i < MAX_CONNS; i++)
    if (conns[i].fd >= 0) conn_close(&conns[i]);
  close(lfd);
  return 0;
}
