idf_component_register(SRCS "relay.c" "guard.c" "dnsmsg.c" "ibss.c" "v1setup.c" "page.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp_wifi esp_netif nvs_flash esp_driver_gpio esp_driver_usb_serial_jtag esp_http_server esp_ringbuf lwip)
