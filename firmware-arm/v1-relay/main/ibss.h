/* A station of an ad hoc (IBSS) cell, by hand, and one HTTP GET over it:
 * pure logic (no ESP-IDF), run on the host against Violet's own firmware
 * (firmware-arm/emulator/tools/v1-relay-setup-proof.sh), used by relay.c
 * on the ESP32-C3.
 *
 * Clara, 2026-12-22: "le but c'est que les gens n'utilisent que le C3". A
 * Nabaztag v1 is told its network on its own page, served on an ad hoc
 * cell (nabaztagXX, head held at power-on) that no phone or Mac joins, and
 * ESP-IDF has no IBSS mode. An IBSS needs no association: a data frame
 * with ToDS = FromDS = 0 and the cell's BSSID as address 3 is in. So the
 * relay listens in promiscuous mode and sends raw frames
 * (esp_wifi_80211_tx: non-QoS data frames pass its check when the station
 * is not connected; read in libnet80211.a of v5.4.1,
 * ieee80211_raw_frame_sanity_check).
 *
 * Above the frames, the least that asks a page: ARP, IPv4 and one TCP
 * connection at a time, written here rather than as a lwIP interface. The
 * same bytes then run on the host and on the C3, so the proof against the
 * rabbit's 2005 TCP is a proof of this code and not of Linux's; nothing of
 * the house's lwIP (routes, NAT, the guard's hook) sees 192.168.0.0/24,
 * which is also many a house's own network; and every step counts what it
 * sent, lost and repeated.
 */
#ifndef IBSS_H
#define IBSS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IBSS_FRAME_MAX 1600

/* The radio and the clock, from whoever runs this. */
typedef struct {
    void *ctx;
    uint32_t (*now_ms)(void *ctx);
    /* One 802.11 frame, no FCS. False: the radio refused it. */
    bool (*tx)(void *ctx, const uint8_t *frame, size_t len);
    /* Waits up to ms for a frame: its length, 0 when none came. */
    size_t (*rx)(void *ctx, uint8_t *frame, size_t max, uint32_t ms, int8_t *rssi);
    bool (*channel)(void *ctx, int channel);
    void (*note)(void *ctx, const char *line);      /* telemetry, one line */
    bool (*stopped)(void *ctx);                     /* asked to give up */
} ibss_port_t;

typedef struct {
    const ibss_port_t *p;
    uint32_t t0;
    uint8_t  me[6], peer[6], bssid[6];
    char     ssid[33];
    int      channel;
    int8_t   rssi;
    uint8_t  my_ip[4], peer_ip[4];
    bool     arp_ok;
    uint16_t ip_id, sport, seq;
    uint16_t last_seqctl;
    bool     have_seqctl;
    /* what the air did, for the report */
    uint32_t tx_frames, tx_refused, rx_frames, rx_retries, rx_dups, rx_bad_sum, tcp_resent;
} ibss_t;

/* A beacon or probe response of a Nabaztag v1 in setup mode: an open IBSS
 * (never an access point) named nabaztagXX, XX the last byte of the
 * sender's MAC, as its firmware names it. Fills ssid, bssid, sender and
 * the channel it says it is on (0: it does not say). */
bool ibss_rabbit_cell(const uint8_t *frame, size_t len, char ssid[33],
                      uint8_t bssid[6], uint8_t sender[6], int *channel);

void ibss_init(ibss_t *s, const ibss_port_t *p, const uint8_t me[6]);
void ibss_note(ibss_t *s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/* Listens for such a cell: channel 11 first (the firmware's), then all,
 * until budget_ms. Nothing is sent. */
bool ibss_find(ibss_t *s, uint32_t budget_ms);

/* A probe request to the rabbit alone: its answer says both ways work
 * before any page is asked. Its absence is noted, not fatal. */
bool ibss_hello(ibss_t *s);

/* Is the cell still there: a beacon of this rabbit's within ms. */
bool ibss_alive(ibss_t *s, uint32_t ms);

typedef enum {
    IBSS_HTTP_CLOSED,       /* the rabbit closed after its answer */
    IBSS_HTTP_QUIET,        /* an answer, then silence (it restarts) */
    IBSS_HTTP_NO_ARP,       /* nobody is 192.168.0.1 */
    IBSS_HTTP_ARP_OTHER,    /* someone else than the cell's rabbit is */
    IBSS_HTTP_NO_SYN_ACK,
    IBSS_HTTP_REFUSED,      /* reset */
    IBSS_HTTP_NO_ANSWER,    /* connected, no byte back */
    IBSS_HTTP_STOPPED,
} ibss_http_t;

/* GET path from 192.168.0.1, as 192.168.0.2: what came back (headers and
 * all, NUL-terminated, cut at max - 1) and how it ended. *got: its length. */
ibss_http_t ibss_http_get(ibss_t *s, const char *path, char *out, size_t max, size_t *got);
const char *ibss_http_name(ibss_http_t h);

#endif
