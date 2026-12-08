// Claude Tidbyt simulator: the real core (router + reducer + views) behind a POSIX HTTP server.
//
//   python3 tools/tb.py sim [--port 8064] [--listen 127.0.0.1] [--token T] [--timeout-ms N] [--term] [--record DIR]
//                           [--tether [--tether-noise]] [--wifi] [--pad KIND] [--pair-finds KIND] [--unit ID] [--clients FILE]
//
// Auth mirrors the device: HTTP is an untrusted network link (with --token, everything but a minimal health needs
// X-Tidbyt-Token); the tether pty is trusted like the USB cable. --wifi also pretends WiFi is up (NETWORK row,
// IP on the idle screen) so the sim behaves like the device on WiFi.
//
// --tether also serves the API over the USB tether protocol (core/tether.h) on a pseudo-terminal, exactly
// like the device does over its UART; prints "tether pty /dev/ttysN" so tools/bridge.py can attach to it.
// --tether-noise interleaves fake ESP-IDF log lines, to prove the framing survives the device's logs.
//
// --term draws the 64x32 screen in this terminal (half-block truecolor) and reads the keyboard as the
// controller: arrows=d-pad  x/space/enter=✕  o=○  t=△  s=□  q/e=L1/R1  a=R2+✕ (always)  p=PS  m=OPTIONS.
// Without --term it runs headless (logs to stderr) and is driven via HTTP (/api/v1/input).
//
// Like the device, the sim has a unit name (--unit, default SIM0 → TIDBYT SIM0, claude-tidbyt-sim0.local) and a
// connection mode: --wifi = WiFi up; --tether without --wifi = USB only (WiFi not set up), like a Tidbyt on the
// cable; neither = no WiFi in this build (plain HTTP). The NETWORK menu's WIFI ON/OFF and FORGET WIFI act on the
// fake network (the sim keeps serving HTTP either way). --clients FILE keeps approved computers across restarts
// (the device keeps them in NVS).
//
// --pad KIND pretends a controller of that kind is connected (dualsense, dualshock4, switch_pro, joycon, other):
// screen labels follow it (A/B/X/Y on Switch pads) and the keyboard acts as that controller BY POSITION
// (x = bottom face button, o = right...), mapped through its face layout like a real pad. In --term, k cycles it.
// /api/v1/input presses stay roles ("cross" = confirm) whatever the controller.
//
// --core-stack BYTES (default SHELL_STACK_BYTES, the device's shell task stack) runs every core call on a thread with
// exactly that much stack and a guard page under it (host/core_stack.c): a path that would overflow the device
// crashes the sim. /api/v1/health "device" reports stack_free_shell / stack_used_shell_max like the device.
// --core-stack 0 = the old way (core on the main thread). --stack-selftest N burns N bytes of core stack and exits
// (tests prove the guard works). Headless or not, frames are rendered on the device's FRAME_MS grid.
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

#include "core/core.h"
#include "core/frame.h"
#include "core/jsontrim.h"
#include "core/log.h"
#include "core/padmap.h"
#include "core/router.h"
#include "core/tether.h"
#include "core/pairing.h"
#include <ctype.h>
#include "host/core_stack.h"

static const char* TAG = "sim";

#define MAX_CONNS 64
#define MAX_REQ (4 * 1024 * 1024)  // Write/Edit tool_input can be large

typedef struct {
  int fd;
  char* buf;
  size_t len, cap;
  bool parked;
  uint32_t req_id;
  bool setup_link;  // accepted on --setup-port: behaves like the Tidbyt's own WiFi setup network
  bool secure;      // accepted on --secure-port: came through the TLS front (tools/tls_front.py), like device HTTPS
} conn_t;

static conn_t conns[MAX_CONNS];
static app_t app;
static uint32_t next_req = 1;
static bool term_mode;
// The Tidbyt's back button in the sim: 'r' on the keyboard toggles it down / up (so you can hold it), fed to the
// core every tick like the device feeds its GPIO. RESET EVERYTHING here wipes what the sim keeps, then says done.
static bool sim_back_down, sim_wipe_pending;
static struct termios saved_tio;
static bool tio_saved;
static volatile sig_atomic_t quit;
static const char* record_dir;  // --record DIR: save every hook body (fixture capture)
static unsigned record_n;

// ---- USB tether over a pty (same protocol as the device UART)
static int tether_fd = -1, tether_slave = -1;
static bool tether_noise;
// --pair-finds KIND: plays a controller turning up while PAIR CONTROLLER searches (integration tests of the
// page's pairing): seen 1 s after the search starts, connected at 2.5 s. -1 = off.
static int pair_finds = -1;
static uint32_t pair_search_at;  // when the current search started (0 = not searching)
static tether_rx_t tether_rx;
static char tether_line[TETHER_LINE_MAX * 2];
static size_t tether_line_len;
typedef struct {
  bool used;
  uint32_t req_id, tag;
} tether_req_t;
static tether_req_t tether_reqs[32];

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
    case 413: return "Payload Too Large";
    case 503: return "Service Unavailable";
    default: return "Error";
  }
}

