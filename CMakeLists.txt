cmake_minimum_required(VERSION 3.16.0)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

set(BLUEPAD32_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/external/bluepad32)
set(BTSTACK_ROOT ${BLUEPAD32_ROOT}/external/btstack)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# APPEND (not set): PlatformIO injects src/ as a component via EXTRA_COMPONENT_DIRS.
# Bluepad32 + its BTstack (run `python3 tools/tb.py deps` once) and the HUB75 panel driver.
list(APPEND EXTRA_COMPONENT_DIRS ${BLUEPAD32_ROOT}/src/components lib/HUB75)
project(claude_tidbyt)
