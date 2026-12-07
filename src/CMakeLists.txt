# Device firmware component: the pure-C core (src/core) + the ESP32 shell (src/platform/esp32).
# Host-only code (simulator, vendored cJSON — the device uses IDF's json component) is excluded.
FILE(GLOB_RECURSE app_sources ${CMAKE_SOURCE_DIR}/src/*.*)
list(FILTER app_sources EXCLUDE REGEX ".*/src/host/.*")

idf_component_register(
  SRCS ${app_sources}
  INCLUDE_DIRS "." "platform/esp32"
  REQUIRES bluepad32 btstack HUB75 nvs_flash esp_timer json esp_driver_uart vfs
           esp_wifi esp_netif esp_event esp_http_server)
