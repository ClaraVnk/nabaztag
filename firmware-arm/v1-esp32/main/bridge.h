/*
 * bridge.h -- the v1's Wi-Fi bridge on an ESP32-C3: what its files share.
 */
#ifndef BRIDGE_H
#define BRIDGE_H

#include <stdbool.h>
#include <stdint.h>
#include "link.h"

#define BRIDGE_VERSION  "0.1.0"

/* The two wires to the rabbit's J3 (README.md): not the chip's own UART0
 * pins, where the ROM prints at every start. */
#define PIN_TO_PIC      6               /* our TX, J3 pin 3 (the PIC's RC7/RX1) */
#define PIN_FROM_PIC    7               /* our RX, J3 pin 4 (the PIC's RC6/TX1) */
#define LINK_BAUD       115200

struct settings {
  char    ssid[33], pass[65];
  uint8_t sn[6];                        /* the rabbit's serial number: ours, or the old card's */
  bool    tls;                          /* every connection in TLS, port 80 becoming 443 */
};
extern struct settings settings;

/* wifi.c */
void wifi_start(void);
int  wifi_state(void);                  /* WIFI_* */
int  wifi_rssi(void);
bool wifi_setup_open(void);
void wifi_setup(void);                  /* open the set-up access point */
void wifi_save(void);                   /* the settings to NVS, then a restart */
void wifi_tick(void);

/* conn.c: the one connection */
void conn_start(void);
void conn_open(int tls, uint16_t port, const char *host);
int  conn_write(const uint8_t *p, unsigned n);
int  conn_read(uint8_t *p, unsigned max, unsigned *n);
void conn_close(void);

/* portal.c */
void portal_start(void);
void portal_log(uint8_t c);             /* a byte of the PIC's log */

/* main.c */
extern struct link pic_link;

#endif
