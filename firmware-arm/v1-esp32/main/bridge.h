/*
 * bridge.h -- the v1's Wi-Fi bridge on an ESP32-C3: what its files share.
 */
#ifndef BRIDGE_H
#define BRIDGE_H

#include <stdbool.h>
#include <stdint.h>
#include "link.h"

/* A proof's build names another (CMakeLists.txt, PROOF_VERSION): an update
 * is only seen to take when the version that runs after it is another. */
#ifndef BRIDGE_VERSION
#define BRIDGE_VERSION  "0.4.0"
#endif

/* The two wires to the rabbit's J3 (README.md): not the chip's own UART0
 * pins, where the ROM prints at every start. */
/* The server when the owner names none: the Terrier. The proofs' builds
 * keep the PIC's own (its build names the warren). */
#ifdef KX_PROOF
#define DEFAULT_SERVER  ""
#else
#define DEFAULT_SERVER  "terrier.cyberloutre.fr"
#endif
#define PIN_TO_PIC      6               /* our TX, J3 pin 3 (the PIC's RC7/RX1) */
#define PIN_FROM_PIC    7               /* our RX, J3 pin 4 (the PIC's RC6/TX1) */
#define LINK_BAUD       115200

struct settings {
  char    ssid[33], pass[65];
  uint8_t sn[6];                        /* the rabbit's serial number: ours, or the old card's */
  bool    tls;                          /* every connection in TLS, port 80 becoming 443 */
  char    server[48];                   /* the rabbit's server, told to the PIC ('N'); DEFAULT_SERVER unless set */
  char    ip[16], mask[16], gw[16], dns[16];    /* a fixed address; ip empty: DHCP */
  char    proxy[48];                    /* an HTTP proxy for what is not the Terrier's (conn.c); empty: none */
  uint16_t proxy_port;
};
extern struct settings settings;

/* settings.c: the page's settings in NVS */
struct esp_netif_obj;
void settings_load(const uint8_t sn[6], bool tls);      /* what a bridge never set up has */
void settings_save(void);
bool settings_static(struct esp_netif_obj *nif);        /* the fixed address, if one is set */
bool settings_ip(const char *s);                        /* a dotted IPv4 address */

/* wifi.c (proof_net.c in QEMU) */
/* A network the scan heard, for the page's list. */
enum { SEC_OPEN, SEC_WEP, SEC_WPA, SEC_WPA2, SEC_WPA2_WPA3, SEC_WPA3, SEC_OTHER };
struct wifi_net { char ssid[33]; int8_t rssi; uint8_t sec; };
void wifi_start(void);
int  wifi_state(void);                  /* WIFI_* */
int  wifi_rssi(void);
int  wifi_channel(void);                /* 0 unknown */
unsigned wifi_drops(void);              /* the times the network was lost since the start */
bool wifi_setup_open(void);
void wifi_setup(void);                  /* open the set-up access point: the PIC's 'P', the head button */
/* The rabbit's head button asked for the access point that is open (the
 * PIC's 'P'), as opposed to the bridge opening it for want of a network:
 * what the page asks before it changes the server or the proxy. */
bool wifi_setup_by_button(void);
int  wifi_scan(struct wifi_net *out, int max);  /* the networks around, the strongest first */
void wifi_addr(char out[16]);           /* our address on the house's network, or "" */
void wifi_tick(void);

/* conn.c: the one connection */
void conn_start(void);
void conn_open(int tls, uint16_t port, const char *host);
int  conn_write(const uint8_t *p, unsigned n);
int  conn_read(uint8_t *p, unsigned max, unsigned *n);
void conn_close(void);
unsigned conn_failures(void);           /* connections that could not be made, since the start */

/* psk.c: a connection proved by the adoption key (kx.c), TLS 1.3 PSK */
struct psk_conn;
enum { PSK_REFUSED = 1, PSK_NETWORK };  /* why psk_open gave none: the key, or the network */
#define PSK_AGAIN       (-2)
#define PSK_PORT        5223            /* the Terrier's TLS port */
struct psk_conn *psk_open(const char *host, uint16_t port, const char *identity, const uint8_t psk[32], int *why);
int  psk_write(struct psk_conn *c, const uint8_t *p, unsigned n);
int  psk_read(struct psk_conn *c, uint8_t *p, unsigned max);
void psk_close(struct psk_conn *c);

/* portal.c */
void portal_start(void);
void portal_log(uint8_t c);             /* a byte of the PIC's log */

/* sig.c: the hybrid signature of the bridge's images (ota.c) */
#define SIG_DOMAIN      "nabaztag v1-bridge image 1\n"
#define SIG_MSG_MAX     64
#define SIG_ED_BYTES    64
#define SIG_ML_BYTES    3309
#define SIG_HEAD_BYTES  (8 + SIG_ED_BYTES + SIG_ML_BYTES)
#define SIG_STACK       (56 * 1024)
#define SIG_DOMAIN_PIC  "nabaztag v1-reborn image 1\n"    /* the PIC's images (upd.c), the same keys */
bool sig_check(const uint8_t digest[32], const uint8_t ed[SIG_ED_BYTES], const uint8_t ml[SIG_ML_BYTES]);
bool sig_check_as(const char *domain, const uint8_t digest[32], const uint8_t ed[SIG_ED_BYTES], const uint8_t ml[SIG_ML_BYTES]);

/* ota.c: NULL when taken, else why not (for the page) */
const char *ota_take(int (*rd)(void *ctx, char *buf, size_t n), void *ctx, int len);

/* upd.c: what the Terrier asks of the bridge itself, on its owner's click
 * (an update, a restart), and the PIC's image key handed to the Terrier */
void upd_start(void);
void upd_rung(void);                    /* push.c: the ring said the bridge has something to ask */
void upd_pickey(uint8_t board, const uint8_t key[32]);  /* link.c's 'K' */
void upd_tick(void);                    /* conn.c's task, between the PIC's connections */
bool upd_pic_local(const uint8_t *p, unsigned n);   /* conn.c: is this the PIC's request for its image? */
int upd_pic_read(uint8_t *p, unsigned max, unsigned *n);    /* its answer, from here; 1 at its end */
void upd_valid(void);                   /* main.c: this image ran its 30 s and is kept */
/* conn.c: a session on the adoption key to the Terrier the PIC named, for
 * the bridge's own questions (the key's state, upd.c); NULL when there is
 * none to be had now, or while the PIC's connection is open. */
struct psk_conn *conn_terrier(char host[LINK_PAYLOAD]);

/* push.c: the Terrier's ring, an MQTT session beside the PIC's polls */
void mdns_start(void);              /* "nabaztag-xxxx.local" on the house's network (mdns.c) */

void push_start(void);
void push_host(const char *host);       /* the Terrier's name, as the PIC opens */
int  push_flags(void);                  /* LINK_RUNG | LINK_LIVE, the ring cleared */
int  push_stage(void);                  /* for the page: PUSH_* */
enum { PUSH_LIVE, PUSH_NO_HOST, PUSH_WAITS_OWNER, PUSH_NOT_ASKED, PUSH_CONNECTING };

/* main.c */
extern struct link pic_link;

#endif
