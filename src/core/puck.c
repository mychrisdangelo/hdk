#include "core/puck.h"

#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "core/ui/btn.h"
#include "core/ui/text.h"

static const char* TAG = "hockey";
#define Q PUCK_Q

static uint32_t rnd(puck_t* g) {  // xorshift32
  uint32_t x = g->rng ? g->rng : 0x9e3779b9u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  return g->rng = x;
}

static int32_t clamp32(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }
static int32_t iabs(int32_t v) { return v < 0 ? -v : v; }

static uint32_t isqrt(uint64_t n) {
  uint64_t r = 0, bit = (uint64_t)1 << 62;
  while (bit > n) bit >>= 2;
  while (bit) {
    if (n >= r + bit) {
      n -= r + bit;
      r = (r >> 1) + bit;
    } else {
      r >>= 1;
    }
    bit >>= 2;
  }
  return (uint32_t)r;
}

// Each player's half (paddle centre limits, px): the boards are rows 0 / 31, the centre line is x 31|32.
static void limits(int player, int* x0, int* x1) {
  *x0 = player == 0 ? 1 + PUCK_PADDLE_R : 32 + PUCK_PADDLE_R;
  *x1 = player == 0 ? 31 - PUCK_PADDLE_R : 62 - PUCK_PADDLE_R;
}

static void home(puck_t* g) {
  g->pad[0] = (puck_body_t){.x = 8 * Q, .y = 16 * Q};
  g->pad[1] = (puck_body_t){.x = 55 * Q, .y = 16 * Q};
}

static void serve(puck_t* g, int side, uint32_t t) {  // side: whose half the puck waits in (the one who conceded)
  g->puck = (puck_body_t){.x = (side == 0 ? 20 : 43) * Q, .y = 16 * Q};
  g->serve_until = t + PUCK_SERVE_MS;
  g->rally = 0;
}

void puck_reset(puck_t* g, uint32_t seed) {
  bool cpu = g->cpu;
  memset(g, 0, sizeof(*g));
  g->rng = seed ? seed : 1;
  g->cpu = cpu;
  g->state = PUCK_TITLE;
  home(g);
  g->puck = (puck_body_t){.x = 32 * Q, .y = 16 * Q};
  g->trail_x = g->trail_y = -1;
  LOG_I(TAG, "reset (seed %u, player 2 = %s)", (unsigned)seed, cpu ? "computer" : "controller");
}

static void start(puck_t* g, uint32_t now) {
  bool cpu = g->cpu;
  uint32_t seed = g->rng;
  memset(g->score, 0, sizeof(g->score));
  g->state = PUCK_PLAYING;
  g->sim_t = now;
  g->winner = -1;
  g->hits = g->rally = g->best_rally = 0;
  g->cpu = cpu;
  g->rng = seed;
  home(g);
  // the first serve drifts slowly towards a random side, so nobody has the first touch for free
  g->puck = (puck_body_t){.x = 32 * Q, .y = 16 * Q, .vx = (rnd(g) & 1) ? 120 : -120, .vy = (int32_t)(rnd(g) % 121) - 60};
  g->serve_until = now + PUCK_SERVE_MS;
  LOG_I(TAG, "face-off: first to %d (player 2 = %s)", PUCK_WIN, g->cpu ? "computer" : "controller");
}

bool puck_press(puck_t* g, int player, button_t b, uint32_t now) {
  switch (g->state) {
    case PUCK_TITLE:
      if (b == BTN_CROSS) {
        LOG_I(TAG, "player %d starts", player + 1);
        start(g, now);
        return true;
      }
      return false;
    case PUCK_PAUSED:
      if (b == BTN_OPTIONS || b == BTN_CROSS) {
        g->state = PUCK_PLAYING;
        g->sim_t = now;
        LOG_I(TAG, "resumed by player %d", player + 1);
        return true;
      }
      return false;
    case PUCK_OVER:
      if (b == BTN_CROSS && (int32_t)(now - g->ended_at) >= PUCK_GUARD_MS) {
        LOG_I(TAG, "rematch (player %d)", player + 1);
        start(g, now);
        return true;
      }
      return false;
    case PUCK_PLAYING:
      if (b == BTN_OPTIONS) {
        LOG_I(TAG, "paused by player %d", player + 1);
        puck_pause(g);
        return true;
      }
      return false;
  }
  return false;
}