static void write_all(int fd, const char* p, size_t n) {
  while (n) {
    ssize_t w = write(fd, p, n);
    if (w < 0 && errno == EINTR) continue;
    if (w < 0 && errno == EAGAIN) {  // pty buffer full: wait for the bridge to drain it
      struct pollfd pw = {.fd = fd, .events = POLLOUT};
      if (poll(&pw, 1, 2000) > 0) continue;
    }
    if (w <= 0) {
      LOG_W(TAG, "write failed: %s", strerror(errno));
      return;
    }
    p += w;
    n -= (size_t)w;
  }
}

static bool tether_reply(fx_t* f);

// ---------------------------------------------------------------- core calls (all on the device-sized core stack)
// Every entry into the core goes through core(): one job at a time, the main thread waits. The job then refreshes
// the "device" health object (stack high-water, frames) on the core stack, as the device's shell task does.
typedef enum { JOB_REQUEST, JOB_CLOSED, JOB_TICK, JOB_PRESS, JOB_SET_PAD, JOB_RENDER, JOB_SIMNET, JOB_BURN } job_kind_t;
typedef struct {
  job_kind_t kind;
  const http_req_t* req;
  uint32_t req_id, now, held;
  button_t b;
  pad_kind_t pad;
  size_t burn;
  fx_list_t* fx;
  bool changed;  // JOB_RENDER: frame differs from the last one shown
} job_t;

static fb_t sim_fb;
static frame_dedupe_t sim_shown;
static uint32_t sim_frames;
static void simnet_publish_core(void);
static void sim_set_pad_core(pad_kind_t k);

static void sim_health(void) {
  core_stack_stats_t st;
  core_stack_stats(&st);
  if (st.enabled)
    snprintf(app.health_extra, sizeof(app.health_extra),
             "{\"sim\":true,\"frames\":%u,\"frames_pushed\":%u,\"stack_free_shell\":%zu,\"stack_size_shell\":%zu,"
             "\"stack_avail_shell\":%zu,\"stack_used_shell_max\":%zu,\"core_jobs\":%u}",
             (unsigned)sim_frames, (unsigned)sim_shown.pushed, st.free_min, st.size, st.avail, st.used_max,
             (unsigned)st.jobs);
  else
    snprintf(app.health_extra, sizeof(app.health_extra), "{\"sim\":true,\"frames\":%u,\"frames_pushed\":%u}",
             (unsigned)sim_frames, (unsigned)sim_shown.pushed);
}

static void core_job(void* arg) {
  job_t* j = arg;
  switch (j->kind) {
    case JOB_REQUEST: router_handle(&app, j->req, j->now, j->fx); break;
    case JOB_CLOSED: app_on_request_closed(&app, j->req_id, j->now, j->fx); break;
    case JOB_TICK:
      if (pair_finds >= 0 && pair_search_at) {  // --pair-finds: a controller shows up during the search
        char nm[32];
        snprintf(nm, sizeof(nm), "SIM %s", padmap_kind_name((pad_kind_t)pair_finds));
        if (j->now - pair_search_at >= 2500) {
          pair_search_at = 0;
          sim_set_pad_core((pad_kind_t)pair_finds);
          LOG_I(TAG, "--pair-finds: %s connected", nm);
        } else if (j->now - pair_search_at >= 1000 && !app.pad_found[0]) {
          app_set_pad_link(&app, 0, nm);
          LOG_I(TAG, "--pair-finds: %s seen", nm);
        }
      }
      if (sim_wipe_pending) {  // the device restarts into this; the sim does it in place
        sim_wipe_pending = false;
        for (int i = 0; i < APP_MAX_CLIENTS; i++) pair_forget(&app, i, j->fx);
        app_wifi_forget(&app, j->fx);
        for (int k = 0; k < PAD_KIND_COUNT; k++) app_set_face_layout(&app, (pad_kind_t)k, padmap_default_layout((pad_kind_t)k));
        app.view = VIEW_HOME;
        app_reset_done(&app, j->now);
        LOG_W(TAG, "reset: everything wiped (computers, WiFi, layouts; controllers 'forgotten'), colour order kept");
      }
      app_back_button_sample(&app, sim_back_down, j->now, j->fx);
      app_on_tick(&app, j->now, j->fx);
      break;
    case JOB_PRESS:
      app_on_pad_press(&app, app_pad_kind(&app), j->b, j->held, j->now, j->fx);  // keys = a controller, by position
      app.held = 0;
      break;
    case JOB_SET_PAD: sim_set_pad_core(j->pad); break;
    case JOB_RENDER:
      app_render(&app, &sim_fb, j->now);
      j->changed = frame_dedupe_changed(&sim_shown, &sim_fb);
      sim_frames++;
      break;
    case JOB_SIMNET: simnet_publish_core(); break;
    case JOB_BURN: core_stack_burn(j->burn); break;
  }
  sim_health();
}

static void core(job_t* j) { core_stack_run(core_job, j); }

// ---------------------------------------------------------------- fake WiFi (setup network, scan, join)
// Mirrors the device's network code so the setup flow is testable: password "wrongpassword" fails, anything
// else joins after ~0.8s; the setup network then stays up 2s (so the page sees "ok") and closes.
#define SIM_SETUP_SSID "CLAUDE-TIDBYT-SIM0"
#define SIM_SETUP_PASS "48271936"
static struct {
  bool active;  // the sim pretends to have WiFi hardware (--wifi / --setup / --tether)
  bool setup, off;  // off = WIFI OFF in the NETWORK menu
  bool scanning;    // CHOOSE WIFI open on the Tidbyt: the scan list is published
  char saved[33], join[12], join_ssid[33];
  uint32_t join_at, close_at;
  bool join_ok;
} simnet;
static char sim_host[48] = "claude-tidbyt-sim0.local";
static const char* clients_file;  // --clients FILE

