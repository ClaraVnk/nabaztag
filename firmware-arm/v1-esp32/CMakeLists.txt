# The v1's Wi-Fi bridge (README.md). Built in the container:
#   ./build.sh
#   ./build.sh --bench HOST:PORT   the bench image (README.md, "On the bench")
cmake_minimum_required(VERSION 3.16)
# BENCH: the line on the USB port instead of GPIO6/7, every connection to
# HOST:PORT (the bench's warren), the console off (it shares the port).
if(BENCH_HOST)
  set(SDKCONFIG_DEFAULTS "sdkconfig.defaults;sdkconfig.bench")
  add_compile_definitions(BENCH=1 BENCH_HOST="${BENCH_HOST}" BENCH_PORT=${BENCH_PORT})
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(v1-bridge)
