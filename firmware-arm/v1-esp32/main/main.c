/*
 * main.c -- the v1's Wi-Fi bridge: the serial line to the PIC.
 *
 * The rabbit's PIC asks (link.c), this answers; nothing here may wait, the
 * PIC gives an answer 300 ms. Connections are made by another task
 * (conn.c), the pages by the HTTP server's (portal.c).
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#ifdef BENCH
#include "driver/usb_serial_jtag.h"
#endif
#include "esp_log.h"
#include "esp_ota_ops.h"
#include <stdio.h>
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "bridge.h"
#include "kx.h"

#define PORT UART_NUM_1

struct link pic_link;

static int  h_wifi(void) { return wifi_state(); }
static void h_serial(uint8_t sn[6]) { for(int i = 0; i < 6; i++) sn[i] = settings.sn[i]; }
static int  h_rssi(void) { return wifi_rssi(); }
/* What the bridge says of itself in 'S' (link.h, LINK_TEL): the PIC sends
 * it on to the Terrier with its poll, so the rabbit's page can say how its
 * Wi-Fi is doing without anybody opening the bridge's own page. */
static uint8_t sat(unsigned v) { return v > 255 ? 255 : (uint8_t)v; }
static void h_tel(uint8_t out[LINK_TEL])
{
  unsigned ver[3] = { 0, 0, 0 }, min = (unsigned)(esp_timer_get_time() / 60000000LL);
  sscanf(BRIDGE_VERSION, "%u.%u.%u", &ver[0], &ver[1], &ver[2]);
  if(min > 65535) min = 65535;
  out[0] = LINK_TEL_FORMAT;
  out[1] = sat(ver[0]); out[2] = sat(ver[1]); out[3] = sat(ver[2]);
  out[4] = sat((unsigned)wifi_channel());
  out[5] = sat(wifi_drops());
  out[6] = (uint8_t)(min >> 8); out[7] = (uint8_t)min;
  out[8] = (uint8_t)esp_reset_reason();
  out[9] = sat(pic_link.bad_crc);
  out[10] = sat(pic_link.repeats);
  out[11] = sat(conn_failures());
}
/* 'N': the server the owner set on the page (portal.c), for the PIC to use
 * in place of its own. */
static unsigned h_server(char *name, unsigned max)
{
  unsigned n = (unsigned)strlen(settings.server);
  if(n > max) return 0;
  memcpy(name, settings.server, n);
  return n;
}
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
  h_wifi, h_serial, h_rssi, conn_open, conn_write, conn_read, conn_close, wifi_setup, h_tx, portal_log,
#ifdef BENCH
  NULL,                                 /* the bench's PIC talks to the bench's warren: no ring */
#else
  push_flags,
#endif
  kx_state,                             /* the adoption key: its state and colours, for the PIC's LEDs */
  h_tel,
  h_server,
  upd_pickey                            /* 'K': the PIC's image key, for the images this bridge checked (upd.c) */
};

#ifdef KX_PROOF
#include <stdio.h>
#endif
#ifdef OTA_PROOF
/* The proof's build (tools/bridge-sign-proof.sh, in QEMU, which has no
 * Wi-Fi): no network and no page; an image offered on UART1 (its length,
 * 4 bytes big-endian, then its bytes) goes through ota.c as the page's
 * would, and the console says what became of it. */
#include <stdio.h>
static int uart_rd(void *ctx, char *buf, size_t n)
{
  (void)ctx;
  return uart_read_bytes(PORT, buf, n, pdMS_TO_TICKS(100));
}

static void proof(void)
{
  uint8_t l[4];
  const char *why;
  printf("proof: running %s %s\n", PROOF_TAG, BRIDGE_VERSION);
  esp_ota_mark_app_valid_cancel_rollback();
  uart_driver_install(PORT, 4096, 0, 0, NULL, 0);
  if(uart_read_bytes(PORT, l, 4, pdMS_TO_TICKS(20000)) != 4) {
    printf("proof: nothing offered\n");
    for(;;) vTaskDelay(pdMS_TO_TICKS(1000));
  }
  why = ota_take(uart_rd, NULL, (int)((uint32_t)l[0] << 24 | (uint32_t)l[1] << 16 | l[2] << 8 | l[3]));
  printf("proof: %s\n", why ? why : "taken");
  fflush(stdout);
  /* No esp_restart here: QEMU's warm restart crashed the new image in
   * early start-up (2026-12-21), and the bootloader then rolled back to
   * this one. The proof cuts the power instead and starts QEMU cold. */
  for(;;) vTaskDelay(pdMS_TO_TICKS(1000));
}
#endif

/* Kept only if it is the image the bootloader is trying. Marked
 * unconditionally until 0.4.0, an image whose 30th second fell after it
 * had taken another one (the 3 s before the restart) marked that other one
 * good before it had ever run: nothing left for the bootloader to undo
 * (v1-bridge-update-proof.sh, "rolled-back", 2026-12-22: the proof's
 * build, which does not restart itself, always got there). */
static void keep_image(void)
{
  esp_ota_img_states_t st;
  if(esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY)
    esp_ota_mark_app_valid_cancel_rollback();
}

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
#ifdef OTA_PROOF
  proof();
#endif

  wifi_start();
  kx_load();
#ifdef KX_PROOF
  /* The proof's build (../emulator/tools/v1-reborn-kx-proof.sh): QEMU's
   * Ethernet for the Wi-Fi (proof_net.c), everything else as the rabbit's. */
  printf("proof: bridge %s, key %s\n", BRIDGE_VERSION, kx_have() ? "kept" : "none");
#endif
  upd_start();
  conn_start();
  portal_start();
#ifndef BENCH
  push_start();
  mdns_start();
#endif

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
    if(s == 30) { keep_image(); upd_valid(); }
    wifi_tick();
  }
}
