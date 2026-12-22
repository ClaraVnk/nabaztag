/* What the relay's light says, as plain C (no ESP-IDF): the state it is
 * in, the blinks for it, and the same in words for a board that has no
 * light (board.h: the XIAO) -- the `status` line on USB says them there.
 * test/panel_test.c holds these blinks against the lines relay.c had
 * before there were two boards.
 */
#ifndef PANEL_H
#define PANEL_H

#include <stdbool.h>

typedef enum {
    PANEL_NO_HOUSE,         /* fast blink: no house network */
    PANEL_NO_RABBIT,        /* slow blink: house joined, no rabbit */
    PANEL_RABBIT_HERE,      /* steady */
    PANEL_SETUP_CELL,       /* two quick blinks a second: the set-up cell is up */
    PANEL_SETTING_UP,       /* lit with a short wink: the rabbit is being set up */
} panel_state_t;

panel_state_t panel_state(bool house_up, bool rabbit_here, bool setup_cell, bool setting_up);
/* Lit or not at tick t (a tick is 100 ms). */
bool panel_lit(panel_state_t s, int t);
const char *panel_words(panel_state_t s);

#endif
