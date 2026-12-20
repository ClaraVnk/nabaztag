# The v1 card's firmware for a Raspberry Pi Pico 2 W (build.sh).
cmake_minimum_required(VERSION 3.13)
set(PICO_BOARD pico2_w)
include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)
project(v1card C CXX ASM)
pico_sdk_init()

add_executable(v1card main.c ../card/card.c)
pico_generate_pio_header(v1card ${CMAKE_CURRENT_LIST_DIR}/bus.pio)
target_include_directories(v1card PRIVATE ../card)
# The bus side of card.c runs on core 1 from SRAM (card.h, CARD_FAST).
target_compile_definitions(v1card PRIVATE
    "CARD_FAST=__attribute__((section(\".time_critical.card\")))"
    PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS=0)
target_compile_options(v1card PRIVATE -Wall -Wextra -O2)
target_link_libraries(v1card pico_stdlib pico_multicore pico_cyw43_arch_none hardware_pio hardware_flash)
pico_enable_stdio_usb(v1card 1)
pico_enable_stdio_uart(v1card 0)
pico_add_extra_outputs(v1card)
