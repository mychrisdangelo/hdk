// SNAKE on the PS menu (the game itself: core/snake.c). ○ = back to the menu, the game pauses; opening it again
// resumes where you left it.
#include <stdio.h>

#include "core/apps/apps.h"
#include "core/log.h"
#include "core/ui/widgets.h"

static const char* TAG = "app.snake";

static void row(const app_t* app, char* label, size_t n, glyph_t* g, rgb_t* c) {
  *g = GLYPH_SPARK;
  *c = rgb(120, 255, 140);
  snprintf(label, n, app->snake.state == SNAKE_PAUSED ? "SNAKE (PAUSED %d)" : "SNAKE", app->snake.score);
}

static void open(app_t* app, uint32_t now, fx_list_t* fx) {
  (void)fx;
  if (!app->snake.len || app->snake.state == SNAKE_DEAD) snake_reset(&app->snake, app->snake.rng ^ 0x5eed1234u ^ now);
  else if (app->snake.state == SNAKE_PLAYING) app->snake.state = SNAKE_PAUSED;  // resume where you left it
  app->view = VIEW_SNAKE;
  LOG_I(TAG, "menu → snake (score %d)", app->snake.score);
}

static void press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  (void)fx;
  if (b == BTN_CIRCLE) {  // ○ = back to the menu; the game pauses
    if (app->snake.state == SNAKE_PLAYING) app->snake.state = SNAKE_PAUSED;
    LOG_I(TAG, "snake → menu (score %d)", app->snake.score);
    menu_open(app);
  } else {
    snake_press(&app->snake, b, now);
  }
}

static void tick(app_t* app, uint32_t now, fx_list_t* fx) {
  int r = snake_tick(&app->snake, now);
  if (r > 0) fx_pad(fx, app->lightbar, 30);   // tiny tick when it eats
  else if (r < 0) fx_pad(fx, 0xff2030, 300);  // thud on a crash
}

// A prompt or PS took the screen mid-game: the game pauses (the menu row says PAUSED; nothing runs unseen).
static void hidden_tick(app_t* app, uint32_t now) {
  (void)now;
  if (app->snake.state != SNAKE_PLAYING) return;
  app->snake.state = SNAKE_PAUSED;
  LOG_I(TAG, "snake paused: left the screen (%s)", app_view_name(app->view));
}

static void render(const app_t* app, fb_t* fb, uint32_t now) {
  pad_kind_t k = app_pad_kind(app);
  char yes = padmap_face_letter(k, app_face_layout(app, k), BTN_CROSS);
  if (!yes) yes = padmap_role_position(app_face_layout(app, k), BTN_CROSS) == BTN_CIRCLE ? 'O' : 'X';
  snake_render(&app->snake, fb, now, app_pending_count(app) > 0, yes);
}

const app_def_t APP_SNAKE = {
    .view = VIEW_SNAKE,
    .menu = MENU_APP_SNAKE,
    .view_name = "snake",
    .row_id = "snake",
    .row = row,
    .open = open,
    .press = press,
    .tick = tick,
    .hidden_tick = hidden_tick,
    .render = render,
};
