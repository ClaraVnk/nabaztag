# A Nabaztag v1's Wi-Fi relay, on an ESP32-C3 (README.md). ./build.sh
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(v1-relay)
# The guard's hook in lwIP's ip4_input (main/relay_hooks.h).
idf_component_get_property(lwip lwip COMPONENT_LIB)
target_compile_definitions(${lwip} PRIVATE "-DESP_IDF_LWIP_HOOK_FILENAME=\"relay_hooks.h\"")
target_include_directories(${lwip} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/main")
