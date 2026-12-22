/* The relay's set-up of a rabbit, on the host, against Violet's own
 * firmware in the v1 emulator (its --air: emulator/v1/air.c). The code is
 * the relay's (main/ibss.c, main/v1setup.c); only the radio is a UDP
 * socket (air_port.h).
 *
 *   setup_air [--cell NAME] [--host NAME] [--port N] [--find SECONDS]
 *             [--lose PCT] [--repeat PCT] [--seed N] [--air LISTEN PEER]
 *
 * Exit 0 when the rabbit said "Starting", else 10 + the reason
 * (v1setup_end_t). Run by emulator/tools/v1-relay-setup-proof.sh.
 */
#define _GNU_SOURCE
#include "air_port.h"
#include "../main/v1setup.h"

int main(int argc, char **argv)
{
    static const uint8_t me[6] = { 0x02, 0xc3, 0x00, 0x00, 0xab, 0x12 };
    v1setup_ask_t ask = { "terrier-ab12", "terrier.cyberloutre.fr", 80, 30000 };
    unsigned listen = 47002, peer = 47001, seed = 1;
    int lose = 0, repeat = 0;
    v1setup_report_t r;
    air_t a;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--cell") && i + 1 < argc) snprintf(ask.cell, sizeof ask.cell, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--host") && i + 1 < argc) snprintf(ask.host, sizeof ask.host, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--port") && i + 1 < argc) ask.port = (uint16_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--find") && i + 1 < argc) ask.find_ms = (uint32_t)atoi(argv[++i]) * 1000;
        else if (!strcmp(argv[i], "--lose") && i + 1 < argc) lose = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--repeat") && i + 1 < argc) repeat = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = (unsigned)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--air") && i + 2 < argc) { listen = (unsigned)atoi(argv[i + 1]); peer = (unsigned)atoi(argv[i + 2]); i += 2; }
        else { fprintf(stderr, "unknown argument %s\n", argv[i]); return 2; }
    }
    if (!air_open(&a, listen, peer, seed)) {
        perror("air");
        return 2;
    }
    a.lose_pct = lose;
    a.dup_pct = repeat;
    ibss_port_t p = AIR_PORT;
    p.ctx = &a;
    v1setup_end_t e = v1setup_run(&p, me, &ask, &r);
    printf("air: %u frames sent, %u lost on purpose, %u repeated on purpose, %u channel changes\n",
           a.sent, a.lost, a.repeated, a.hops);
    printf("result: %s; rabbit %02x%02x%02x%02x%02x%02x, cell %s, firmware %s, was on \"%s\" with %s; wrote: %s\n",
           v1setup_end_name(e), r.rabbit[0], r.rabbit[1], r.rabbit[2], r.rabbit[3], r.rabbit[4], r.rabbit[5],
           r.rabbit_cell, r.before.fw, r.before.ssid, r.before.server, r.wrote ? "yes" : "no");
    return e == V1SETUP_DONE ? 0 : 10 + (int)e;
}
