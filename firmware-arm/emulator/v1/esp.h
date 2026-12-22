/**
 * @file esp.h
 * @brief The Wi-Fi bridge on the v1's serial header, as the emulator has it (esp.c).
 */
#ifndef _ESP_H_
#define _ESP_H_

#include <stdint.h>

void esp_attach(const char *warren_host, uint16_t port80);
void esp_set(const char *what, double value);     /* "wifi-at", "latency", "lose", "corrupt", "garble", "down-at", "down-for", "ring-at", "old-s" */
void esp_kx_at(double at, int state, const char *colors);   /* --esp-kx-at SECONDS STATE COLOURS */
void esp_server_at(double at, const char *name);             /* --esp-server-at SECONDS NAME: what 'N' answers from then on */
void esp_server(const char *name);                           /* --esp-server NAME: what 'N' answers */
void esp_set_serial(const uint8_t sn[6]);
void esp_from_pic(uint8_t c);
void esp_report(void);
void esp_attach_tty(const char *path);   /* a real bridge (BENCH build) on a USB serial port */
void esp_tty_poll(void);

#endif /* _ESP_H_ */
