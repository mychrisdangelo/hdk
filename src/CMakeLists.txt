# Device firmware component. Compiles src/** except host-only code (simulator, vendored host libs).
FILE(GLOB_RECURSE app_sources ${CMAKE_SOURCE_DIR}/src/*.*)
list(FILTER app_sources EXCLUDE REGEX ".*/src/host/.*")

idf_component_register(SRCS ${app_sources})