void puck_set_input(puck_t* g, int player, uint32_t held_roles, int lx, int ly) {
  if (player < 0 || player > 1) return;
  g->held[player] = held_roles;
  g->lx[player] = (int16_t)lx;
  g->ly[player] = (int16_t)ly;
}

void puck_set_cpu(puck_t* g, bool cpu) {
  if (cpu != g->cpu) LOG_I(TAG, "player 2 is now %s", cpu ? "the computer" : "a controller");
  g->cpu = cpu;
}

void puck_pause(puck_t* g) {
  if (g->state == PUCK_PLAYING) g->state = PUCK_PAUSED;
}

bool puck_running(const puck_t* g) { return g->state == PUCK_PLAYING; }

// Wanted velocity (Q8/step) from the stick, or the d-pad at full speed.
static void wanted(const puck_t* g, int p, int32_t* vx, int32_t* vy) {
  int32_t x = g->lx[p] * PUCK_PADDLE_V / PAD_AXIS_MAX, y = g->ly[p] * PUCK_PADDLE_V / PAD_AXIS_MAX;
  if (iabs(g->lx[p]) < PAD_AXIS_MAX / 8) x = 0;  // dead zone
  if (iabs(g->ly[p]) < PAD_AXIS_MAX / 8) y = 0;
  if (g->held[p] & BTN_LEFT) x = -PUCK_PADDLE_V;
  if (g->held[p] & BTN_RIGHT) x = PUCK_PADDLE_V;
  if (g->held[p] & BTN_UP) y = -PUCK_PADDLE_V;
  if (g->held[p] & BTN_DOWN) y = PUCK_PADDLE_V;
  *vx = x;
  *vy = y;
}

// The computer: guards its goal, and goes for the puck when it's in its half (aiming to hit it from behind, so it
// flies towards the left goal); slower than a person at full stick.
static void cpu_wanted(const puck_t* g, int32_t* vx, int32_t* vy) {
  const puck_body_t* m = &g->pad[1];
  int32_t tx = 55 * Q, ty = clamp32(g->puck.y, (PUCK_GOAL_Y0 + 1) * Q, (PUCK_GOAL_Y1 - 1) * Q);
  bool mine = g->puck.x > 33 * Q || (g->puck.vx > 0 && g->puck.x > 24 * Q);
  if (mine) {
    tx = g->puck.x + (PUCK_PADDLE_R + 2) * Q;  // behind the puck (to its right)
    ty = g->puck.y;
    if (m->x < g->puck.x) ty += (g->puck.y < 16 * Q ? 4 : -4) * Q;  // got behind it: go round, don't push it home
  }
  int32_t dx = tx - m->x, dy = ty - m->y;
  *vx = clamp32(dx / 2, -PUCK_CPU_V, PUCK_CPU_V);
  *vy = clamp32(dy / 2, -PUCK_CPU_V, PUCK_CPU_V);
}

static void move_paddles(puck_t* g) {
  for (int p = 0; p < 2; p++) {
    int32_t vx, vy;
    if (p == 1 && g->cpu) cpu_wanted(g, &vx, &vy);
    else wanted(g, p, &vx, &vy);
    int x0, x1;
    limits(p, &x0, &x1);
    puck_body_t* b = &g->pad[p];
    int32_t nx = clamp32(b->x + vx, x0 * Q, x1 * Q), ny = clamp32(b->y + vy, (1 + PUCK_PADDLE_R) * Q, (30 - PUCK_PADDLE_R) * Q);
    b->vx = nx - b->x;
    b->vy = ny - b->y;
    b->x = nx;
    b->y = ny;
  }
}

static void cap_speed(puck_body_t* p) {
  uint32_t s = isqrt((uint64_t)((int64_t)p->vx * p->vx + (int64_t)p->vy * p->vy));
  if (s > PUCK_MAX_V) {
    p->vx = (int32_t)((int64_t)p->vx * PUCK_MAX_V / s);
    p->vy = (int32_t)((int64_t)p->vy * PUCK_MAX_V / s);
  }
}

