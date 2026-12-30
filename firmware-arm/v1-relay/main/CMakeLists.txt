idf_component_register(SRCS "relay.c" "panel.c" "guard.c" "dnsmsg.c" "ibss.c" "v1setup.c" "page.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp_wifi esp_netif nvs_flash esp_driver_gpio esp_driver_usb_serial_jtag esp_http_server esp_ringbuf lwip)
# The board (board.h): -DRELAY_BOARD=xiao from build.sh, the SuperMini otherwise.
if(NOT DEFINED RELAY_BOARD OR RELAY_BOARD STREQUAL "supermini")
elseif(RELAY_BOARD STREQUAL "xiao")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BOARD_XIAO=1)
else()
    message(FATAL_ERROR "RELAY_BOARD=${RELAY_BOARD}: supermini or xiao")
endif()
