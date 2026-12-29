/* The relay's light on the host, for each board (test/run.sh builds this
 * twice: as is, the SuperMini; with -DBOARD_XIAO, the XIAO).
 *
 * The witness: `before()` is, word for word, what panel_task did in
 * relay.c when there was one board and its LED on GPIO8. Every state and
 * every tick of panel.c must light as it did. Then the board's pins, the
 * words a board with no light says instead, and the page's sentence about
 * the light, which a XIAO must not show.
 * -DPANEL_CONTROL breaks one blink on purpose: the test must then fail.
 */
#include "../main/board.h"
#include "../main/page.h"
#include "../main/panel.h"

#include <stdio.h>
#include <string.h>

static int fails, passes;

#define CHECK(cond, what) do { if (cond) { passes++; printf("PASS %s\n", what); } \
                               else { fails++; printf("FAIL %s\n", what); } } while (0)

/* relay.c before the boards (commit e7dd619), its variables as arguments. */
static bool before(bool s_sta_up, int stations, bool s_setup, int s_rabbit_run, int t)
{
    bool on;
    if (!s_sta_up)
        on = (t % 2) == 0;
    else if (stations)
        on = true;
    else
        on = (t % 10) == 0;
    /* Set-up cell: two quick blinks a second. */
    if (s_setup)
        on = (t % 10) == 0 || (t % 10) == 2;
    /* Setting the rabbit up: lit, with a short wink. */
    if (s_rabbit_run == 1)
        on = (t % 10) < 8;
#ifdef PANEL_CONTROL
    if (s_sta_up && !stations && !s_setup && s_rabbit_run != 1)
        on = (t % 10) == 1;                     /* the slow blink, a tick late */
#endif
    return on;
}

static char page[16384];

static void to_page(void *ctx, const char *text)
{
    (void)ctx;
    strncat(page, text, sizeof page - strlen(page) - 1);
}

int main(void)
{
    int differ = 0, seen = 0;
    for (int house = 0; house < 2; house++)
        for (int stations = 0; stations < 2; stations++)
            for (int setup = 0; setup < 2; setup++)
                for (int run = 0; run < 3; run++)
                    for (int t = 0; t < 200; t++) {
                        panel_state_t s = panel_state(house, stations, setup, run == 1);
                        seen |= 1 << s;
                        differ += panel_lit(s, t) != before(house, stations, setup, run, t);
                    }
    CHECK(differ == 0, "every state at every tick lights as relay.c did before the boards (4800 compared)");
    CHECK(seen == 0x1f, "and the five states were all met");

    const char *w[5];
    int same = 0;
    for (int i = 0; i < 5; i++) {
        w[i] = panel_words((panel_state_t)i);
        for (int j = 0; j < i; j++)
            same += !strcmp(w[i], w[j]);
    }
    CHECK(same == 0 && w[0][0] && w[4][0], "each state has its own words");

    page_view_t v = { "0.3.0", "terrier-ab12", "Box", "terrier.example.com", true, 1, false, false, { 0 }, 8, 0, 0, "",
                      false, BOARD_HAS_LIGHT };
    bool fr_light, en_light;
    page[0] = 0; page_main(to_page, NULL, true, &v);  fr_light = strstr(page, "La lumi") != NULL;
    page[0] = 0; page_main(to_page, NULL, false, &v); en_light = strstr(page, "relay's light") != NULL;

    CHECK(BOARD_BOOT_GPIO == 9 && BOARD_LED_LIT == 0, "BOOT on GPIO9, the light lit low");
#if defined(BOARD_XIAO)
    CHECK(!strcmp(BOARD_NAME, "xiao") && !BOARD_HAS_LIGHT, "xiao: no light of its own");
    CHECK(BOARD_LED_GPIO == 10, "xiao: the blinks on D10 (GPIO10), for an LED of one's own");
    CHECK(BOARD_LED_GPIO != 2 && BOARD_LED_GPIO != 8 && BOARD_LED_GPIO != 9,
          "xiao: no strapping pin driven (GPIO2, GPIO8, GPIO9)");
    CHECK(!fr_light && !en_light, "xiao: the page speaks of no light, in French or in English");
#else
    CHECK(!strcmp(BOARD_NAME, "supermini") && BOARD_HAS_LIGHT, "supermini: its own light");
    CHECK(BOARD_LED_GPIO == 8, "supermini: the light on GPIO8, as before");
    CHECK(fr_light && en_light, "supermini: the page speaks of the light, as before");
#endif
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("panel (%s): all %d passed\n", BOARD_NAME, passes);
    return 0;
}
