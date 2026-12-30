/* The relay's page, as text (no ESP-IDF): what relay.c sends from its
 * set-up cell, and what test/page_dump.c writes on the host to be looked
 * at before a C3 ever serves it. Dressed as the rabbits' own setup page
 * (../../pages/page_a.html; Clara, 2026-12-22: "visuellement ca doit se
 * ressembler"), in French or in English after the browser's language.
 */
#ifndef PAGE_H
#define PAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *version, *cell, *ssid, *host;
    bool house_up;
    int  addrs;                 /* the Terrier's addresses resolved */
    bool bound, here;           /* a rabbit is bound; it is on the cell now */
    uint8_t rabbit[6];
    int  tx_dbm;
    int  run;                   /* the rabbit's set-up: 0 never, 1 running, 2 ended */
    int  end;                   /* v1setup_end_t, when ended */
    const char *log;            /* its telemetry */
    bool cell_wpa2;             /* the rabbit's cell is WPA2: a Nabaztag:tag (v2), no v1 */
    bool light;                 /* the board has a light to speak of (board.h) */
} page_view_t;

typedef void (*page_out_t)(void *ctx, const char *text);

enum { PAGE_SAVED, PAGE_SAVED_JOINING, PAGE_SAVED_RESTART, PAGE_RABBIT_STARTED, PAGE_RABBIT_BUSY, PAGE_BAD_KEY };

void page_main(page_out_t out, void *ctx, bool fr, const page_view_t *v);
/* The answer to a form: one card, and a way back. */
void page_note(page_out_t out, void *ctx, bool fr, int what);
/* What /state says: the set-up's state in a sentence, a line, then the log. */
void page_state(page_out_t out, void *ctx, bool fr, const page_view_t *v);

#endif
