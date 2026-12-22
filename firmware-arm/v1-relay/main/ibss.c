/* An ad hoc station by hand and one HTTP GET over it (ibss.h). */
#include "ibss.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define ETH_ARP 0x0806
#define ETH_IP  0x0800
static const uint8_t RABBIT_IP[4] = { 192, 168, 0, 1 }, OUR_IP[4] = { 192, 168, 0, 2 };

static const uint8_t ALL[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

static uint32_t sum(const uint8_t *p, size_t n, uint32_t s)
{
    for (size_t i = 0; i + 1 < n; i += 2)
        s += (uint32_t)(p[i] << 8 | p[i + 1]);
    if (n & 1)
        s += (uint32_t)(p[n - 1] << 8);
    return s;
}

static uint16_t fold(uint32_t s)
{
    while (s >> 16)
        s = (s & 0xffff) + (s >> 16);
    return (uint16_t)~s;
}

static uint32_t now(ibss_t *s) { return s->p->now_ms(s->p->ctx); }
static bool stopped(ibss_t *s) { return s->p->stopped && s->p->stopped(s->p->ctx); }

void ibss_note(ibss_t *s, const char *fmt, ...)
{
    char l[200];
    va_list ap;
    int n = snprintf(l, sizeof l, "+%lu ms  ", (unsigned long)(now(s) - s->t0));
    va_start(ap, fmt);
    vsnprintf(l + n, sizeof l - (size_t)n, fmt, ap);
    va_end(ap);
    if (s->p->note)
        s->p->note(s->p->ctx, l);
}

void ibss_init(ibss_t *s, const ibss_port_t *p, const uint8_t me[6])
{
    memset(s, 0, sizeof *s);
    s->p = p;
    s->t0 = p->now_ms(p->ctx);
    memcpy(s->me, me, 6);
    memcpy(s->my_ip, OUR_IP, 4);
    memcpy(s->peer_ip, RABBIT_IP, 4);
    /* Ports and sequence numbers that differ from one start to the next. */
    s->sport = (uint16_t)(49152 + ((s->t0 ^ (uint32_t)(me[5] << 3)) & 0x1fff));
    s->ip_id = (uint16_t)(s->t0 * 7919u);
}

/* --- the cell ------------------------------------------------------------- */

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c |= 0x20;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

bool ibss_rabbit_cell(const uint8_t *f, size_t n, char ssid[33], uint8_t bssid[6],
                      uint8_t sender[6], int *channel)
{
    static const char name[] = "nabaztag";
    const uint8_t *id = NULL;
    if (n < 36 || (f[0] != 0x80 && f[0] != 0x50))
        return false;                               /* beacon, probe response */
    uint16_t cap = (uint16_t)(f[34] | f[35] << 8);
    if ((cap & 0x0003) != 0x0002 || (cap & 0x0010))
        return false;                               /* an IBSS, never an AP; open */
    *channel = 0;
    for (size_t i = 36; i + 2 <= n && i + 2 + f[i + 1] <= n; i += 2u + f[i + 1]) {
        if (f[i] == 0 && !id)
            id = f + i;
        else if (f[i] == 3 && f[i + 1] == 1)
            *channel = f[i + 2];
    }
    if (!id || id[1] != 10)
        return false;
    for (int i = 0; i < 8; i++)
        if ((id[2 + i] | 0x20) != name[i])
            return false;
    int h = hexval((char)id[10]), l = hexval((char)id[11]);
    if (h < 0 || l < 0 || (h << 4 | l) != f[15])
        return false;                               /* not named after its own MAC */
    if ((f[10] & 1) || (f[16] & 1))
        return false;
    memcpy(ssid, id + 2, 10);
    ssid[10] = 0;
    memcpy(sender, f + 10, 6);
    memcpy(bssid, f + 16, 6);
    return true;
}

static size_t rx(ibss_t *s, uint8_t *f, uint32_t ms, int8_t *rssi)
{
    int8_t r = 0;
    size_t n = s->p->rx(s->p->ctx, f, IBSS_FRAME_MAX, ms, &r);
    if (rssi)
        *rssi = r;
    return n;
}

bool ibss_find(ibss_t *s, uint32_t budget_ms)
{
    static uint8_t f[IBSS_FRAME_MAX];
    uint32_t start = now(s);
    int round = 0, heard = 0, refused = 0;
    for (;;) {
        /* Violet's firmware sets its cell on channel 11; the others are
         * for a card that would have moved it. */
        for (int k = 0; k <= 13; k++) {
            int ch = k == 0 ? 11 : k;
            uint32_t dwell = k == 0 ? 2500 : 350, t = now(s);
            if (k == 11)
                continue;
            if (!s->p->channel(s->p->ctx, ch)) {
                if (!refused++)
                    ibss_note(s, "find: the radio refused channel %d", ch);
                if (k)
                    continue;
                /* Not even 11: listen where the radio is, the budget runs. */
            }
            while (now(s) - t < dwell) {
                int8_t rssi;
                int said;
                size_t n = rx(s, f, 100, &rssi);
                if (stopped(s) || now(s) - start >= budget_ms)
                    goto out;
                if (!n)
                    continue;
                heard++;
                if (!ibss_rabbit_cell(f, n, s->ssid, s->bssid, s->peer, &said))
                    continue;
                if (said && said != ch) {
                    /* Heard from the channel next door: go where it is. */
                    if (said < 1 || said > 13 || !s->p->channel(s->p->ctx, said))
                        continue;
                    ch = said;
                }
                s->channel = ch;
                s->rssi = rssi;
                ibss_note(s, "find: cell %s on channel %d, rabbit ..%02x%02x, %d dBm, after %d round%s",
                          s->ssid, ch, s->peer[4], s->peer[5], rssi, round + 1, round ? "s" : "");
                return true;
            }
        }
        round++;
    }
out:
    ibss_note(s, "find: no Nabaztag cell in %lu s (%d ad hoc beacons heard, none a rabbit's; %d channel changes refused)",
              (unsigned long)((now(s) - start) / 1000), heard, refused);
    return false;
}

/* --- frames --------------------------------------------------------------- */

static size_t head(ibss_t *s, uint8_t *f, uint8_t fc0, const uint8_t *dst)
{
    memset(f, 0, 24);
    f[0] = fc0;
#ifdef IBSS_CONTROL_TODS
    f[1] = 0x01;        /* the control: a station's frame to an access point */
#endif
    memcpy(f + 4, dst, 6);
    memcpy(f + 10, s->me, 6);
    memcpy(f + 16, s->bssid, 6);
    /* The radio writes the sequence number (en_sys_seq); this one is for a
     * radio that does not. */
    f[22] = (uint8_t)(s->seq << 4);
    f[23] = (uint8_t)(s->seq >> 4);
    s->seq = (s->seq + 1) & 0xfff;
    return 24;
}

static bool send(ibss_t *s, const uint8_t *f, size_t n)
{
    s->tx_frames++;
    if (s->p->tx(s->p->ctx, f, n))
        return true;
    s->tx_refused++;
    return false;
}

/* LLC/SNAP and the payload, to dst. */
static bool send_data(ibss_t *s, const uint8_t *dst, uint16_t type, const uint8_t *pay, size_t n)
{
    uint8_t f[24 + 8 + 600];
    if (n > 600)
        return false;
    size_t h = head(s, f, 0x08, dst);
    static const uint8_t snap[6] = { 0xaa, 0xaa, 0x03, 0, 0, 0 };
    memcpy(f + h, snap, 6);
    put16(f + h + 6, type);
    memcpy(f + h + 8, pay, n);
    return send(s, f, h + 8 + n);
}

bool ibss_hello(ibss_t *s)
{
    static uint8_t f[IBSS_FRAME_MAX];
    uint8_t q[64];
    size_t n = head(s, q, 0x40, s->peer), l = strlen(s->ssid);
    uint32_t t = now(s);
    q[n++] = 0; q[n++] = (uint8_t)l; memcpy(q + n, s->ssid, l); n += l;
    q[n++] = 1; q[n++] = 4; q[n++] = 0x82; q[n++] = 0x84; q[n++] = 0x8b; q[n++] = 0x96;
    for (int i = 0; i < 3; i++) {
        send(s, q, n);
        uint32_t t1 = now(s);
        while (now(s) - t1 < 300) {
            size_t m = rx(s, f, 50, NULL);
            if (m >= 24 && f[0] == 0x50 && !memcmp(f + 4, s->me, 6) && !memcmp(f + 10, s->peer, 6)) {
                ibss_note(s, "hello: the rabbit answered a probe in %lu ms (try %d): it hears the relay",
                          (unsigned long)(now(s) - t), i + 1);
                return true;
            }
        }
    }
    ibss_note(s, "hello: no probe response in %lu ms (not fatal: asking the page anyway)",
              (unsigned long)(now(s) - t));
    return false;
}

/* A beacon of the cell from this station, as one that has joined sends
 * (timestamp 0: older than the rabbit's, so its clock stays the cell's). */
static void announce(ibss_t *s)
{
    uint8_t b[96];
    size_t n = head(s, b, 0x80, ALL), l = strlen(s->ssid);
    memset(b + n, 0, 8); n += 8;
    b[n++] = 100; b[n++] = 0;
    b[n++] = 0x02; b[n++] = 0x00;
    b[n++] = 0; b[n++] = (uint8_t)l; memcpy(b + n, s->ssid, l); n += l;
    b[n++] = 1; b[n++] = 4; b[n++] = 0x82; b[n++] = 0x84; b[n++] = 0x8b; b[n++] = 0x96;
    b[n++] = 3; b[n++] = 1; b[n++] = (uint8_t)s->channel;
    b[n++] = 6; b[n++] = 2; b[n++] = 0; b[n++] = 0;
    send(s, b, n);
}

bool ibss_alive(ibss_t *s, uint32_t ms)
{
    static uint8_t f[IBSS_FRAME_MAX];
    uint32_t t = now(s);
    while (now(s) - t < ms && !stopped(s)) {
        size_t n = rx(s, f, 50, NULL);
        if (n >= 24 && f[0] == 0x80 && !memcmp(f + 10, s->peer, 6) && !memcmp(f + 16, s->bssid, 6))
            return true;
    }
    return false;
}

/* --- ARP, IPv4, one TCP connection ---------------------------------------- */

typedef struct {
    int      state;             /* 0 SYN sent, 1 open, 2 closed by the rabbit, 3 reset */
    uint16_t sport;
    uint32_t iss, snd_una, snd_nxt, rcv_nxt;
    const char *req;
    size_t   req_len;
    char    *out;
    size_t   max, got;
    uint32_t last_rx;
    bool     fin_sent;
} conn_t;

static void arp_send(ibss_t *s, bool reply, const uint8_t *to)
{
    uint8_t a[28] = { 0, 1, 8, 0, 6, 4, 0, (uint8_t)(reply ? 2 : 1) };
    memcpy(a + 8, s->me, 6);
    memcpy(a + 14, s->my_ip, 4);
    if (reply)
        memcpy(a + 18, to, 6);
    memcpy(a + 24, s->peer_ip, 4);
    send_data(s, reply ? to : ALL, ETH_ARP, a, sizeof a);
}

static void tcp_send(ibss_t *s, conn_t *c, uint8_t flags, uint32_t seq, const void *data, size_t n)
{
    uint8_t p[20 + 24 + 520];
    bool syn = flags & 0x02;
    size_t th = syn ? 24 : 20;
    if (n > 520)
        return;
    memset(p, 0, 20 + th);
    p[0] = 0x45;
    put16(p + 2, (uint16_t)(20 + th + n));
    put16(p + 4, s->ip_id++);
    p[6] = 0x40;                                    /* do not fragment */
    p[8] = 64;
    p[9] = 6;
    memcpy(p + 12, s->my_ip, 4);
    memcpy(p + 16, s->peer_ip, 4);
    put16(p + 10, fold(sum(p, 20, 0)));
    uint8_t *t = p + 20;
    put16(t, c->sport);
    put16(t + 2, 80);
    put32(t + 4, seq);
    put32(t + 8, c->rcv_nxt);
    t[12] = (uint8_t)(th / 4 << 4);
    t[13] = flags;
    put16(t + 14, 2920);                            /* two segments at a time is plenty */
    if (syn) {
        t[20] = 2; t[21] = 4; put16(t + 22, 1460);
    }
    if (n)
        memcpy(t + th, data, n);
    put16(t + 16, fold(sum(t, th + n, sum(p + 12, 8, 0) + 6 + (uint32_t)(th + n))));
    send_data(s, s->peer, ETH_IP, p, 20 + th + n);
}

static void tcp_request(ibss_t *s, conn_t *c)
{
    tcp_send(s, c, 0x18, c->iss + 1, c->req, c->req_len);       /* PSH ACK */
}

static void tcp_in(ibss_t *s, conn_t *c, const uint8_t *ip, size_t ihl, size_t total)
{
    const uint8_t *t = ip + ihl;
    size_t tl = total - ihl;
    if (tl < 20 || be16(t + 2) != c->sport || be16(t) != 80)
        return;
    if (fold(sum(t, tl, sum(ip + 12, 8, 0) + 6 + (uint32_t)tl)) != 0) {
        s->rx_bad_sum++;
        return;
    }
    size_t th = (size_t)(t[12] >> 4) * 4;
    if (th < 20 || th > tl)
        return;
    uint8_t fl = t[13];
    uint32_t seq = be32(t + 4), ack = be32(t + 8);
    const uint8_t *d = t + th;
    size_t n = tl - th;
    c->last_rx = now(s);
    if (fl & 0x04) {                                /* RST */
        if (c->state < 2)
            c->state = 3;
        return;
    }
    if (c->state == 0) {
        if ((fl & 0x12) != 0x12 || ack != c->iss + 1)
            return;
        c->rcv_nxt = seq + 1;
        c->snd_una = c->iss + 1;
        c->snd_nxt = c->iss + 1 + (uint32_t)c->req_len;
        c->state = 1;
        tcp_request(s, c);
        return;
    }
    if (fl & 0x02) {                                /* its SYN ACK again: ours was lost */
        if (c->state == 1 && seq + 1 == c->rcv_nxt) {
            s->tcp_resent++;
            tcp_request(s, c);
        }
        return;
    }
    if ((fl & 0x10) && (int32_t)(ack - c->snd_una) > 0 && (int32_t)(ack - c->snd_nxt) <= 0)
        c->snd_una = ack;
    if (c->state != 1)
        goto ack_it;                                /* closed already: say so again */
    int32_t skip = (int32_t)(c->rcv_nxt - seq);     /* bytes of it already taken */
    if (skip < 0 || (size_t)skip > n) {
        if (n || (fl & 0x01))
            goto ack_it;                            /* a hole before it, or all old */
        return;
    }
    d += skip;
    n -= (size_t)skip;
    if (n) {
        size_t room = c->max - 1 - c->got, k = n < room ? n : room;
        memcpy(c->out + c->got, d, k);
        c->got += k;
        c->out[c->got] = 0;
        c->rcv_nxt += (uint32_t)n;
    }
    if (fl & 0x01) {
        c->rcv_nxt++;
        c->state = 2;
    } else if (!n) {
        return;                                     /* a bare ACK */
    }
ack_it:
    if (c->state == 2 && !c->fin_sent) {
        c->fin_sent = true;
        tcp_send(s, c, 0x11, c->snd_nxt, NULL, 0);  /* FIN ACK */
        c->snd_nxt++;
    } else {
        tcp_send(s, c, 0x10, c->snd_nxt, NULL, 0);
    }
}

/* One frame, if one comes within ms: ARP answered, TCP given to c. */
static void pump(ibss_t *s, conn_t *c, uint32_t ms)
{
    static uint8_t f[IBSS_FRAME_MAX];
    size_t n = rx(s, f, ms, NULL);
    if (n < 24 + 8 || f[0] != 0x08 || (f[1] & 0x43))
        return;                                     /* plain data, IBSS, in clear */
    if (memcmp(f + 16, s->bssid, 6) || memcmp(f + 10, s->peer, 6))
        return;                                     /* this cell's rabbit only */
    bool mine = !memcmp(f + 4, s->me, 6);
    if (!mine && !(f[4] & 1))
        return;
    s->rx_frames++;
    uint16_t sc = (uint16_t)(f[22] | f[23] << 8);
    if (f[1] & 0x08) {
        s->rx_retries++;
        if (s->have_seqctl && sc == s->last_seqctl) {
            s->rx_dups++;
            return;                                 /* the same frame again */
        }
    }
    s->last_seqctl = sc;
    s->have_seqctl = true;
    const uint8_t *l = f + 24;
    if (l[0] != 0xaa || l[1] != 0xaa || l[2] != 0x03)
        return;
    uint16_t type = be16(l + 6);
    const uint8_t *p = l + 8;
    n -= 32;
    if (type == ETH_ARP && n >= 28 && be16(p + 6) <= 2) {
        if (memcmp(p + 14, s->peer_ip, 4))
            return;
        if (memcmp(p + 8, s->peer, 6)) {
            s->arp_ok = false;
            return;
        }
        if (be16(p + 6) == 2 && mine)
            s->arp_ok = true;
        else if (be16(p + 6) == 1 && !memcmp(p + 24, s->my_ip, 4))
            arp_send(s, true, s->peer);
        return;
    }
    if (type != ETH_IP || n < 20 || (p[0] >> 4) != 4 || !mine || !c)
        return;
    size_t ihl = (size_t)(p[0] & 15) * 4, total = be16(p + 2);
    if (ihl < 20 || total < ihl || total > n || p[9] != 6 || (be16(p + 6) & 0x3fff))
        return;                                     /* TCP, whole */
    if (memcmp(p + 12, s->peer_ip, 4) || memcmp(p + 16, s->my_ip, 4))
        return;
    if (fold(sum(p, ihl, 0)) != 0) {
        s->rx_bad_sum++;
        return;
    }
    tcp_in(s, c, p, ihl, total);
}

const char *ibss_http_name(ibss_http_t h)
{
    static const char *const n[] = {
        "answered and closed", "answered, then silence", "no ARP answer for 192.168.0.1",
        "192.168.0.1 is not the cell's rabbit", "no SYN ACK", "connection refused",
        "connected, no answer", "stopped",
    };
    return n[h];
}

ibss_http_t ibss_http_get(ibss_t *s, const char *path, char *out, size_t max, size_t *got)
{
    char req[400];
    conn_t c = { 0 };
    uint32_t t0 = now(s), t;
    uint32_t resent0 = s->tcp_resent;
    int tries;
    out[0] = 0;
    *got = 0;
    int rl = snprintf(req, sizeof req, "GET %s HTTP/1.0\r\nHost: 192.168.0.1\r\n\r\n", path);
    if (rl <= 0 || (size_t)rl >= sizeof req)
        return IBSS_HTTP_NO_ANSWER;

    /* Who is 192.168.0.1: the cell's own rabbit, or nothing is said to it. */
    for (tries = 0; !s->arp_ok && tries < 10 && !stopped(s); tries++) {
        /* A card that would answer only stations it has seen beacon in
         * its cell: after four asks in vain, beacon as a joined one does.
         * Not needed in the emulator; the report says if a rabbit did. */
        if (tries == 4)
            ibss_note(s, "http: no ARP answer after 4 asks: announcing as a station of the cell (beacons)");
        if (tries >= 4)
            announce(s);
        arp_send(s, false, NULL);
        for (t = now(s); !s->arp_ok && now(s) - t < 500;)
            pump(s, NULL, 50);
    }
    if (s->arp_ok && tries > 4)
        ibss_note(s, "http: ARP answered once announced (ask %d)", tries);
    if (!s->arp_ok) {
        ibss_note(s, "http: no ARP answer from the rabbit for 192.168.0.1 after %d asks", tries);
        return stopped(s) ? IBSS_HTTP_STOPPED : IBSS_HTTP_NO_ARP;
    }

    c.sport = s->sport++;
    if (s->sport < 49152)
        s->sport = 49152;
    c.iss = (now(s) * 2654435761u) ^ ((uint32_t)c.sport << 16);
    c.req = req;
    c.req_len = (size_t)rl;
    c.out = out;
    c.max = max;
    for (tries = 0; c.state == 0 && tries < 6 && !stopped(s); tries++) {
        if (tries)
            s->tcp_resent++;
        tcp_send(s, &c, 0x02, c.iss, NULL, 0);
        for (t = now(s); c.state == 0 && now(s) - t < 1000;)
            pump(s, &c, 50);
    }
    ibss_http_t end;
    if (c.state == 0) {
        end = stopped(s) ? IBSS_HTTP_STOPPED : IBSS_HTTP_NO_SYN_ACK;
        goto done;
    }
    /* Open: the request went with the ACK. Until the rabbit closes, or
     * says nothing for 4 s after an answer, or 20 s in all. */
    uint32_t sent = now(s);
    tries = 0;
    c.last_rx = sent;
    while (c.state == 1 && now(s) - t0 < 20000 && !stopped(s)) {
        pump(s, &c, 50);
        if (c.state != 1)
            break;
        if (c.snd_una != c.snd_nxt && now(s) - sent >= 1000) {
            if (++tries > 6)
                break;
            s->tcp_resent++;
            tcp_request(s, &c);
            sent = now(s);
        }
        if (c.got && now(s) - c.last_rx >= 4000)
            break;
    }
    if (c.state == 2) {
        for (t = now(s); now(s) - t < 300;)         /* its ACK of our FIN, a FIN again */
            pump(s, &c, 50);
        end = IBSS_HTTP_CLOSED;
    } else if (c.state == 3) {
        end = c.got ? IBSS_HTTP_CLOSED : IBSS_HTTP_REFUSED;
    } else {
        tcp_send(s, &c, 0x14, c.snd_nxt, NULL, 0);  /* RST ACK: ours is over */
        end = stopped(s) ? IBSS_HTTP_STOPPED : c.got ? IBSS_HTTP_QUIET : IBSS_HTTP_NO_ANSWER;
    }
done:
    *got = c.got;
    ibss_note(s, "http: GET %.60s: %s, %u bytes in %lu ms, %lu resent",
              path, ibss_http_name(end), (unsigned)c.got, (unsigned long)(now(s) - t0),
              (unsigned long)(s->tcp_resent - resent0));
    return end;
}
