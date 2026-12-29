/* guard.h: the relay's rules, without ESP-IDF. Addresses are kept as they
 * sit in a packet (network order), so nothing is swapped on the way. */
#include "guard.h"

#include <ctype.h>
#include <string.h>

/* A v1 speaks plain HTTP to its server (Violet's 1.4b and 2.0b, and ours):
 * port 80, and 443 for a firmware that one day speaks TLS. */
static const uint16_t PORTS[] = { 80, 443 };
/* A v2 (Naboot) besides: its XMPP session, plain or TLS 1.3 with the
 * adoption key (the Terrier's locate.jsp names them). Only on a WPA2 cell. */
static const uint16_t PORTS_V2[] = { 5222, 5223 };

void guard_init(guard_t *g, uint32_t relay_ip)
{
    memset(g, 0, sizeof *g);
    g->relay_ip = relay_ip;
    g->pairing = true;          /* a new relay binds the first station */
}

static void lower(char *dst, const char *src, size_t n)
{
    size_t i = 0;
    for (; src[i] && i + 1 < n; i++)
        dst[i] = (char)tolower((unsigned char)src[i]);
    dst[i] = 0;
    if (i && dst[i - 1] == '.')         /* "terrier.example." is the same name */
        dst[i - 1] = 0;
}

bool guard_add_name(guard_t *g, const char *name)
{
    if (g->n_names >= GUARD_MAX_NAMES || !name || !*name || strlen(name) >= GUARD_NAME_LEN)
        return false;
    lower(g->names[g->n_names++], name, GUARD_NAME_LEN);
    return true;
}

bool guard_name_allowed(const guard_t *g, const char *name)
{
    char n[GUARD_NAME_LEN];
    if (!name || strlen(name) >= GUARD_NAME_LEN)
        return false;
    lower(n, name, sizeof n);
    for (int i = 0; i < g->n_names; i++)
        if (!strcmp(n, g->names[i]))    /* exact: no sub-domain rides along */
            return true;
    return false;
}

void guard_note_addr(guard_t *g, uint32_t addr)
{
    for (int i = 0; i < g->n_addrs; i++)
        if (g->addrs[i] == addr)
            return;
    if (g->n_addrs < GUARD_MAX_ADDRS)
        g->addrs[g->n_addrs++] = addr;
    else {                              /* the oldest goes */
        memmove(g->addrs, g->addrs + 1, (GUARD_MAX_ADDRS - 1) * sizeof g->addrs[0]);
        g->addrs[GUARD_MAX_ADDRS - 1] = addr;
    }
}

guard_join_t guard_join(guard_t *g, const uint8_t mac[6])
{
    /* One station at a time: a second one wearing the rabbit's MAC while
     * the rabbit is there is refused, not swapped in. */
    if (g->stations > 0) {
        g->refused_joins++;
        return GUARD_REFUSE;
    }
    if (g->setup) {                     /* a phone on the set-up cell: never bound */
        g->stations = 1;
        memcpy(g->present, mac, 6);
        return GUARD_ACCEPT;
    }
    if (g->has_bound) {
        if (memcmp(mac, g->bound, 6)) {
            g->refused_joins++;
            return GUARD_REFUSE;
        }
    } else if (g->pairing) {
        memcpy(g->bound, mac, 6);
        g->has_bound = true;
        g->pairing = false;
        g->stations = 1;
        memcpy(g->present, mac, 6);
        return GUARD_BIND;
    } else {
        g->refused_joins++;
        return GUARD_REFUSE;
    }
    g->stations = 1;
    memcpy(g->present, mac, 6);
    return GUARD_ACCEPT;
}

void guard_leave(guard_t *g, const uint8_t mac[6])
{
    if (g->stations && !memcmp(mac, g->present, 6)) {
        g->stations = 0;
        memset(g->present, 0, 6);
    }
}

void guard_unbind(guard_t *g)
{
    g->has_bound = false;
    memset(g->bound, 0, 6);
    g->pairing = true;
}

void guard_bind(guard_t *g, const uint8_t mac[6])
{
    memcpy(g->bound, mac, 6);
    g->has_bound = true;
    g->pairing = false;
}

void guard_v2(guard_t *g, bool on)
{
    g->v2 = on;
}

bool guard_key_ok(const char *key)
{
    size_t n = 0;
    if (!key)
        return false;
    for (; key[n]; n++)
        if (key[n] < 0x21 || key[n] > 0x7E)
            return false;
    return n >= 8 && n <= 63;
}

void guard_setup(guard_t *g, bool on)
{
    g->setup = on;
    g->stations = 0;                    /* the cell changes name: everyone is off */
    memset(g->present, 0, 6);
}

static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }

static uint32_t addr_at(const uint8_t *p)
{
    uint32_t a;
    memcpy(&a, p, 4);
    return a;
}

static bool drop(guard_t *g)
{
    g->dropped++;
    return false;
}

bool guard_packet(guard_t *g, const uint8_t *ip, size_t len)
{
#ifdef GUARD_CONTROL_OPEN
    /* test/run.sh's control: a relay that routes everything, which the
     * tests must catch. Never in a build for a rabbit. */
    (void)g; (void)ip; (void)len;
    return true;
#endif
    if (len < 20 || (ip[0] >> 4) != 4)
        return drop(g);
    size_t ihl = (size_t)(ip[0] & 0x0F) * 4;
    if (ihl < 20 || len < ihl + 4)
        return drop(g);
    /* Fragments carry no ports past the first: none is needed by a v1. */
    if (be16(ip + 6) & 0x3FFF)
        return drop(g);
    uint8_t proto = ip[9];
    uint32_t dst = addr_at(ip + 16);
    uint16_t dport = be16(ip + ihl + 2);

    /* The relay itself: its DHCP and its DNS, nothing else (its page only
     * on the set-up cell, below). DHCP's discover goes to the broadcast. */
    if (proto == 17) {
        if (dport == 67 && (dst == g->relay_ip || dst == 0xFFFFFFFFu))
            return true;
        if (dport == 53 && dst == g->relay_ip)
            return true;
        return drop(g);
    }
    if (proto != 6)                     /* no ICMP, nothing but TCP and the two above */
        return drop(g);
    if (g->setup)                       /* the set-up cell: the relay's page only */
        return dst == g->relay_ip && dport == 80 ? true : drop(g);
    if (g->n_addrs == 0)
        return drop(g);
    bool port_ok = false;
    for (size_t i = 0; i < sizeof PORTS / sizeof PORTS[0]; i++)
        if (dport == PORTS[i])
            port_ok = true;
    for (size_t i = 0; g->v2 && i < sizeof PORTS_V2 / sizeof PORTS_V2[0]; i++)
        if (dport == PORTS_V2[i])
            port_ok = true;
    if (!port_ok)
        return drop(g);
    for (int i = 0; i < g->n_addrs; i++)
        if (dst == g->addrs[i])
            return true;
    return drop(g);
}
