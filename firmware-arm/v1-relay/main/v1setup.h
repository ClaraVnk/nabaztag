/* A Nabaztag v1 set up by the relay itself, on the rabbit's own page: its
 * network (the relay's cell, open, DHCP) and its server. Pure logic over
 * ibss.h; what is asked and in what order is ../../v1-setup/v1-setup.sh's,
 * which did it from a Raspberry Pi (Lazare, 2026-11-24).
 *
 * Nothing is written before the cell and the page have both said they are
 * a Nabaztag's: an open ad hoc cell named after its sender's MAC, whose
 * 192.168.0.1 is that sender, whose page is Violet's and shows that MAC as
 * its serial. Then: read, write without starting, read back, and only
 * then "Update and start".
 */
#ifndef V1SETUP_H
#define V1SETUP_H

#include "ibss.h"

typedef struct {
    char     cell[33];          /* the network the rabbit is to join: the relay's, open */
    char     host[64];          /* its server */
    uint16_t port;
    uint32_t find_ms;           /* how long to look for the rabbit's cell */
} v1setup_ask_t;

typedef enum {
    V1SETUP_DONE,               /* "Starting...": the rabbit restarts on the cell */
    V1SETUP_NO_CELL,            /* no rabbit in setup mode heard */
    V1SETUP_NO_PAGE,            /* its cell, but no page came */
    V1SETUP_NOT_A_RABBIT,       /* a page that is not Violet's: nothing written */
    V1SETUP_NOT_TAKEN,          /* written, read back different */
    V1SETUP_NO_START,           /* saved and read back, but it did not start */
    V1SETUP_STOPPED,
} v1setup_end_t;

/* What the rabbit's page says. */
typedef struct {
    char fw[8];                 /* "1.4b", "2.0b" */
    char server[80];            /* host:port */
    char ssid[33];
    bool dhcp, wep;
    bool selects;               /* 2.0b: yes/no are lists (1, 2), not checkboxes */
} v1setup_page_t;

typedef struct {
    v1setup_end_t  end;
    uint8_t        rabbit[6];
    char           rabbit_cell[33];
    int            channel;
    int8_t         rssi;
    v1setup_page_t before;
    bool           wrote;       /* something was sent that changes the rabbit */
    uint32_t       ms;
    uint32_t       tx_frames, tx_refused, rx_frames, rx_retries, rx_dups, rx_bad_sum, tcp_resent;
} v1setup_report_t;

/* Violet's page out of an HTTP answer, for the rabbit whose MAC is mac:
 * false when it is anything else. */
bool v1setup_page(const char *http, const uint8_t mac[6], v1setup_page_t *pg);

v1setup_end_t v1setup_run(const ibss_port_t *p, const uint8_t me[6],
                          const v1setup_ask_t *ask, v1setup_report_t *r);
const char *v1setup_end_name(v1setup_end_t e);

#endif
