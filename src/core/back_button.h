// The button on the back of the Tidbyt (Gen1): pure decision logic, no hardware.
//
// Two ways the firmware can learn about it, both handled here so the shell only feeds facts in:
//   * as a GPIO (community-reported: GPIO15 on Gen1, active low; unverified on our units). rb_gpio_sample() is fed
//     the line level every loop: a press opens pairing, a 3 s hold forgets controllers, a 10 s hold asks to reset
//     everything. A line that reads "pressed" from the start never fires (it must read released first), so a
//     wrong guess about the pin can't wipe anything.
//   * as a restart (if the button is wired to EN, the chip just reboots). rb_on_boot() counts power-on/EN restarts
//     that come quickly one after another: 3 forgets controllers, 5 asks to reset everything, and one more restart
//     while that question is on screen confirms. Crashes, watchdogs and software restarts never count.
//     Once a GPIO press has been seen, restarts stop counting (the button is a GPIO on this unit).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define RB_SETTLE_MS 5000u        // up this long after a boot: the restart count starts again from zero
#define RB_FORGET_AT 3            // quick restarts → forget controllers
#define RB_CONFIRM_AT 5           // quick restarts → RESET EVERYTHING? (one more restart while asked = yes)
#define RB_CONFIRM_MS 15000u      // the question stays this long, then it's a no
#define RB_ARM_AFTER_MS 2000u     // a restart only says yes once the question has been on screen this long: tools
                                  // that reset the chip in a loop (esptool) restart faster and can never wipe
#define RB_HOLD_FORGET_MS 3000u   // GPIO: hold this long → forget controllers on release
#define RB_HOLD_ALL_MS 10000u     // GPIO: hold this long → RESET EVERYTHING? on release
#define RB_DEBOUNCE_MS 40u        // GPIO: a level must stay this long to count
#define RB_RELEASED_FIRST_MS 500u // GPIO: released this long before the first press counts (stuck line → never)

typedef enum {
  RB_NONE,
  RB_PAIR,                // open PAIR CONTROLLER
  RB_FORGET_CONTROLLERS,  // forget every controller, open pairing, say so
  RB_CONFIRM_ALL,         // ask RESET EVERYTHING?
  RB_RESET_ALL,           // confirmed: WiFi, computers, controllers (the colour order setting stays)
} rb_action_t;
const char* rb_action_name(rb_action_t a);

// ---------------------------------------------------------------- restarts (EN wiring)
typedef struct {  // persisted by the shell (NVS) across restarts
  uint8_t count;  // quick power-on/EN restarts so far
  bool armed;     // RESET EVERYTHING? has been on screen RB_ARM_AFTER_MS: the next restart confirms (the shell
                  // sets it then, and clears it when the question goes away)
} rb_boot_t;
// At boot. counts = the restart was power-on / EN (not a crash, watchdog, brownout or software restart).
// gpio_known = a GPIO press was seen on this unit before (restarts then never count). Updates *s; the shell saves
// it, clears count after RB_SETTLE_MS (rb_settled) and armed when the question goes away.
rb_action_t rb_on_boot(rb_boot_t* s, bool counts, bool gpio_known);

// ---------------------------------------------------------------- GPIO (direct wiring)
typedef struct {
  uint8_t st;          // 0 = waiting to see it released, 1 = up, 2 = down
  bool raw;            // last sampled level (true = pressed)
  uint32_t raw_since;  // when raw last changed
  uint32_t down_at;    // when the debounced press started
  uint32_t presses;    // completed presses (the shell persists "this unit's button is a GPIO" after the first)
} rb_gpio_t;
void rb_gpio_init(rb_gpio_t* g, uint32_t now);
// Feed the level every loop. confirming = RESET EVERYTHING? is on screen (any press then confirms).
rb_action_t rb_gpio_sample(rb_gpio_t* g, bool pressed, uint32_t now, bool confirming);
// While held: how long (0 = not held / not yet debounced).
uint32_t rb_gpio_held_ms(const rb_gpio_t* g, uint32_t now);
