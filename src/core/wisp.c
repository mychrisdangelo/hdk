// WISP — design
//
// Hook: you are a little spark of light drifting through an endless dark cave; hold to rise, let go to sink,
//       and thread the narrowing passage as long as you can.
//
// Controls (roles, so every controller works the same; the screen draws the controller's own buttons):
//   hold ✕ (PlayStation) / A (Switch, confirm role) or ↑ = rise; R2 / ZR is analog thrust (squeeze less, rise
//   less); let go = sink. OPTIONS / + = pause. ○ / B (back) = the PS menu (the run pauses). Keyboard / API presses
//   carry no release, so each one is a short burst (WISP_PULSE_MS).
// Scoring: 1 point per WISP_COLS_PER_POINT columns flown + WISP_MOTE_POINTS per golden mote collected. One life;
//   the best score is kept for the session.
// Difficulty: the scroll speeds up (15.6 → 33.6 px/s) and the cave narrows (18 → 8 open rows) with distance; the
//   cave's slope gets steeper; from column 160 stalactites / stalagmites jut in (always leaving ≥ 6 rows).
// Why it reads at 10 feet on 64x32: one bright white-hot 2x2 spark with a fading tail on near-black, the cave as
//   solid deep-blue rock with a lit edge (brighter near the spark, like it lights the walls), golden motes that
//   blink, and a 6-px bar with only the score. Nothing smaller than 2 px matters to play.
//
// Physics: fixed 25 ms steps from the clock (40 Hz), integer Q8 maths, xorshift32 cave: same seed + same inputs
// = same run. The cave is a 128-column ring generated just ahead of the screen; nothing is allocated.
#include "core/wisp.h"

#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "core/ui/btn.h"
#include "core/ui/text.h"

static const char* TAG = "wisp";

static uint32_t rnd(uint32_t* s) {  // xorshift32
  uint32_t x = *s ? *s : 0x9e3779b9u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  return *s = x;
}
static int rnd_range(uint32_t* s, int lo, int hi) { return lo + (int)(rnd(s) % (uint32_t)(hi - lo + 1)); }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

int wisp_gap_for(uint32_t col) {
  int g = WISP_GAP0 - (int)(col / WISP_GAP_EVERY);
  return g < WISP_GAP_MIN ? WISP_GAP_MIN : g;
}
int wisp_speed_for(uint32_t col) {
  int s = WISP_SPEED0 + (int)(col / WISP_SPEED_EVERY);
  return s > WISP_SPEED_MAX ? WISP_SPEED_MAX : s;
}
uint32_t wisp_col(const wisp_t* g) { return g->scroll_q >> 8; }

bool wisp_open(const wisp_t* g, uint32_t col, int row) {
  if (col >= g->gen_col || col + WISP_RING <= g->gen_col) return false;  // not generated (or long gone)
  uint32_t i = col & (WISP_RING - 1);
  return row >= g->top[i] && row <= g->bot[i];
}

// ---------------------------------------------------------------- the cave

