/* The radio of the host tests: the v1 emulator's air (emulator/v1/air.c),
 * one UDP datagram a frame with the channel in its first byte. It can lose
 * and repeat frames both ways (a seed, so a run can be had again). */
#ifndef AIR_PORT_H
#define AIR_PORT_H

#include <arpa/inet.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "../main/ibss.h"

typedef struct {
    int sock, channel, lose_pct, dup_pct, quiet;
    struct sockaddr_in peer;
    unsigned rng, sent, lost, repeated, hops;
    uint8_t again[IBSS_FRAME_MAX];
    size_t again_len;
} air_t;

static unsigned air_rand(air_t *a) { a->rng = a->rng * 1103515245u + 12345u; return (a->rng >> 16) % 100; }

static uint32_t air_now(void *ctx)
{
    struct timespec t;
    (void)ctx;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

static bool air_tx(void *ctx, const uint8_t *f, size_t n)
{
    air_t *a = ctx;
    uint8_t d[IBSS_FRAME_MAX + 1];
    if (n > IBSS_FRAME_MAX)
        return false;
    a->sent++;
    if ((int)air_rand(a) < a->lose_pct) {
        a->lost++;
        return true;                    /* sent, and lost in the air */
    }
    d[0] = (uint8_t)a->channel;
    memcpy(d + 1, f, n);
    sendto(a->sock, d, n + 1, 0, (struct sockaddr *)&a->peer, sizeof a->peer);
    return true;
}

static size_t air_rx(void *ctx, uint8_t *f, size_t max, uint32_t ms, int8_t *rssi)
{
    air_t *a = ctx;
    uint8_t d[IBSS_FRAME_MAX + 1];
    uint32_t end = air_now(NULL) + ms;
    *rssi = -40;
    if (a->again_len) {                 /* the same frame a second time, retry bit set */
        size_t n = a->again_len;
        a->again_len = 0;
        memcpy(f, a->again, n);
        f[1] |= 0x08;
        return n;
    }
    for (;;) {
        int32_t left = (int32_t)(end - air_now(NULL));
        struct pollfd p = { .fd = a->sock, .events = POLLIN };
        if (left <= 0 || poll(&p, 1, left) <= 0)
            return 0;
        ssize_t n = recv(a->sock, d, sizeof d, 0);
        if (n < 2 || d[0] != a->channel || (size_t)n - 1 > max)
            continue;                   /* another channel: not heard */
        if ((d[1] & 0x0c) == 0x08 && (int)air_rand(a) < a->lose_pct) {
            a->lost++;
            continue;
        }
        memcpy(f, d + 1, (size_t)n - 1);
        if ((d[1] & 0x0c) == 0x08 && (int)air_rand(a) < a->dup_pct) {
            memcpy(a->again, f, (size_t)n - 1);
            a->again_len = (size_t)n - 1;
            a->repeated++;
        }
        return (size_t)n - 1;
    }
}

static bool air_channel(void *ctx, int ch)
{
    air_t *a = ctx;
    uint8_t d[IBSS_FRAME_MAX + 1];
    if (ch != a->channel)
        a->hops++;
    a->channel = ch;
    while (recv(a->sock, d, sizeof d, MSG_DONTWAIT) > 0)
        ;                               /* what was in the air on the old one */
    return true;
}

static void air_note(void *ctx, const char *l)
{
    air_t *a = ctx;
    if (!a->quiet)
        printf("%s\n", l);
    fflush(stdout);
}

static bool air_open(air_t *a, unsigned listen, unsigned peer, unsigned seed)
{
    struct sockaddr_in me = { .sin_family = AF_INET, .sin_port = htons((uint16_t)listen),
                              .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    memset(a, 0, sizeof *a);
    a->rng = seed;
    a->sock = socket(AF_INET, SOCK_DGRAM, 0);
    a->peer = me;
    a->peer.sin_port = htons((uint16_t)peer);
    return a->sock >= 0 && bind(a->sock, (struct sockaddr *)&me, sizeof me) == 0;
}

static const ibss_port_t AIR_PORT = { NULL, air_now, air_tx, air_rx, air_channel, air_note, NULL };

#endif
