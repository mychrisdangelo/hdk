# Device firmware component: the pure-C core (src/core) + the ESP32 shell (src/platform/esp32).
# Host-only code (simulator, vendored cJSON — the device uses IDF's json component) is excluded.
FILE(GLOB_RECURSE app_sources ${CMAKE_SOURCE_DIR}/src/*.*)
list(FILTER app_sources EXCLUDE REGEX ".*/src/host/.*")

idf_component_register(
  SRCS ${app_sources}
  INCLUDE_DIRS "." "platform/esp32"
  REQUIRES bluepad32 btstack HUB75 nvs_flash esp_timer json esp_driver_uart esp_driver_gpio vfs
           esp_wifi esp_netif esp_event esp_http_server esp_https_server esp-tls mbedtls)

# Per-function stack frames (.su next to each object) for `python3 tools/tb.py stack`, which adds the whole call
# graph from the ELF (every function's `entry a1, N`) to estimate the shell task's worst path. No code change.
target_compile_options(${COMPONENT_LIB} PRIVATE -fstack-usage -fcallgraph-info=su)

# display.cpp: turn the HUB75 driver's busy-wait in flipDMABuffer() into a sleeping poll (see the comment there).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=i2s_parallel_is_previous_buffer_free")

# Panel colour depth: the DMA bit-planes live in internal RAM and scale with it (8-bit: 45.7 KB). Tried 6-bit on
# 2026-12-07 (2374, USB-only): the panel took 8 KB less, yet free internal heap went DOWN (29.5 → 22.5 KB, min 23 →
# 16 KB, largest block 19 → 12 KB): other allocators take internal RAM when it's there and the layout fragments
# worse. So 8 stays. PUBLIC on the HUB75 library so display.cpp sees the same struct layout.
set(TIDBYT_PANEL_BITS 8)
idf_component_get_property(hub75_lib HUB75 COMPONENT_LIB)
target_compile_definitions(${hub75_lib} PUBLIC PIXEL_COLOR_DEPTH_BITS=${TIDBYT_PANEL_BITS})
message(STATUS "HUB75 panel colour depth: ${TIDBYT_PANEL_BITS} bits")