static void simnet_publish_core(void) {
  app_set_setup(&app, simnet.setup ? SIM_SETUP_SSID : "", simnet.setup ? SIM_SETUP_PASS : "", simnet.setup ? "192.168.4.1" : "",
                simnet.saved, simnet.join, simnet.join_ssid);
  if (simnet.setup || simnet.scanning) {
    static const char* ssids[] = {"HomeNet", "HomeNet-5G", "Cafe Guest"};
    static const int8_t rssi[] = {-45, -52, -80};
    static const bool secure[] = {true, true, false};
    app_set_scan(&app, 3, ssids, rssi, secure);
  }
  bool up = !simnet.setup && simnet.saved[0] && !simnet.off;
  app_set_wifi_enabled(&app, !simnet.off);
  app_set_network(&app, simnet.setup ? "setup" : up ? "up" : "off", up ? "127.0.0.1" : "", up ? sim_host : "");
  app_set_net_alias(&app, up ? "claude-tidbyt.local" : "", false);
}

static void simnet_publish(void) { core(&(job_t){.kind = JOB_SIMNET}); }

static void simnet_effect(const fx_t* f) {
  if (f->wifi_op == WIFI_ON || f->wifi_op == WIFI_OFF) {
    simnet.off = f->wifi_op == WIFI_OFF;
    LOG_I(TAG, "simnet: WIFI %s (the sim keeps serving HTTP; the mode says %s)", simnet.off ? "OFF" : "ON",
          simnet.off ? "USB only" : simnet.saved[0] ? "WiFi" : "USB only: nothing saved");
  } else if (f->wifi_op == WIFI_FORGET) {
    LOG_I(TAG, "simnet: forgot '%s'", simnet.saved);
    simnet.saved[0] = 0;
  } else if (f->wifi_op == WIFI_SETUP_ON) {
    LOG_I(TAG, "simnet: setup network %s up (password shown on screen)", SIM_SETUP_SSID);
    simnet.setup = true;
    simnet.join[0] = 0;
  } else if (f->wifi_op == WIFI_SCAN || f->wifi_op == WIFI_SCAN_END) {
    simnet.scanning = f->wifi_op == WIFI_SCAN;
    LOG_I(TAG, "simnet: choose WiFi %s", simnet.scanning ? "open: scanning" : "closed");
  } else if (f->wifi_op == WIFI_SETUP_OFF) {
    LOG_I(TAG, "simnet: setup network off");
    simnet.setup = false;
  } else {
    LOG_I(TAG, "simnet: joining '%s' (password not logged)", f->ssid);
    snprintf(simnet.join_ssid, sizeof(simnet.join_ssid), "%s", f->ssid);
    snprintf(simnet.join, sizeof(simnet.join), "joining");
    simnet.join_ok = !(f->body && !strcmp(f->body, "wrongpassword"));
    simnet.join_at = now_ms() + 800;
  }
  simnet_publish();
}

static void simnet_tick(uint32_t t) {
  if (simnet.join_at && (int32_t)(t - simnet.join_at) >= 0) {
    simnet.join_at = 0;
    snprintf(simnet.join, sizeof(simnet.join), "%s", simnet.join_ok ? "ok" : "failed");
    LOG_I(TAG, "simnet: join '%s' %s", simnet.join_ssid, simnet.join_ok ? "OK, saved" : "FAILED (wrong password)");
    if (simnet.join_ok) {
      snprintf(simnet.saved, sizeof(simnet.saved), "%s", simnet.join_ssid);
      simnet.off = false;  // a network that works = WiFi on (like the device)
      simnet.close_at = t + 2000;
    }
    simnet_publish();
  }
  if (simnet.close_at && (int32_t)(t - simnet.close_at) >= 0) {
    simnet.close_at = 0;
    simnet.setup = false;
    LOG_I(TAG, "simnet: setup network closed; on '%s'", simnet.saved);
    simnet_publish();
  }
}

