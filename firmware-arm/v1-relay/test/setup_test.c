/* The gates of the rabbit's set-up on the host (main/ibss.c, v1setup.c):
 * what is taken for a Nabaztag v1 in setup mode and what is not, and that
 * nothing is ever sent to what is not. The pages are Violet's own, as its
 * firmware served them in the emulator (test/pages, 2026-12-22); the whole
 * exchange against that firmware is emulator/tools/v1-relay-setup-proof.sh.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../main/ibss.h"
#include "../main/v1setup.h"

static int fails;
#define CHECK(c, what) do { if (!(c)) { printf("FAIL %s (line %d)\n", what, __LINE__); fails++; } } while (0)

static const uint8_t RABBIT[6] = { 0x00, 0x19, 0xdb, 0x00, 0xbe, 0xef };

/* A beacon: who sends it, capability, SSID, channel. */
static size_t beacon(uint8_t *f, const uint8_t *sa, uint16_t cap, const char *ssid, int ch)
{
    size_t n = 24, l = strlen(ssid);
    memset(f, 0, 36);
    f[0] = 0x80;
    memset(f + 4, 0xff, 6);
    memcpy(f + 10, sa, 6);
    f[16] = 0x02; f[17] = 0x1b; f[18] = 0x2f; memcpy(f + 19, sa + 3, 3);
    n += 8;
    f[n++] = 100; f[n++] = 0;
    f[n++] = (uint8_t)cap; f[n++] = (uint8_t)(cap >> 8);
    f[n++] = 0; f[n++] = (uint8_t)l; memcpy(f + n, ssid, l); n += l;
    f[n++] = 3; f[n++] = 1; f[n++] = (uint8_t)ch;
    return n;
}

static void cells(void)
{
    uint8_t f[128], bssid[6], sa[6];
    char ssid[33];
    int ch;
    size_t n = beacon(f, RABBIT, 0x0002, "nabaztagEF", 11);
    CHECK(ibss_rabbit_cell(f, n, ssid, bssid, sa, &ch) && ch == 11 && !strcmp(ssid, "nabaztagEF")
          && !memcmp(sa, RABBIT, 6), "a v1 in setup mode is found");
    n = beacon(f, RABBIT, 0x0002, "nabaztagef", 11);
    CHECK(ibss_rabbit_cell(f, n, ssid, bssid, sa, &ch), "whatever the case of its name");
    n = beacon(f, RABBIT, 0x0001, "nabaztagEF", 11);
    CHECK(!ibss_rabbit_cell(f, n, ssid, bssid, sa, &ch), "an access point of that name is not a rabbit");
    n = beacon(f, RABBIT, 0x0003, "nabaztagEF", 11);
    CHECK(!ibss_rabbit_cell(f, n, ssid, bssid, sa, &ch), "nor one that says both");
    n = beacon(f, RABBIT, 0x0012, "nabaztagEF", 11);
    CHECK(!ibss_rabbit_cell(f, n, ssid, bssid, sa, &ch), "an encrypted ad hoc cell is not a rabbit");
    n = beacon(f, RABBIT, 0x0002, "nabaztagEE", 11);
    CHECK(!ibss_rabbit_cell(f, n, ssid, bssid, sa, &ch), "a name that is not its sender's MAC is not a rabbit");
    n = beacon(f, RABBIT, 0x0002, "nabaztag", 11);
    CHECK(!ibss_rabbit_cell(f, n, ssid, bssid, sa, &ch), "nor a shorter name");
    n = beacon(f, RABBIT, 0x0002, "nabaztagEF2", 11);
    CHECK(!ibss_rabbit_cell(f, n, ssid, bssid, sa, &ch), "nor a longer one");
    n = beacon(f, RABBIT, 0x0002, "printer-adhoc", 11);
    CHECK(!ibss_rabbit_cell(f, n, ssid, bssid, sa, &ch), "another ad hoc cell is not a rabbit");
    n = beacon(f, RABBIT, 0x0002, "nabaztagEF", 11);
    f[0] = 0x08;
    CHECK(!ibss_rabbit_cell(f, n, ssid, bssid, sa, &ch), "a data frame is not a beacon");
    for (size_t k = 0; k < n; k++)
        CHECK(!ibss_rabbit_cell(f, k, ssid, bssid, sa, &ch) || k >= 36, "a cut beacon is read within its length");
}

static char *slurp(const char *path)
{
    FILE *f = fopen(path, "rb");
    static char b[2][8192];
    static int k;
    char *o = b[k++ & 1];
    if (!f) { printf("FAIL cannot read %s\n", path); exit(1); }
    size_t n = fread(o, 1, 8191, f);
    o[n] = 0;
    fclose(f);
    return o;
}

