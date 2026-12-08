// The app task: the ONLY owner of app_t. Transports and the gamepad post events here; it runs the core
// reducer/router, executes effects (replies → transports, lightbar/rumble → pad) and renders ~30fps.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { TRANSPORT_USB = 0, TRANSPORT_WIFI = 1, TRANSPORT_COUNT } transport_id_t;

// A transport sends a finished answer for its request `tag`. Takes ownership of `body` (malloc'd).
typedef void (*transport_reply_fn)(uint32_t tag, int status, const char* content_type, char* body, size_t len);
void shell_register_transport(transport_id_t t, transport_reply_fn fn);

// Request strings live in one malloc'd block owned by the shell after a successful post.
typedef struct {
  const char *method, *path, *host, *token;  // host/token may be NULL
  const char* body;
  size_t body_len;
  bool setup_link;  // arrived over the Tidbyt's own setup network (§4c)
  bool secure;      // arrived over HTTPS (:443, the Tidbyt's own key)
  bool relayed;     // USB, but the bridge relayed it from another machine: untrusted like WiFi
  void* block;  // freed by the shell
} shell_req_t;

// display + task; 0 on success. token = required X-Tidbyt-Token for untrusted (WiFi) requests; never logged.
int shell_start(const char* token, const char* transport_label);
// All posts are non-blocking and safe from any task; they return false (and log) if the queue is full.
bool shell_post_request(transport_id_t t, uint32_t tag, const shell_req_t* req);
bool shell_post_closed(transport_id_t t, uint32_t tag);
bool shell_post_reset(transport_id_t t);
// A physical press (by position) from a controller of `kind` (pad_kind_t); the core maps it to a role.
bool shell_post_press(uint32_t button, uint32_t held, uint8_t kind);
bool shell_post_press2(uint32_t button, uint32_t held, uint8_t kind);  // a press on player 2's controller
