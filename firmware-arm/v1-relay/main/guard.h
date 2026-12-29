/* What the relay lets through, as pure logic (no ESP-IDF): tested on the
 * host by test/guard_test.c, used by relay.c on the ESP32-C3.
 *
 * Clara, 2026-12-20: "better than MAC filtering (hello MAC spoofing)". An
 * open cell for a v1 can only be filtered on a MAC, and a MAC can be
 * copied. So the filter is not what protects the house: what a station on
 * the rabbit's cell can reach is. Whoever joins it, the rabbit or someone
 * wearing its MAC, reaches the Terrier on its own ports and nothing else:
 * no house LAN, no internet, no other name resolved. A copied MAC gets
 * what the internet already gets.
 */
#ifndef GUARD_H
#define GUARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GUARD_MAX_NAMES 4
#define GUARD_MAX_ADDRS 8
#define GUARD_NAME_LEN  64

typedef enum { GUARD_ACCEPT, GUARD_BIND, GUARD_REFUSE } guard_join_t;

typedef struct {
    uint8_t  bound[6];          /* the rabbit's MAC, once paired */
    bool     has_bound;
    bool     pairing;           /* the window in which the next station is bound */
    int      stations;          /* associated now (the AP takes one) */
    uint8_t  present[6];        /* the one associated now */
    uint32_t relay_ip;          /* the relay's address on the rabbit's cell */
    char     names[GUARD_MAX_NAMES][GUARD_NAME_LEN];
    int      n_names;
    uint32_t addrs[GUARD_MAX_ADDRS];   /* the names' addresses, as resolved */
    int      n_addrs;
    bool     setup;             /* the set-up cell (terrier-reglage-XXXX) is up instead */
    bool     v2;                /* the cell is WPA2, for a Nabaztag:tag: its XMPP ports too */
    uint32_t dropped;           /* packets refused, for the status line */
    uint32_t refused_joins;
} guard_t;

void guard_init(guard_t *g, uint32_t relay_ip);
bool guard_add_name(guard_t *g, const char *name);
bool guard_name_allowed(const guard_t *g, const char *name);
void guard_note_addr(guard_t *g, uint32_t addr);

/* A station asks to associate. One at a time; only the bound MAC once
 * paired; the first one while the pairing window is open is bound. */
guard_join_t guard_join(guard_t *g, const uint8_t mac[6]);
void guard_leave(guard_t *g, const uint8_t mac[6]);
void guard_unbind(guard_t *g);   /* the button: forget, open the window */
/* The relay set this rabbit up itself (v1setup.h): it is the one bound,
 * whoever was before, and the window is closed. */
void guard_bind(guard_t *g, const uint8_t mac[6]);

/* The set-up cell (Clara, 2026-12-21: "le hotspot", as the Karotz and the
 * tag have): while it is up, one station at a time, never bound, which
 * reaches the relay's page, DHCP and DNS and nothing else -- not even the
 * Terrier: the cell is open, so it must not be a way out. */
void guard_setup(guard_t *g, bool on);

/* The cell as an option (2026-12-23): WPA2 for a Nabaztag:tag (v2) behind a
 * mesh that drops it. A v2 keeps a session with the Terrier on XMPP, plain
 * (5222) or TLS (5223): those two ports open with it, to the Terrier's
 * addresses only. Off, the default, nothing changes for a v1. */
void guard_v2(guard_t *g, bool on);
/* What is taken for the WPA2 cell's key: 8 to 63 printable ASCII
 * characters, no space (the USB line and the form carry it whole). */
bool guard_key_ok(const char *key);

/* One IPv4 packet that arrived from the rabbit's cell: true to forward. */
bool guard_packet(guard_t *g, const uint8_t *ip, size_t len);

#endif