// Puck vs a paddle (two discs). The paddle is far heavier: the puck's velocity relative to it reflects off the
// contact normal (restitution ~0.9), then the paddle's own movement is added: a still paddle bounces it, a
// swinging one smashes it.
static int hit(puck_t* g, int p) {
  puck_body_t* k = &g->puck;
  const puck_body_t* b = &g->pad[p];
  int64_t dx = k->x - b->x, dy = k->y - b->y;
  int64_t reach = (int64_t)(PUCK_PADDLE_R + PUCK_R) * Q + Q / 2;
  int64_t d2 = dx * dx + dy * dy;
  if (d2 >= reach * reach) return 0;
  int64_t d = isqrt((uint64_t)d2);
  if (d == 0) dx = p == 0 ? Q : -Q, dy = 0, d = Q;  // dead centre: push it towards the other side
  int64_t rvx = k->vx - b->vx, rvy = k->vy - b->vy;
  int64_t along = (rvx * dx + rvy * dy) / d;  // Q8: relative speed along the normal (negative = closing)
  k->x = b->x + (int32_t)(dx * reach / d);   // out of the paddle
  k->y = b->y + (int32_t)(dy * reach / d);
  if (along < 0) {
    int64_t j = -along * 19 / 10;  // 1 + restitution 0.9
    k->vx = (int32_t)(rvx + j * dx / d + b->vx);
    k->vy = (int32_t)(rvy + j * dy / d + b->vy);
    int32_t min = 140;  // a touch always sends it somewhere
    if (iabs(k->vx) + iabs(k->vy) < min) k->vx += (int32_t)(dx * min / d), k->vy += (int32_t)(dy * min / d);
  } else {  // already separating (the paddle chased it): give it the paddle's push
    k->vx += b->vx / 2;
    k->vy += b->vy / 2;
  }
  cap_speed(k);
  g->hits++;
  g->rally++;
  if (g->rally > g->best_rally) g->best_rally = g->rally;
  return p == 0 ? PUCK_EV_HIT1 : PUCK_EV_HIT2;
}

static void goal(puck_t* g, int scorer, uint32_t t, int* ev) {
  g->score[scorer]++;
  *ev |= scorer == 0 ? PUCK_EV_GOAL1 : PUCK_EV_GOAL2;
  LOG_I(TAG, "GOAL player %d: %d-%d (rally %u)", scorer + 1, g->score[0], g->score[1], (unsigned)g->rally);
  if (g->score[scorer] >= PUCK_WIN) {
    g->state = PUCK_OVER;
    g->winner = scorer;
    g->ended_at = t;
    *ev |= PUCK_EV_OVER;
    LOG_I(TAG, "player %d wins %d-%d (%u hits, best rally %u)", scorer + 1, g->score[0], g->score[1],
          (unsigned)g->hits, (unsigned)g->best_rally);
    return;
  }
  home(g);
  serve(g, 1 - scorer, t);
}

static void step(puck_t* g, uint32_t t, int* ev) {
  g->steps++;
  move_paddles(g);
  puck_body_t* k = &g->puck;
  if ((int32_t)(t - g->serve_until) < 0) {  // waiting to be served: still (the first face-off drifts)
    if (!(k->vx || k->vy)) return;
  }
  // two half-steps so a fast puck can't jump through a paddle
  for (int half = 0; half < 2; half++) {
    k->x += k->vx / 2;
    k->y += k->vy / 2;
    for (int p = 0; p < 2; p++) *ev |= hit(g, p);
  }
  k->vx -= k->vx / 200;  // air-table friction: barely any
  k->vy -= k->vy / 200;
  const int32_t r = PUCK_R * Q;
  if (k->y - r < 1 * Q) k->y = 1 * Q + r, k->vy = iabs(k->vy), *ev |= PUCK_EV_WALL;
  if (k->y + r > 31 * Q) k->y = 31 * Q - r, k->vy = -iabs(k->vy), *ev |= PUCK_EV_WALL;
  bool mouth = k->y >= PUCK_GOAL_Y0 * Q && k->y <= (PUCK_GOAL_Y1 + 1) * Q;
  if (k->x - r < 1 * Q) {
    if (!mouth) k->x = 1 * Q + r, k->vx = iabs(k->vx), *ev |= PUCK_EV_WALL;
    else if (k->x < -r) goal(g, 1, t, ev);  // in the left goal: player 2 scores
  }
  if (k->x + r > 63 * Q) {
    if (!mouth) k->x = 63 * Q - r, k->vx = -iabs(k->vx), *ev |= PUCK_EV_WALL;
    else if (k->x > 64 * Q + r) goal(g, 0, t, ev);
  }
}