static void pages(void)
{
    v1setup_page_t pg;
    static const uint8_t other[6] = { 0x00, 0x19, 0xdb, 0x00, 0xbe, 0xee };
    char *a = slurp("test/pages/violet-1.4b.http"), *b = slurp("test/pages/violet-2.0b.http");
    CHECK(v1setup_page(a, RABBIT, &pg) && !strcmp(pg.fw, "1.4b") && !strcmp(pg.server, "p.nabaztag.com:80")
          && !pg.ssid[0] && pg.dhcp && !pg.wep && !pg.selects, "Violet's 1.4b page is read");
    CHECK(v1setup_page(b, RABBIT, &pg) && !strcmp(pg.fw, "2.0b") && pg.dhcp && !pg.wep && pg.selects
          && strchr(pg.server, ':'), "Violet's 2.0b page is read");
    CHECK(!v1setup_page(a, other, &pg), "a page showing another serial is not this rabbit's");
    CHECK(!v1setup_page("HTTP/1.0 200 OK\r\n\r\n<html><title>Livebox</title><form action=\"b.htm\">"
                        "0019DB00BEEF name=k value=\"\" Server name : </td><td>x:80</html>", RABBIT, &pg),
          "a page without Violet's title is not a rabbit's");
    CHECK(!v1setup_page("HTTP/1.0 404 Not Found\r\n\r\n", RABBIT, &pg), "a 404 is not a rabbit's page");
    CHECK(!v1setup_page("", RABBIT, &pg), "nothing is not a rabbit's page");
    char cut[8192];
    for (size_t k = 0; k < strlen(a); k += 7) {      /* any cut of the page: read within it */
        memcpy(cut, a, k);
        cut[k] = 0;
        v1setup_page(cut, RABBIT, &pg);
    }
}

/* A radio that hears only what it is given, again and again, and counts
 * what it is asked to send. */
typedef struct { uint8_t f[128]; size_t n; uint32_t t; unsigned sent, beacons, arps; } fake_t;
static uint32_t f_now(void *c) { return ((fake_t *)c)->t; }
static bool f_tx(void *c, const uint8_t *f, size_t n)
{
    fake_t *k = c;
    k->sent++;
    if (n >= 24 && f[0] == 0x80 && !memcmp(f + 16, k->f + 16, 6))
        k->beacons++;
    if (n >= 32 && f[0] == 0x08 && !f[1] && f[30] == 0x08 && f[31] == 0x06)
        k->arps++;
    return true;
}
static size_t f_rx(void *c, uint8_t *f, size_t max, uint32_t ms, int8_t *rssi)
{
    fake_t *k = c;
    (void)max;
    k->t += ms;
    *rssi = -50;
    memcpy(f, k->f, k->n);
    return k->n;
}
static bool f_ch(void *c, int ch) { (void)c; (void)ch; return true; }
static void f_note(void *c, const char *l) { (void)c; (void)l; }

static void silence(void)
{
    static const ibss_port_t port = { NULL, f_now, f_tx, f_rx, f_ch, f_note, NULL };
    static const uint8_t me[6] = { 0x02, 1, 2, 3, 4, 5 };
    v1setup_ask_t ask = { "terrier-ab12", "terrier.cyberloutre.fr", 80, 20000 };
    v1setup_report_t r;
    fake_t k = { .n = 0 };
    ibss_port_t p = port;
    p.ctx = &k;
    CHECK(v1setup_run(&p, me, &ask, &r) == V1SETUP_NO_CELL && k.sent == 0 && !r.wrote,
          "no cell: it ends, and nothing was sent");
    k.n = beacon(k.f, RABBIT, 0x0001, "nabaztagEF", 11);
    k.t = 0; k.sent = 0;
    CHECK(v1setup_run(&p, me, &ask, &r) == V1SETUP_NO_CELL && k.sent == 0,
          "an access point named like a rabbit: nothing was sent to it");
    k.n = beacon(k.f, RABBIT, 0x0002, "nabaztagEE", 11);
    k.t = 0; k.sent = 0;
    CHECK(v1setup_run(&p, me, &ask, &r) == V1SETUP_NO_CELL && k.sent == 0,
          "an ad hoc cell not named after its MAC: nothing was sent to it");
    /* A cell that looks right and never answers: asked, never written. */
    k.n = beacon(k.f, RABBIT, 0x0002, "nabaztagEF", 11);
    k.t = 0; k.sent = 0;
    CHECK(v1setup_run(&p, me, &ask, &r) == V1SETUP_NO_PAGE && !r.wrote && k.sent > 0,
          "a rabbit's cell that does not answer: no page, nothing written");
    CHECK(k.arps == 30 && k.beacons == 18,
          "and it was asked who 192.168.0.1 is, ten times a try, the last six as a station that beacons");
}

int main(void)
{
    cells();
    pages();
    silence();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("set-up gates: all passed\n");
    return 0;
}
