cmake_minimum_required(VERSION 3.16.0)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

get_filename_component(REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
set(BLUEPAD32_ROOT ${REPO_ROOT}/external/bluepad32)
set(BTSTACK_ROOT ${BLUEPAD32_ROOT}/external/btstack)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# APPEND (not set): PlatformIO injects src/ as a component via EXTRA_COMPONENT_DIRS.
# Bluepad32 + integrated BTstack component (run `tb.py deps` first), and the HUB75 driver.
list(APPEND EXTRA_COMPONENT_DIRS ${BLUEPAD32_ROOT}/src/components ${REPO_ROOT}/lib/HUB75)
project(spike_s1)