static void gen_column(wisp_t* g) {
  uint32_t c = g->gen_col, i = c & (WISP_RING - 1);
  int gap = wisp_gap_for(c);
  // the middle wanders: a slope that changes now and then, steeper further in
  // ≤ 1 row per column: at top speed (0.84 col/step) that's ≈ 65% of the spark's top vertical speed, so a
  // player can always follow the cave
  int steep = c < 300 ? 2 : c < 900 ? 3 : 4;  // rows per 4 columns, at most
  if (c % 6 == 0) g->drift = (int8_t)clampi(g->drift + rnd_range(&g->rng, -2, 2), -steep, steep);
  int lo = WISP_FIELD_Y + gap / 2, hi = 31 - (gap - gap / 2) + 1;  // where the middle may be (Q0)
  g->centre_q = (int16_t)(g->centre_q + g->drift * 4);              // Q4: drift rows per 4 columns
  if (g->centre_q < lo * 16) g->centre_q = (int16_t)(lo * 16), g->drift = (int8_t)(steep / 2 + 1);
  if (g->centre_q > hi * 16) g->centre_q = (int16_t)(hi * 16), g->drift = (int8_t)-(steep / 2 + 1);
  int mid = g->centre_q / 16;
  int top = mid - gap / 2, bot = top + gap - 1;
  top = clampi(top, WISP_FIELD_Y, 31);
  bot = clampi(bot, top, 31);
  // a spike: two columns jutting from the roof or the floor
  if (c >= WISP_SPIKES_FROM && c >= g->next_spike && !g->spike_left) {
    int room = (bot - top + 1) - WISP_PASS_MIN - 2;  // the cave may shift a row or two under the spike
    int len = room > 0 ? rnd_range(&g->rng, (room + 1) / 2, room) : 0;
    g->spike_len = (int8_t)((rnd(&g->rng) & 1) ? len : -len);
    g->spike_left = 2;
    int every = c < 600 ? 70 : c < 1200 ? 50 : 34;
    g->next_spike = c + (uint32_t)rnd_range(&g->rng, every, every + 30);
    LOG_D(TAG, "spike at column %u: %d rows from the %s", (unsigned)c, len, g->spike_len >= 0 ? "roof" : "floor");
  }
  if (g->spike_left) {  // one side, one length, both columns; never below the pass minimum
    g->spike_left--;
    if (g->spike_len > 0) top = clampi(top + g->spike_len, top, bot - WISP_PASS_MIN + 1);
    else bot = clampi(bot + g->spike_len, top + WISP_PASS_MIN - 1, bot);
  }
  g->top[i] = (uint8_t)top;
  g->bot[i] = (uint8_t)bot;
  // a mote in the middle of the passage
  if (c >= g->next_mote) {
    for (int k = 0; k < WISP_MOTES; k++)
      if (!g->motes[k].alive || g->motes[k].col + WISP_W < c) {
        int row = clampi((top + bot) / 2 + rnd_range(&g->rng, -2, 2), top, bot);
        g->motes[k] = (wisp_mote_t){.col = c, .row = (uint8_t)row, .alive = true};
        break;
      }
    g->next_mote = c + (uint32_t)rnd_range(&g->rng, 28, 52);
  }
  g->gen_col++;
}

void wisp_fill(wisp_t* g) {
  uint32_t want = wisp_col(g) + WISP_W + 4;
  while (g->gen_col < want) gen_column(g);
}

void wisp_reset(wisp_t* g, uint32_t seed) {
  int best = g->best;
  memset(g, 0, sizeof(*g));
  g->best = best;
  g->rng = seed ? seed : 0x51c0ffeeu;
  g->centre_q = (int16_t)(((WISP_FIELD_Y + 31) / 2) * 16);
  g->next_spike = WISP_SPIKES_FROM;
  g->next_mote = 40;
  g->speed = WISP_SPEED0;
  g->y = ((WISP_FIELD_Y + 31) / 2) << 8;
  for (int k = 0; k < WISP_TRAIL; k++) g->trail[k] = (uint8_t)(g->y >> 8);
  wisp_fill(g);
  g->state = WISP_TITLE;
  LOG_I(TAG, "new run (seed 0x%08x, best %d)", (unsigned)seed, g->best);
}

// ---------------------------------------------------------------- input

bool wisp_running(const wisp_t* g) { return g->state == WISP_PLAYING; }

void wisp_pause(wisp_t* g) {
  if (g->state != WISP_PLAYING) return;
  g->state = WISP_PAUSED;
  g->thrusting = false;
  LOG_I(TAG, "paused (column %u, score %d)", (unsigned)wisp_col(g), g->score);
}

bool wisp_press(wisp_t* g, button_t b, uint32_t now) {
  if (b == BTN_OPTIONS) {
    if (g->state == WISP_PLAYING) wisp_pause(g);
    else if (g->state == WISP_PAUSED) {
      g->state = WISP_PLAYING;
      g->sim_t = now;  // no catch-up for the time spent paused
      g->thrust_until = 0;
      LOG_I(TAG, "resumed");
    }
    return true;
  }
  bool fly = b == BTN_CROSS || b == BTN_UP;
  if (!fly) return false;
  switch (g->state) {
    case WISP_OVER:
      if ((int32_t)(now - g->ended_at) < WISP_GUARD_MS) return true;  // don't skip the result by mashing
      wisp_reset(g, g->rng ^ now);
      // fall through: the same press starts the new run
    case WISP_TITLE:
      g->state = WISP_PLAYING;
      g->sim_t = now;
      LOG_I(TAG, "start (best %d)", g->best);
      break;
    case WISP_PAUSED: return false;  // OPTIONS resumes
    default: break;
  }
  g->thrust_until = now + WISP_PULSE_MS;
  g->thrust_seen = false;
  return true;
}