static void run_effects(fx_list_t* fx) {
  for (int i = 0; i < fx->n; i++) {
    fx_t* f = &fx->v[i];
    if (f->kind == FX_PAD) {
      pad_kind_t k = app_pad_kind(&app);
      if (padmap_has_lightbar(k)) LOG_I(TAG, "pad: lightbar #%02x%02x%02x rumble=%ums", f->r, f->g, f->b, app_rumble_ms(&app, f->rumble_ms));
      else LOG_I(TAG, "pad: %s has no lightbar: player LEDs 0x%x rumble=%ums", padmap_kind_id(k),
                 padmap_player_leds(((uint32_t)f->r << 16) | ((uint32_t)f->g << 8) | f->b), app_rumble_ms(&app, f->rumble_ms));
      continue;
    }
    if (f->kind == FX_PAD2) {
      LOG_I(TAG, "pad 2: lightbar #%02x%02x%02x rumble=%ums", f->r, f->g, f->b, app_rumble_ms(&app, f->rumble_ms));
      continue;
    }
    if (f->kind == FX_TIDBYT_NAME) {  // the device saves it to NVS; the sim keeps it for this run only
      LOG_I(TAG, "Tidbyt name: %s (not persisted in the sim)", f->tidbyt_name[0] ? f->tidbyt_name : "(none)");
      continue;
    }
    if (f->kind == FX_SETTINGS) {  // the device sets the panel brightness + colour gains and saves them (NVS)
      char d[128];
      settings_describe(&f->settings, d, sizeof(d));
      LOG_I(TAG, "settings: %s (panel brightness %d/64)", d, settings_panel_brightness(f->settings.brightness));
      continue;
    }
    if (f->kind == FX_TLS) {  // the device saves HTTPS ONLY to NVS / makes a new key; the front keeps its key
      if (f->tls_op == TLS_SAVE_ONLY) {
        LOG_I(TAG, "tls: HTTPS ONLY %s (not persisted in the sim)", f->https_only ? "on" : "off");
      } else {
        LOG_W(TAG, "tls: key rotation asked: the sim's TLS front keeps its key (restart it to rotate); done");
        app.tls.rotating = false;
      }
      continue;
    }
    if (f->kind == FX_DISPLAY) {
      LOG_I(TAG, "display: colour order %s (the device saves it; the sim screen is unaffected)", DISPLAY_ORDERS[f->display_order % DISPLAY_ORDER_COUNT]);
      continue;
    }
    if (f->kind == FX_PAD_LAYOUT) {  // the device saves this to NVS; the sim keeps it for this run only
      LOG_I(TAG, "pad: face layout for %s = %s (not persisted in the sim)", padmap_kind_id((pad_kind_t)f->pad_kind),
            padmap_layout_name((pad_kind_t)f->pad_kind, (face_layout_t)f->face_layout));
      continue;
    }
    if (f->kind == FX_WIFI) {
      simnet_effect(f);
      continue;
    }
    if (f->kind == FX_CLIENTS_SAVE) {
      if (!clients_file) {
        LOG_I(TAG, "pairing: approved computers saved (in memory; --clients FILE keeps them like the device's NVS)");
        continue;
      }
      FILE* cf = fopen(clients_file, "wb");
      size_t w = cf ? fwrite(app.clients, sizeof(app.clients), 1, cf) : 0;
      if (cf) fclose(cf);
      if (w == 1) LOG_I(TAG, "pairing: approved computers saved to %s", clients_file);
      else LOG_E(TAG, "pairing: saving approved computers to %s FAILED: %s", clients_file, strerror(errno));
      continue;
    }
    if (f->kind == FX_BT_FORGET) {
      LOG_I(TAG, "bt: all controller pairings forgotten");
      continue;
    }
    if (f->kind == FX_RESET_ALL) {
      LOG_W(TAG, "reset: RESET EVERYTHING (the device restarts and wipes; the sim wipes on the next tick)");
      sim_back_down = false;
      sim_wipe_pending = true;
      continue;
    }
    if (f->kind == FX_BT_PAIR) {
      LOG_I(TAG, "bt: controller search %s", f->rumble_ms ? "ON" : "off");
      pair_search_at = f->rumble_ms ? (now_ms() ? now_ms() : 1) : 0;
      continue;
    }
    if (tether_reply(f)) continue;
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
  if (body_len > HTTP_MAX_BODY) {  // same limit and answer as the device
    LOG_W(TAG, "req %u %s %s: body %zu bytes > %u → 413", (unsigned)c->req_id, method, path, body_len, HTTP_MAX_BODY);
    fx_list_t fx = {.n = 0};
    static const char big[] = "{\"error\":\"payload too large\"}";
    fx_push_reply(&fx, c->req_id, 413, "application/json", strdup(big), sizeof(big) - 1);
    run_effects(&fx);
    return true;
  }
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
  if (!strncmp(path, "/hooks", 6)) body_len = hook_body_compact(c->buf + head_len, body_len, JSONTRIM_DEFAULT_MAX_FIELD, NULL);
  http_req_t req = {
      .method = method,
      .path = path,
      .body = c->buf + head_len,
      .body_len = body_len,
      .trusted = false,  // a network link, like device WiFi
      .setup_link = c->setup_link,
      .secure = c->secure,
      .token = header(headers, "X-Tidbyt-Token", token, sizeof(token)),
      .host = header(headers, "X-Tidbyt-Host", host, sizeof(host)),
      .req_id = c->req_id,
  };
  fx_list_t fx = {.n = 0};
  core(&(job_t){.kind = JOB_REQUEST, .req = &req, .now = now_ms(), .fx = &fx});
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
      core(&(job_t){.kind = JOB_CLOSED, .req_id = c->req_id, .now = now_ms(), .fx = &fx});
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


// ---------------------------------------------------------------- tether

static void tether_emit(void* ctx, const char* line, size_t len) {
  (void)ctx;
  if (tether_fd >= 0) write_all(tether_fd, line, len);
}

static void tether_send_line(const char* fmt, unsigned a, const char* b) {
  char l[96];
  int n = b ? snprintf(l, sizeof(l), fmt, a, b) : snprintf(l, sizeof(l), fmt, a);
  tether_emit(NULL, l, (size_t)n);
}

static bool tether_reply(fx_t* f) {
  for (int i = 0; i < 32; i++) {
    tether_req_t* t = &tether_reqs[i];
    if (!t->used || t->req_id != f->req_id) continue;
    char head[96];
    int h = snprintf(head, sizeof(head), "%d %s\n", f->status, f->content_type);
    size_t n = (size_t)h + f->body_len;
    char* msg = malloc(n);
    memcpy(msg, head, (size_t)h);
    memcpy(msg + h, f->body, f->body_len);
    int lines = tether_encode('A', t->tag, msg, n, tether_emit, NULL);
    LOG_I(TAG, "-> tether tag %u %d (%zu bytes, %d lines)", (unsigned)t->tag, f->status, f->body_len, lines);
    free(msg);
    t->used = false;
    return true;
  }
  return false;
}

static tether_req_t* tether_by_tag(uint32_t tag) {
  for (int i = 0; i < 32; i++)
    if (tether_reqs[i].used && tether_reqs[i].tag == tag) return &tether_reqs[i];
  return NULL;
}

static void tether_close(tether_req_t* t, const char* why) {
  LOG_I(TAG, "tether tag %u closed (%s)", (unsigned)t->tag, why);
  fx_list_t fx = {.n = 0};
  t->used = false;
  core(&(job_t){.kind = JOB_CLOSED, .req_id = t->req_id, .now = now_ms(), .fx = &fx});
  run_effects(&fx);
}

static void tether_on_line(const char* line, size_t len) {
  tether_ev_t ev = tether_rx_line(&tether_rx, line, len, now_ms());
  switch (ev.kind) {
    case TEV_RESET:
      LOG_I(TAG, "tether reset by bridge");
      for (int i = 0; i < 32; i++)
        if (tether_reqs[i].used) tether_close(&tether_reqs[i], "reset");
      tether_send_line("@TB1 HELLO 1 %x\n", app.boot_ms, NULL);
      break;
    case TEV_CLOSE: {
      tether_req_t* t = tether_by_tag(ev.tag);
      if (t) tether_close(t, "client gone");
      break;
    }
    case TEV_BAD:
      LOG_W(TAG, "tether bad line (tag %u): %s", (unsigned)ev.tag, ev.text);
      if (ev.tag) tether_send_line("@TB1 E %u %s\n", ev.tag, ev.text);
      break;
    case TEV_MSG: {
      if (ev.msg_kind != 'Q') {
        free(ev.data);
        break;
      }
      char *method, *path, *host, *token;
      int off = tether_req_split((char*)ev.data, ev.len, &method, &path, &host, &token);
      int slot = -1;
      for (int i = 0; i < 32 && slot < 0; i++)
        if (!tether_reqs[i].used) slot = i;
      if (off < 0 || slot < 0) {
        LOG_W(TAG, "tether tag %u: %s", (unsigned)ev.tag, off < 0 ? "bad request header" : "too many requests");
        tether_send_line("@TB1 E %u %s\n", ev.tag, off < 0 ? "bad request" : "busy");
        free(ev.data);
        break;
      }
      bool relayed = tether_req_relayed(&method);
      if (relayed) LOG_W(TAG, "tether tag %u: relayed by the bridge from another machine: untrusted", (unsigned)ev.tag);
      tether_reqs[slot] = (tether_req_t){.used = true, .req_id = next_req++, .tag = ev.tag};
      LOG_I(TAG, "<- tether tag %u %s %s (%zu bytes) req %u", (unsigned)ev.tag, method, path, ev.len - (size_t)off,
            (unsigned)tether_reqs[slot].req_id);
      http_req_t req = {.method = method, .path = path, .body = (char*)ev.data + off, .body_len = ev.len - (size_t)off,
                        .token = token, .host = host, .req_id = tether_reqs[slot].req_id,
                        .trusted = !relayed};  // the USB cable: physical access (relayed: a network request)
      fx_list_t fx = {.n = 0};
      core(&(job_t){.kind = JOB_REQUEST, .req = &req, .now = now_ms(), .fx = &fx});
      if (tether_reqs[slot].used) {
        bool replied = false;
        for (int i = 0; i < fx.n; i++) replied |= fx.v[i].kind == FX_REPLY && fx.v[i].req_id == req.req_id;
        if (!replied) LOG_I(TAG, "tether tag %u parked", (unsigned)ev.tag);
      }
      run_effects(&fx);
      free(ev.data);
      break;
    }
    default:
      break;
  }
}

static void tether_on_readable(void) {
  char buf[4096];
  ssize_t n = read(tether_fd, buf, sizeof(buf));
  if (n <= 0) return;  // EIO while no one has the other end open
  for (ssize_t i = 0; i < n; i++) {
    if (buf[i] == '\n') {
      tether_on_line(tether_line, tether_line_len);
      tether_line_len = 0;
    } else if (tether_line_len < sizeof(tether_line)) {
      tether_line[tether_line_len++] = buf[i];
    }
  }
}

static int tether_open(void) {
  tether_fd = posix_openpt(O_RDWR | O_NOCTTY);
  if (tether_fd < 0 || grantpt(tether_fd) || unlockpt(tether_fd)) {
    LOG_E(TAG, "pty: %s", strerror(errno));
    return -1;
  }
  const char* name = ptsname(tether_fd);
  // hold the slave open in raw mode: no echo of our own answers, no EIO before the bridge attaches
  tether_slave = open(name, O_RDWR | O_NOCTTY);
  struct termios t;
  tcgetattr(tether_slave, &t);
  cfmakeraw(&t);
  tcsetattr(tether_slave, TCSANOW, &t);
  fcntl(tether_fd, F_SETFL, O_NONBLOCK);
  tether_rx_init(&tether_rx, 256 * 1024);
  LOG_I(TAG, "tether on pty %s%s", name, tether_noise ? " (with log noise)" : "");
  printf("tether pty %s\n", name);
  fflush(stdout);
  tether_send_line("@TB1 HELLO 1 %x\n", app.boot_ms, NULL);
  return 0;
}

static void tether_noise_tick(uint32_t t) {
  static uint32_t last, n;
  if (!tether_noise || t - last < 15) return;
  last = t;
  char l[128];
  int k = snprintf(l, sizeof(l), "I (%u) pad: noise %u buttons=0x0000 @TB0 not-ours\n", (unsigned)t, (unsigned)n++);
  tether_emit(NULL, l, (size_t)k);
}

// ---------------------------------------------------------------- terminal screen + keyboard

// Same pacing as the device (core/frame.h): frames on the FRAME_MS grid, rendered at grid time, and the terminal
// is only rewritten when the frame changed.
static void sim_set_pad_core(pad_kind_t k) {
  pad_state_t st = {.connected = true, .battery = PAD_BATTERY_UNKNOWN, .kind = (uint8_t)k};
  char name[32];
  snprintf(name, sizeof(name), "SIM %s", padmap_kind_name(k));
  app_set_pad(&app, &st, name, 0);
  LOG_I(TAG, "pad: pretending a %s is connected (layout %s)", padmap_kind_id(k),
        padmap_layout_name(k, app_face_layout(&app, k)));
}

static void sim_set_pad(pad_kind_t k) { core(&(job_t){.kind = JOB_SET_PAD, .pad = k}); }

static void draw_term(bool changed) {
  const fb_t* fb = &sim_fb;
  static int shown_sessions = -1, shown_pending = -1;  // the footer line shows these
  bool footer = app_session_count(&app) != shown_sessions || app_pending_count(&app) != shown_pending;
  if (!changed && !footer) return;
  shown_sessions = app_session_count(&app);
  shown_pending = app_pending_count(&app);
  char out[64 * 16 * 48 + 64];
  size_t o = 0;
  o += (size_t)snprintf(out + o, sizeof(out) - o, "\x1b[H");
  for (int y = 0; y < FB_H; y += 2) {
    for (int x = 0; x < FB_W; x++) {
      rgb_t a = fb_get(fb, x, y), b = fb_get(fb, x, y + 1);
      o += (size_t)snprintf(out + o, sizeof(out) - o, "\x1b[38;2;%d;%d;%dm\x1b[48;2;%d;%d;%dm\xe2\x96\x80", a.r, a.g,
                            a.b, b.r, b.g, b.b);
    }
    o += (size_t)snprintf(out + o, sizeof(out) - o, "\x1b[0m\r\n");
  }
  o += (size_t)snprintf(out + o, sizeof(out) - o,
                        "\x1b[0m\x1b[2m arrows  x=✕ o=○ t=△ s=□  q/e=L1/R1  a=R2+✕  p=PS c=Create m=Options  k=pad  ^C quit  "
                        "| %d sessions %d waiting \x1b[0m\x1b[K",
                        app_session_count(&app), app_pending_count(&app));
  write_all(STDOUT_FILENO, out, o);
}

// One frame, rendered on the core stack like the device's shell task does (headless too: the stack report and the
// "frames" health counter cover rendering). --term then draws it here, on the main thread.
static void render_frame(uint32_t t) {
  job_t j = {.kind = JOB_RENDER, .now = t};
  core(&j);
  if (term_mode) draw_term(j.changed);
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
      case 'c': b = BTN_CREATE; break;
      case 'm': b = BTN_OPTIONS; break;  // OPTIONS / START: pauses the games
      case 'r':  // the Tidbyt's back button: down / up (hold it to see forget / reset)
        sim_back_down = !sim_back_down;
        LOG_I(TAG, "back button %s (key r)", sim_back_down ? "DOWN" : "up");
        return;
      case 'k':  // next controller kind (labels + mapping)
        sim_set_pad((pad_kind_t)((app.pad.kind + 1) % PAD_KIND_COUNT));
        return;
      default: break;
    }
  if (!b) return;
  fx_list_t fx = {.n = 0};
  core(&(job_t){.kind = JOB_PRESS, .b = b, .held = held | b, .now = now_ms(), .fx = &fx});
  run_effects(&fx);
}

// ---------------------------------------------------------------- main

static uint32_t sim_random(void) { return arc4random(); }  // pairing tokens

int main(int argc, char** argv) {
  int port = 8064;
  const char* listen_addr = "127.0.0.1";
  const char* token = getenv("TIDBYT_TOKEN");
  long timeout_ms = 0;
  bool wifi = false, setup = false;
  const char* unit = "SIM0";
  int pad_kind = -1;
  int setup_port = 0;
  int secure_port = 0, tls_port = 0;  // --secure-port: plain listener behind the TLS front; --tls-port: the front's
  const char* tls_pin = NULL;         // --tls-pin: the front's key pin (base64 SHA-256 of its public key)
  bool https_only = false;
  long core_stack = SHELL_STACK_BYTES, selftest = -1;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--port") && i + 1 < argc) port = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--listen") && i + 1 < argc) listen_addr = argv[++i];
    else if (!strcmp(argv[i], "--token") && i + 1 < argc) token = argv[++i];
    else if (!strcmp(argv[i], "--timeout-ms") && i + 1 < argc) timeout_ms = atol(argv[++i]);
    else if (!strcmp(argv[i], "--term")) term_mode = true;
    else if (!strcmp(argv[i], "--record") && i + 1 < argc) record_dir = argv[++i];
    else if (!strcmp(argv[i], "--tether")) tether_fd = 0;  // opened after app_init
    else if (!strcmp(argv[i], "--tether-noise")) tether_noise = true;
    else if (!strcmp(argv[i], "--wifi")) wifi = true;
    else if (!strcmp(argv[i], "--setup")) setup = true;            // boot with no WiFi saved: setup network on
    else if (!strcmp(argv[i], "--setup-port") && i + 1 < argc) setup_port = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--secure-port") && i + 1 < argc) secure_port = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--tls-port") && i + 1 < argc) tls_port = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--tls-pin") && i + 1 < argc) tls_pin = argv[++i];
    else if (!strcmp(argv[i], "--https-only")) https_only = true;
    else if (!strcmp(argv[i], "--unit") && i + 1 < argc) unit = argv[++i];
    else if (!strcmp(argv[i], "--clients") && i + 1 < argc) clients_file = argv[++i];
    else if (!strcmp(argv[i], "--core-stack") && i + 1 < argc) core_stack = atol(argv[++i]);
    else if (!strcmp(argv[i], "--stack-selftest") && i + 1 < argc) selftest = atol(argv[++i]);
    else if (!strcmp(argv[i], "--pair-finds") && i + 1 < argc) {
      pair_finds = padmap_kind_from_id(argv[++i]);
      if (pair_finds < 0) {
        fprintf(stderr, "--pair-finds: unknown kind '%s'\n", argv[i]);
        return 2;
      }
    } else if (!strcmp(argv[i], "--pad") && i + 1 < argc) {
      pad_kind = padmap_kind_from_id(argv[++i]);
      if (pad_kind < 0) {
        fprintf(stderr, "--pad: unknown kind '%s' (dualsense dualshock4 switch_pro joycon other)\n", argv[i]);
        return 2;
      }
    } else {
      fprintf(stderr, "usage: %s [--port N] [--listen ADDR] [--token T] [--timeout-ms N] [--term] [--record DIR] [--tether [--tether-noise]] [--wifi] [--setup] [--setup-port N] [--secure-port N --tls-port N --tls-pin PIN [--https-only]] [--pad KIND] [--pair-finds KIND] [--unit ID] [--clients FILE] [--core-stack BYTES] [--stack-selftest BYTES]\n", argv[0]);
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

  if (core_stack < 0 || core_stack_start((size_t)core_stack)) LOG_W(TAG, "core stack: not constrained");
  if (selftest >= 0) {  // prove the guard: N bytes deep on the core stack, then report and exit
    core(&(job_t){.kind = JOB_BURN, .burn = (size_t)selftest});
    core_stack_stats_t st;
    core_stack_stats(&st);
    printf("selftest ok: size %zu avail %zu used_max %zu free_min %zu\n", st.size, st.avail, st.used_max, st.free_min);
    return 0;
  }
  app_init(&app, now_ms());
  app.rng = sim_random;
  snprintf(app.transport, sizeof(app.transport), "sim");
  if (token && *token) snprintf(app.token, sizeof(app.token), "%s", token);
  if (timeout_ms > 0) app.decide_timeout_ms = (uint32_t)timeout_ms;
  if (pad_kind >= 0) sim_set_pad((pad_kind_t)pad_kind);
  app_set_unit(&app, unit);
  snprintf(sim_host, sizeof(sim_host), "claude-tidbyt-%s.local", unit);
  for (char* c = sim_host; *c; c++) *c = (char)tolower((unsigned char)*c);
  if (clients_file) {
    static client_t buf[APP_MAX_CLIENTS];
    FILE* cf = fopen(clients_file, "rb");
    if (cf && fread(buf, sizeof(buf), 1, cf) == 1) pair_load(&app, buf, APP_MAX_CLIENTS);
    else LOG_I(TAG, "pairing: no saved computers in %s yet", clients_file);
    if (cf) fclose(cf);
  }
  if (wifi) snprintf(app.transport, sizeof(app.transport), "wifi");
  if (wifi || setup || tether_fd == 0) {  // --tether alone = a Tidbyt on the cable with no WiFi set up: USB only
    simnet.active = true;
    if (wifi && !setup) snprintf(simnet.saved, sizeof(simnet.saved), "HomeNet");
    simnet.setup = setup;
    simnet_publish();
  }
  LOG_I(TAG, "unit %s, mode %s", app.unit_name, app_net_mode_id(app_net_mode(&app)));
  if (tls_pin && secure_port) {  // HTTPS like the device: tools/tls_front.py holds the key, we see its pin
    app.tls.on = true;
    app.tls.port = (uint16_t)(tls_port ? tls_port : 443);
    snprintf(app.tls.pin, sizeof(app.tls.pin), "%s", tls_pin);
    app.tls.key_serial = 1;
    app.tls.https_only = https_only;
    LOG_I(TAG, "HTTPS through the TLS front on :%u (pin %.12s…, HTTPS ONLY %s)", (unsigned)app.tls.port, app.tls.pin,
          https_only ? "on" : "off");
  } else if (tls_pin || secure_port) {
    LOG_E(TAG, "--tls-pin and --secure-port go together");
    return 1;
  }

  int lfd = socket(AF_INET, SOCK_STREAM, 0);
  int one = 1;
  setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  struct sockaddr_in sa = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
  if (inet_pton(AF_INET, listen_addr, &sa.sin_addr) != 1 || bind(lfd, (struct sockaddr*)&sa, sizeof(sa)) ||
      listen(lfd, 32)) {
    LOG_E(TAG, "cannot listen on %s:%d: %s", listen_addr, port, strerror(errno));
    return 1;
  }
  int sfd = -1;  // --setup-port: the "setup network" listener (requests get setup_link)
  if (setup_port) {
    sfd = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in ss = {.sin_family = AF_INET, .sin_port = htons((uint16_t)setup_port)};
    inet_pton(AF_INET, listen_addr, &ss.sin_addr);
    if (bind(sfd, (struct sockaddr*)&ss, sizeof(ss)) || listen(sfd, 8)) {
      LOG_E(TAG, "cannot listen on setup port %d: %s", setup_port, strerror(errno));
      return 1;
    }
    LOG_I(TAG, "setup network listener http://%s:%d (requests count as the Tidbyt's own setup network)", listen_addr, setup_port);
  }
  int tfd = -1;  // --secure-port: requests the TLS front forwards (they get secure, like device HTTPS)
  if (secure_port) {
    tfd = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(tfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in ts = {.sin_family = AF_INET, .sin_port = htons((uint16_t)secure_port)};
    inet_pton(AF_INET, "127.0.0.1", &ts.sin_addr);  // only the front (same machine) may claim "came over TLS"
    if (bind(tfd, (struct sockaddr*)&ts, sizeof(ts)) || listen(tfd, 32)) {
      LOG_E(TAG, "cannot listen on secure port %d: %s", secure_port, strerror(errno));
      return 1;
    }
    LOG_I(TAG, "secure listener http://127.0.0.1:%d (behind the TLS front: requests count as HTTPS)", secure_port);
  }
  LOG_I(TAG, "sim ready http://%s:%d (auth=%s, decide timeout=%us)", listen_addr, port, app.token[0] ? "token" : "none",
        (unsigned)(app.decide_timeout_ms / 1000));
  if (tether_fd == 0 && tether_open()) return 1;
  if (!term_mode) {
    printf("sim ready http://%s:%d\n", listen_addr, port);
    fflush(stdout);
  }

  frame_pacer_t pacer;
  frame_pacer_init(&pacer, now_ms());
  while (!quit) {
    struct pollfd pfd[MAX_CONNS + 5];
    int idx[MAX_CONNS + 5], n = 0;
    pfd[n] = (struct pollfd){.fd = lfd, .events = POLLIN};
    idx[n++] = -1;
    if (sfd >= 0) {
      pfd[n] = (struct pollfd){.fd = sfd, .events = POLLIN};
      idx[n++] = -4;
    }
    if (tfd >= 0) {
      pfd[n] = (struct pollfd){.fd = tfd, .events = POLLIN};
      idx[n++] = -5;
    }
    if (term_mode) {
      pfd[n] = (struct pollfd){.fd = STDIN_FILENO, .events = POLLIN};
      idx[n++] = -2;
    }
    if (tether_fd > 0) {
      pfd[n] = (struct pollfd){.fd = tether_fd, .events = POLLIN};
      idx[n++] = -3;
    }
    for (int i = 0; i < MAX_CONNS; i++)
      if (conns[i].fd >= 0) {
        pfd[n] = (struct pollfd){.fd = conns[i].fd, .events = POLLIN};
        idx[n++] = i;
      }
    int r = poll(pfd, (nfds_t)n, (int)frame_pacer_wait_ms(&pacer, now_ms()));
    if (r < 0 && errno != EINTR) {
      LOG_E(TAG, "poll: %s", strerror(errno));
      break;
    }
    for (int k = 0; r > 0 && k < n; k++) {
      if (!(pfd[k].revents & (POLLIN | POLLHUP | POLLERR))) continue;
      if (idx[k] == -1 || idx[k] == -4 || idx[k] == -5) {
        int cfd = accept(idx[k] == -4 ? sfd : idx[k] == -5 ? tfd : lfd, NULL, NULL);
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
        conns[slot].setup_link = idx[k] == -4;
        conns[slot].secure = idx[k] == -5;
      } else if (idx[k] == -2) {
        on_key();
      } else if (idx[k] == -3) {
        tether_on_readable();
      } else {
        on_readable(&conns[idx[k]]);
      }
    }
    uint32_t t = now_ms();
    fx_list_t fx = {.n = 0};
    core(&(job_t){.kind = JOB_TICK, .now = t, .fx = &fx});
    run_effects(&fx);
    simnet_tick(t);
    tether_noise_tick(t);
    uint32_t frame_t;
    if (frame_pacer_due(&pacer, t, &frame_t)) render_frame(frame_t);
  }
  LOG_I(TAG, "sim shutting down");
  for (int i = 0; i < MAX_CONNS; i++)
    if (conns[i].fd >= 0) conn_close(&conns[i]);
  close(lfd);
  return 0;
}
