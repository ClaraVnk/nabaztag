idf_component_register(SRCS "relay.c" "guard.c" "dnsmsg.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp_wifi esp_netif nvs_flash esp_driver_gpio esp_driver_usb_serial_jtag esp_http_server lwip)
