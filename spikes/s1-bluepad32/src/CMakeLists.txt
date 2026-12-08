get_filename_component(REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../.. ABSOLUTE)

# Reuses the production HUB75 adapter (src/display.cpp) so the spike measures the real display path.
idf_component_register(
  SRCS "main.c" "pad.c" "net.c" "render.c" "metrics.c" "console.c" "${REPO_ROOT}/src/display.cpp"
       "${REPO_ROOT}/src/core/ui/fb.c" "${REPO_ROOT}/src/core/ui/view_diag_pad.c"
  INCLUDE_DIRS "."
  PRIV_INCLUDE_DIRS "${REPO_ROOT}/src"
  REQUIRES bluepad32 btstack HUB75 nvs_flash esp_wifi esp_netif esp_event esp_http_server esp_timer console mbedtls)
