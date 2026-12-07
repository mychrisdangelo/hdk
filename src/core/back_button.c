#include "core/back_button.h"

#include "core/log.h"

static const char* TAG = "backbtn";

const char* rb_action_name(rb_action_t a) {
  switch (a) {
    case RB_NONE: return "none";
    case RB_PAIR: return "pair";
    case RB_FORGET_CONTROLLERS: return "forget controllers";
    case RB_CONFIRM_ALL: return "ask reset everything";
    case RB_RESET_ALL: return "reset everything";
  }
  return "?";
}

rb_action_t rb_on_boot(rb_boot_t* s, bool counts, bool gpio_known) {
  if (!counts) {  // a crash / watchdog / software restart is never a press, and it ends any gesture in progress
    LOG_I(TAG, "boot: not a power-on/EN restart: no count (was %u%s)", (unsigned)s->count, s->armed ? ", question dropped" : "");
    s->count = 0;
    s->armed = false;
    return RB_NONE;
  }
  if (gpio_known) {
    LOG_I(TAG, "boot: the back button is a GPIO on this unit: restarts don't count");
    s->count = 0;
    s->armed = false;
    return RB_NONE;
  }
  if (s->armed) {
    LOG_W(TAG, "boot: restarted while RESET EVERYTHING? was showing: CONFIRMED");
    s->count = 0;
    s->armed = false;
    return RB_RESET_ALL;
  }
  if (s->count < 255) s->count++;
  rb_action_t a = RB_NONE;
  if (s->count >= RB_CONFIRM_AT) {
    s->count = 0;  // armed later, by the shell, once the question has been readable for RB_ARM_AFTER_MS
    a = RB_CONFIRM_ALL;
  } else if (s->count == RB_FORGET_AT) {
    a = RB_FORGET_CONTROLLERS;  // keep counting: two more quick restarts ask to reset everything
  }
  LOG_I(TAG, "boot: quick restart #%u → %s", (unsigned)(a == RB_CONFIRM_ALL ? RB_CONFIRM_AT : s->count), rb_action_name(a));
  return a;
}

void rb_gpio_init(rb_gpio_t* g, uint32_t now) {
  *g = (rb_gpio_t){.st = 0, .raw = false, .raw_since = now};
}

static bool stable(const rb_gpio_t* g, uint32_t now, uint32_t ms) { return (uint32_t)(now - g->raw_since) >= ms; }

rb_action_t rb_gpio_sample(rb_gpio_t* g, bool pressed, uint32_t now, bool confirming) {
  if (pressed != g->raw) {
    g->raw = pressed;
    g->raw_since = now;
  }
  if (g->st == 0) {  // until it has been seen released, nothing counts (a stuck or wrong line never acts)
    if (!g->raw && stable(g, now, RB_RELEASED_FIRST_MS)) {
      g->st = 1;
      LOG_I(TAG, "gpio: line reads released: back button armed");
    }
    return RB_NONE;
  }
  if (g->st == 1 && g->raw && stable(g, now, RB_DEBOUNCE_MS)) {
    g->st = 2;
    g->down_at = g->raw_since;
    LOG_I(TAG, "gpio: back button down");
    return RB_NONE;
  }
  if (g->st == 2 && !g->raw && stable(g, now, RB_DEBOUNCE_MS)) {
    g->st = 1;
    uint32_t held = g->raw_since - g->down_at;
    g->presses++;
    rb_action_t a = confirming ? RB_RESET_ALL
                    : held >= RB_HOLD_ALL_MS ? RB_CONFIRM_ALL
                    : held >= RB_HOLD_FORGET_MS ? RB_FORGET_CONTROLLERS
                                                : RB_PAIR;
    LOG_I(TAG, "gpio: back button up after %ums%s → %s", (unsigned)held, confirming ? " (question showing)" : "",
          rb_action_name(a));
    return a;
  }
  return RB_NONE;
}

uint32_t rb_gpio_held_ms(const rb_gpio_t* g, uint32_t now) { return g->st == 2 ? now - g->down_at : 0; }
