// The menu apps, in PS-menu order (after the Claude sessions). See apps/apps.h to add one.
#include "core/apps/apps.h"

static const app_def_t* const APPS[] = {
    &APP_CONTROLLER_TEST, &APP_PAIR_CONTROLLER, &APP_SNAKE,  &APP_LANDER, &APP_DUSTRUN, &APP_PRISM, &APP_DIGDASH, &APP_PUCK,  // games together
    &APP_SAVER,
    &APP_COMPUTERS,
    &APP_NETWORK,         &APP_CONTROLLER_SETTINGS, &APP_SETTINGS, &APP_ABOUT, &APP_WIFI_SETUP, &APP_WIFI_PICK, &APP_WIFI_KEYS,  // WiFi setup: no row (opened from NETWORK/API)
    &APP_NAME_KEYS, &APP_NAME_LIST,  // naming a session: no row (opened from a session's NAME level)
};
#define N_APPS ((int)(sizeof(APPS) / sizeof(APPS[0])))

int apps_count(void) { return N_APPS; }

const app_def_t* apps_at(int i) { return i >= 0 && i < N_APPS ? APPS[i] : NULL; }

const app_def_t* apps_by_view(view_t v) {
  for (int i = 0; i < N_APPS; i++)
    if (APPS[i]->view == v) return APPS[i];
  return NULL;
}

const app_def_t* apps_by_menu(menu_kind_t k) {
  for (int i = 0; i < N_APPS; i++)
    if (APPS[i]->menu == k) return APPS[i];
  return NULL;
}