void wisp_set_held(wisp_t* g, uint32_t held, int r2, uint32_t now) {
  (void)now;
  g->held = held;
  g->r2 = (uint16_t)clampi(r2, 0, PAD_TRIGGER_MAX);
  if (held & (BTN_CROSS | BTN_UP)) g->thrust_seen = true;
  else if (g->thrust_seen) {  // the real button came up: end the press pulse at once
    g->thrust_seen = false;
    g->thrust_until = 0;
  }
}

// ---------------------------------------------------------------- physics

// Thrust this step, Q8 px/tick²: full from a held button or a pulse, proportional from R2.
static int thrust(const wisp_t* g, uint32_t t) {
  if ((g->held & (BTN_CROSS | BTN_UP)) || (int32_t)(g->thrust_until - t) > 0) return WISP_THRUST;
  if (g->r2 > PAD_TRIGGER_MAX / 16) return WISP_THRUST * g->r2 / PAD_TRIGGER_MAX;
  return 0;
}

static bool hits_rock(const wisp_t* g) {
  int row = (int)(g->y >> 8);
  uint32_t c = wisp_col(g) + WISP_X;
  for (int dx = 0; dx < 2; dx++)
    for (int dy = 0; dy < 2; dy++)
      if (!wisp_open(g, c + (uint32_t)dx, row + dy)) return true;
  return false;
}

static int step(wisp_t* g, uint32_t t) {
  int ev = 0;
  int th = thrust(g, t);
  g->thrusting = th > 0;
  g->vy += WISP_GRAVITY - th;
  g->vy = clampi(g->vy, -WISP_VMAX, WISP_VMAX);
  g->y += g->vy;
  int ymin = (WISP_FIELD_Y - 1) << 8, ymax = 31 << 8;  // off the cave entirely still counts as rock
  if (g->y < ymin) g->y = ymin;
  if (g->y > ymax) g->y = ymax;
  uint32_t before = wisp_col(g);
  g->scroll_q += (uint32_t)g->speed;
  uint32_t col = wisp_col(g);
  if (col != before) {
    int s = wisp_speed_for(col);
    if (s / 20 != g->speed / 20) ev |= WISP_EV_FASTER;
    g->speed = (int16_t)s;
    g->score += (int)(col / WISP_COLS_PER_POINT - before / WISP_COLS_PER_POINT);
    wisp_fill(g);
  }
  if ((++g->steps & 1) == 0) {
    memmove(g->trail + 1, g->trail, WISP_TRAIL - 1);
    g->trail[0] = (uint8_t)(g->y >> 8);
  }
  // motes: touch within a pixel of the spark
  int row = (int)(g->y >> 8);
  for (int k = 0; k < WISP_MOTES; k++) {
    wisp_mote_t* m = &g->motes[k];
    if (!m->alive) continue;
    int dx = (int)(m->col - (col + WISP_X)), dy = m->row - row;
    if (dx >= -1 && dx <= 2 && dy >= -1 && dy <= 2) {
      m->alive = false;
      g->motes_got++;
      g->score += WISP_MOTE_POINTS;
      ev |= WISP_EV_MOTE;
      LOG_I(TAG, "mote %d at column %u: score %d", g->motes_got, (unsigned)col, g->score);
    } else if (m->col + 2 < col) {
      m->alive = false;  // scrolled off
    }
  }
  if (hits_rock(g)) {
    g->state = WISP_OVER;
    g->ended_at = t;
    g->crash_row = (int16_t)row;
    g->thrusting = false;
    g->new_best = g->score > g->best;
    if (g->new_best) g->best = g->score;
    ev |= WISP_EV_CRASH;
    LOG_I(TAG, "game over: hit the rock at column %u row %d (gap %d, speed %d): score %d (%d motes), best %d%s",
          (unsigned)col, row, wisp_gap_for(col), g->speed, g->score, g->motes_got, g->best,
          g->new_best ? " (new best)" : "");
  }
  return ev;
}

