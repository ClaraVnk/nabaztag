/*
 * main.c -- the v1's Wi-Fi bridge: the serial line to the PIC.
 *
 * The rabbit's PIC asks (link.c), this answers; nothing here may wait, the
 * PIC gives an answer 300 ms. Connections are made by another task
 * (conn.c), the pages by the HTTP server's (portal.c).
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#ifdef BENCH
#include "driver/usb_serial_jtag.h"
#endif
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "bridge.h"

#define PORT UART_NUM_1

struct link pic_link;

static int  h_wifi(void) { return wifi_state(); }
static void h_serial(uint8_t sn[6]) { for(int i = 0; i < 6; i++) sn[i] = settings.sn[i]; }
static int  h_rssi(void) { return wifi_rssi(); }
#ifdef BENCH
/* The bench (README.md): the PIC is the emulator's, on the other end of
 * the USB port. */
static void h_tx(const uint8_t *p, unsigned n) { usb_serial_jtag_write_bytes(p, n, pdMS_TO_TICKS(50)); }
static int  line_read(uint8_t *p, unsigned n) { return usb_serial_jtag_read_bytes(p, n, 1); }
#else
static void h_tx(const uint8_t *p, unsigned n) { uart_write_bytes(PORT, p, n); }
static int  line_read(uint8_t *p, unsigned n) { return uart_read_bytes(PORT, p, n, 1); }
#endif

static const struct link_host host = {
  h_wifi, h_serial, h_rssi, conn_open, conn_write, conn_read, conn_close, wifi_setup, h_tx, portal_log
};

static void link_task(void *arg)
{
  uint8_t buf[128];
  (void)arg;
  for(;;) {
    int n = line_read(buf, sizeof(buf));
    if(n > 0) link_rx(&pic_link, buf, (unsigned)n, (uint32_t)(esp_timer_get_time() / 1000));
  }
}

void app_main(void)
{
  const uart_config_t cfg = {
    .baud_rate = LINK_BAUD, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
    .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
  };
  esp_err_t e = nvs_flash_init();
  if(e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) { nvs_flash_erase(); nvs_flash_init(); }

  wifi_start();
  conn_start();
  portal_start();

  link_init(&pic_link, &host);
#ifdef BENCH
  usb_serial_jtag_driver_config_t usb = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
  usb.rx_buffer_size = 1024; usb.tx_buffer_size = 1024;
  usb_serial_jtag_driver_install(&usb);
  (void)cfg;
#else
  uart_driver_install(PORT, 1024, 1024, 0, NULL, 0);
  uart_param_config(PORT, &cfg);
  uart_set_pin(PORT, PIN_TO_PIC, PIN_FROM_PIC, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
  /* a frame's bytes to the task as they come, not when 120 have gathered */
  uart_set_rx_full_threshold(PORT, 16);
  uart_set_rx_timeout(PORT, 2);
#endif
  xTaskCreate(link_task, "link", 4096, NULL, 10, NULL);

  /* An image that got this far and ran 30 s is kept; one that did not is
   * left for the bootloader to undo (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE). */
  for(int s = 0;; s++) {
    vTaskDelay(pdMS_TO_TICKS(1000));
    if(s == 30) esp_ota_mark_app_valid_cancel_rollback();
    wifi_tick();
  }
}