int puck_tick(puck_t* g, uint32_t now) {
  int ev = 0;
  if (g->state != PUCK_PLAYING) {
    g->sim_t = now;
    return 0;
  }
  if (g->steps == 0 && g->hits == 0 && g->score[0] + g->score[1] == 0 && g->sim_t == now) ev |= PUCK_EV_START;
  if ((int32_t)(now - g->sim_t) > 500) g->sim_t = now - 500;  // a long stall: don't fast-forward forever
  while ((int32_t)(now - g->sim_t) >= PUCK_TICK_MS && g->state == PUCK_PLAYING) {
    g->sim_t += PUCK_TICK_MS;
    step(g, g->sim_t, &ev);
  }
  return ev;
}

void puck_place(puck_t* g, int x, int y, int vx_q8, int vy_q8) {
  g->puck = (puck_body_t){.x = x * Q, .y = y * Q, .vx = vx_q8, .vy = vy_q8};
  g->serve_until = g->sim_t;
}

void puck_place_paddle(puck_t* g, int player, int x, int y) {
  g->pad[player].x = x * Q;
  g->pad[player].y = y * Q;
  g->pad[player].vx = g->pad[player].vy = 0;
}

// ---------------------------------------------------------------- drawing

static const rgb_t P_COL[2] = {{235, 60, 60}, {60, 140, 255}};

static void draw_rink(fb_t* fb) {
  fb_rect(fb, 0, 0, 64, 32, rgb(8, 16, 28));  // the ice (dark: the LEDs make it glow)
  for (int y = 1; y < 31; y += 2) fb_px(fb, 31, y, rgb(70, 25, 40)), fb_px(fb, 32, y, rgb(70, 25, 40));  // centre line
  static const int8_t C[][2] = {{0, -5}, {2, -5}, {4, -3}, {5, -1}, {5, 1}, {4, 3}, {2, 5}, {0, 5}};  // centre circle
  for (int i = 0; i < 8; i++)
    for (int s = 0; s < 2; s++) {
      int cx = s ? 32 + C[i][0] : 31 - C[i][0];
      fb_px(fb, cx, 16 + C[i][1], rgb(30, 45, 70));
    }
  rgb_t board = rgb(120, 135, 160);
  fb_rect(fb, 0, 0, 64, 1, board);
  fb_rect(fb, 0, 31, 64, 1, board);
  fb_rect(fb, 0, 0, 1, PUCK_GOAL_Y0, board);  // the ends, outside the goal mouths
  fb_rect(fb, 0, PUCK_GOAL_Y1 + 1, 1, 31 - PUCK_GOAL_Y1, board);
  fb_rect(fb, 63, 0, 1, PUCK_GOAL_Y0, board);
  fb_rect(fb, 63, PUCK_GOAL_Y1 + 1, 1, 31 - PUCK_GOAL_Y1, board);
  for (int s = 0; s < 2; s++) {  // goal mouths in each player's colour, and the crease
    int x = s ? 63 : 0;
    fb_rect(fb, x, PUCK_GOAL_Y0, 1, PUCK_GOAL_Y1 - PUCK_GOAL_Y0 + 1, rgb_dim(P_COL[s], 45));
    int cx = s ? 60 : 3;
    fb_px(fb, cx, PUCK_GOAL_Y0 + 1, rgb_dim(P_COL[s], 25));
    fb_px(fb, cx, PUCK_GOAL_Y1 - 1, rgb_dim(P_COL[s], 25));
    fb_rect(fb, s ? 59 : 4, PUCK_GOAL_Y0 + 3, 1, PUCK_GOAL_Y1 - PUCK_GOAL_Y0 - 5, rgb_dim(P_COL[s], 25));
  }
}