int wisp_tick(wisp_t* g, uint32_t now) {
  if (g->state != WISP_PLAYING) return 0;
  int ev = 0;
  if (g->steps == 0 && g->sim_t == now) ev |= WISP_EV_START;
  if ((int32_t)(now - g->sim_t) > 500) g->sim_t = now - 500;  // a long stall: don't fast-forward the cave
  while (g->state == WISP_PLAYING && (int32_t)(now - g->sim_t) >= 0) {
    ev |= step(g, g->sim_t);
    g->sim_t += WISP_TICK_MS;
  }
  return ev;
}

// ---------------------------------------------------------------- render

static const rgb_t C_BAR = {10, 12, 30}, C_RULE = {30, 40, 90};

static rgb_t scale(rgb_t c, int pct) {
  return rgb((uint8_t)(c.r * pct / 100), (uint8_t)(c.g * pct / 100), (uint8_t)(c.b * pct / 100));
}

static void draw_cave(const wisp_t* g, fb_t* fb, uint32_t now) {
  uint32_t c0 = wisp_col(g);
  int wy = (int)(g->y >> 8);
  for (int x = 0; x < WISP_W; x++) {
    uint32_t c = c0 + (uint32_t)x, i = c & (WISP_RING - 1);
    int top = g->top[i], bot = g->bot[i];
    // the spark lights the walls near it
    int d = x - WISP_X;
    if (d < 0) d = -d;
    int light = 100 - d * 2;
    if (light < 55) light = 55;
    for (int y = WISP_FIELD_Y; y < 32; y++) {
      if (y >= top && y <= bot) continue;
      int depth = y < top ? top - y : y - bot;  // rows into the rock
      rgb_t rock = depth == 1 ? rgb(90, 150, 245) : depth == 2 ? rgb(40, 70, 160) : rgb(22, 34, 96);
      // a faint mineral glint, fixed to the world
      if (depth > 2 && ((c * 7 + (uint32_t)y * 13) % 41) == 0) rock = rgb(90, 60, 170);
      int near = 100 - (y - wy < 0 ? wy - y : y - wy) * 2;
      fb_px(fb, x, y, scale(rock, light * (near < 70 ? 70 : near) / 100));
    }
  }
  // motes: gold, twinkling
  for (int k = 0; k < WISP_MOTES; k++) {
    const wisp_mote_t* m = &g->motes[k];
    if (!m->alive || m->col < c0 || m->col >= c0 + WISP_W) continue;
    int x = (int)(m->col - c0);
    bool hi = ((now / 160) + (uint32_t)k) % 3 != 0;
    fb_px(fb, x, m->row, hi ? rgb(255, 215, 80) : rgb(200, 140, 30));
    if (hi) {
      fb_px(fb, x - 1, m->row, rgb(110, 70, 10));
      fb_px(fb, x + 1, m->row, rgb(110, 70, 10));
      fb_px(fb, x, m->row - 1, rgb(110, 70, 10));
      fb_px(fb, x, m->row + 1, rgb(110, 70, 10));
    }
  }
}

static void draw_spark(const wisp_t* g, fb_t* fb, uint32_t now) {
  // the tail: one dot every two columns behind, fading
  for (int k = WISP_TRAIL - 1; k >= 0; k--) {
    int x = WISP_X - 1 - k * 2, pct = 70 - k * 11;
    fb_px(fb, x, g->trail[k], rgb((uint8_t)(120 * pct / 100), (uint8_t)(200 * pct / 100), (uint8_t)(255 * pct / 100)));
    if (k < 2) fb_px(fb, x, g->trail[k] + 1, rgb(40, 80, 120));
  }
  int y = (int)(g->y >> 8);
  rgb_t core = g->thrusting || g->state == WISP_TITLE ? rgb(255, 255, 255) : rgb(210, 240, 255);
  fb_rect(fb, WISP_X, y, 2, 2, core);
  if (g->thrusting && (now / 75) % 2) fb_px(fb, WISP_X - 1, y + 1, rgb(140, 220, 255));  // a flicker when rising
}

static void draw_burst(const wisp_t* g, fb_t* fb, uint32_t now) {
  int age = (int)(now - g->ended_at);
  if (age < 0) age = 0;
  int r = 1 + age / 70;
  if (r > 7) return;
  static const int8_t DIRS[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, -1}, {1, -1}, {-1, 1}};
  int pct = 100 - r * 12;
  for (int k = 0; k < 8; k++) {
    int rr = k < 4 ? r : r * 3 / 4;
    fb_px(fb, WISP_X + DIRS[k][0] * rr, g->crash_row + DIRS[k][1] * rr, scale(rgb(255, 230, 160), pct));
  }
}