static void draw_paddle(fb_t* fb, const puck_body_t* b, int p) {
  int cx = (b->x + Q / 2) / Q, cy = (b->y + Q / 2) / Q;
  static const char* const S[] = {".OOO.", "OCCCO", "OCHCO", "OCCCO", ".OOO."};
  for (int r = 0; r < 5; r++)
    for (int c = 0; c < 5; c++) {
      char ch = S[r][c];
      if (ch == '.') continue;
      rgb_t col = ch == 'O' ? rgb_dim(P_COL[p], 70) : ch == 'H' ? rgb(255, 235, 220) : P_COL[p];  // rim, knob, top
      fb_px(fb, cx - 2 + c, cy - 2 + r, col);
    }
}

static void draw_score(fb_t* fb, const puck_t* g) {
  char s[4];
  snprintf(s, sizeof(s), "%d", g->score[0]);
  text_draw(fb, 31 - 2 - text_width(s), 2, s, rgb_dim(P_COL[0], 55));
  snprintf(s, sizeof(s), "%d", g->score[1]);
  text_draw(fb, 33 + 2, 2, s, rgb_dim(P_COL[1], 55));
}

static void box(fb_t* fb, int y, int h) {
  fb_rect(fb, 6, y, 52, h, rgb(0, 0, 0));
  fb_rect(fb, 6, y, 52, 1, rgb(70, 80, 110));
  fb_rect(fb, 6, y + h - 1, 52, 1, rgb(70, 80, 110));
}

static void centred(fb_t* fb, int y, const char* s, rgb_t c) { text_draw(fb, 32 - text_width(s) / 2, y, s, c); }

void puck_render(const puck_t* g, fb_t* fb, uint32_t now, pad_kind_t kind, int layout) {
  draw_rink(fb);
  draw_score(fb, g);
  for (int p = 0; p < 2; p++) draw_paddle(fb, &g->pad[p], p);
  bool frozen = g->state == PUCK_PLAYING && (int32_t)(g->sim_t - g->serve_until) < 0 && !(g->puck.vx || g->puck.vy);
  if (!frozen || (now / 120) % 2) {
    int px = (g->puck.x + Q / 2) / Q - 1, py = (g->puck.y + Q / 2) / Q - 1;
    int sp = iabs(g->puck.vx) + iabs(g->puck.vy);
    if (sp > 300) fb_px(fb, px - (g->puck.vx > 0 ? 1 : -1) * 1 + (g->puck.vx > 0 ? 0 : 1), py + 1, rgb(90, 80, 40));
    fb_rect(fb, px, py, 2, 2, rgb(255, 230, 110));
    fb_px(fb, px, py, rgb(255, 255, 220));
  }
  if (g->state == PUCK_TITLE) {
    box(fb, 3, 26);
    centred(fb, 5, "HOCKEY", rgb(255, 200, 60));
    text_draw(fb, 9, 12, "P1", P_COL[0]);
    char p2[12];
    snprintf(p2, sizeof(p2), "P2 %s", g->cpu ? "CPU" : "READY");
    text_draw(fb, 55 - text_width(p2), 12, p2, P_COL[1]);
    int w = 9 + text_width("START");
    btn_draw(fb, 32 - w / 2, 20, kind, (face_layout_t)layout, BTN_CROSS, rgb(255, 170, 70));
    text_draw(fb, 32 - w / 2 + 9, 20, "START", rgb(230, 230, 238));
  } else if (g->state == PUCK_PAUSED) {
    box(fb, 9, 14);
    centred(fb, 13, "PAUSED", rgb(230, 230, 238));
  } else if (g->state == PUCK_OVER) {
    box(fb, 3, 26);
    centred(fb, 5, g->winner == 0 ? "RED WINS" : "BLUE WINS", P_COL[g->winner == 0 ? 0 : 1]);
    char s[16];
    snprintf(s, sizeof(s), "%d - %d", g->score[0], g->score[1]);
    centred(fb, 12, s, rgb(230, 230, 238));
    if ((int32_t)(now - g->ended_at) >= PUCK_GUARD_MS) {
      int w = 9 + text_width("AGAIN");
      btn_draw(fb, 32 - w / 2, 20, kind, (face_layout_t)layout, BTN_CROSS, rgb(255, 170, 70));
      text_draw(fb, 32 - w / 2 + 9, 20, "AGAIN", rgb(230, 230, 238));
    }
  }
}