static void draw_bar(const wisp_t* g, fb_t* fb, uint32_t now, bool prompt_waiting) {
  char s[16];
  fb_rect(fb, 0, 0, 64, 6, C_BAR);
  fb_rect(fb, 0, 6, 64, 1, C_RULE);
  snprintf(s, sizeof(s), "%d", g->score);
  text_draw(fb, 1, 0, s, rgb(255, 225, 140));
  // the speed as little chevrons (how deep you are), right side
  int lv = (g->speed - WISP_SPEED0) * 5 / (WISP_SPEED_MAX - WISP_SPEED0 + 1) + 1;
  for (int k = 0; k < 5; k++) {
    rgb_t c = k < lv ? rgb(110, 190, 255) : rgb(30, 40, 70);
    fb_px(fb, 44 + k * 3, 1, c);
    fb_px(fb, 45 + k * 3, 2, c);
    fb_px(fb, 44 + k * 3, 3, c);
  }
  if (prompt_waiting && (now / 300) % 2) {  // Claude needs you
    fb_rect(fb, 58, 0, 6, 6, C_BAR);
    glyph_draw(fb, 59, 0, GLYPH_BANG, rgb(255, 60, 200));
  }
}

// A box over the cave, right of the spark: line 1, then (optionally) the confirm button + line 2.
static void box(fb_t* fb, const char* l1, rgb_t c1, const char* l3, const wisp_labels_t* lb, const char* l2) {
  int w1 = text_width(l1), w3 = l3 ? text_width(l3) : 0, w2 = l2 ? text_width(l2) + 7 : 0;
  int w = w1;
  if (w3 > w) w = w3;
  if (w2 > w) w = w2;
  w += 6;
  int h = 2 + 7 + (l3 ? 7 : 0) + (l2 ? 7 : 0);
  // right of the spark when it fits there, else centred on the screen
  int x = w <= 44 ? 20 + (44 - w) / 2 : (64 - w) / 2, y = WISP_FIELD_Y + (WISP_FIELD_H - h) / 2;
  fb_rect(fb, x, y, w, h, C_RULE);
  fb_rect(fb, x + 1, y + 1, w - 2, h - 2, rgb(0, 0, 0));
  int ty = y + 2;
  text_draw(fb, x + (w - w1) / 2, ty, l1, c1);
  ty += 7;
  if (l3) {
    text_draw(fb, x + (w - w3) / 2, ty, l3, rgb(150, 170, 210));
    ty += 7;
  }
  if (l2) {
    int x2 = x + (w - w2) / 2;
    btn_draw(fb, x2, ty, lb->kind, lb->layout, BTN_CROSS, rgb(120, 170, 255));
    text_draw(fb, x2 + 7, ty, l2, rgb(255, 255, 255));
  }
}

void wisp_render(const wisp_t* g, fb_t* fb, uint32_t now, bool prompt_waiting, wisp_labels_t labels) {
  char l1[24], l3[24];
  fb_clear(fb);
  draw_cave(g, fb, now);
  if (g->state == WISP_OVER) draw_burst(g, fb, now);
  else draw_spark(g, fb, now);
  draw_bar(g, fb, now, prompt_waiting);
  switch (g->state) {
    case WISP_TITLE:
      if (g->best) snprintf(l3, sizeof(l3), "BEST %d", g->best);
      box(fb, "WISP", rgb(140, 220, 255), g->best ? l3 : NULL, &labels, "FLY");
      break;
    case WISP_PAUSED: box(fb, "PAUSED", rgb(255, 255, 255), NULL, &labels, NULL); break;
    case WISP_OVER: {
      if ((int32_t)(now - g->ended_at) < WISP_GUARD_MS) break;  // let the burst play
      if (g->new_best) {
        snprintf(l3, sizeof(l3), "%d", g->score);
        box(fb, "NEW BEST", rgb(255, 215, 80), l3, &labels, "AGAIN");
      } else {
        snprintf(l1, sizeof(l1), "SCORE %d", g->score);
        snprintf(l3, sizeof(l3), "BEST %d", g->best);
        box(fb, l1, rgb(255, 120, 90), l3, &labels, "AGAIN");
      }
      break;
    }
    default: break;
  }
}
