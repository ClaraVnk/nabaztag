/* The relay's rules on the host, without an ESP32 (test/run.sh): who may
 * join the rabbit's cell, what a station on it may reach, and what its DNS
 * answers. Each case says the attack it stands for. */
#include "../main/dnsmsg.h"
#include "../main/guard.h"

#include <stdio.h>
#include <string.h>

static int fails, passes;

#define CHECK(cond, what) do { if (cond) { passes++; printf("PASS %s\n", what); } \
                               else { fails++; printf("FAIL %s\n", what); } } while (0)

static uint32_t ip4(int a, int b, int c, int d)
{
    uint8_t p[4] = { (uint8_t)a, (uint8_t)b, (uint8_t)c, (uint8_t)d };
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

/* An IPv4 header plus the first 4 bytes of a TCP/UDP header. */
static size_t packet(uint8_t *b, uint8_t proto, uint32_t dst, uint16_t dport, uint16_t frag)
{
    memset(b, 0, 40);
    b[0] = 0x45;
    b[2] = 0; b[3] = 40;
    b[6] = (uint8_t)(frag >> 8); b[7] = (uint8_t)frag;
    b[8] = 64; b[9] = proto;
    memcpy(b + 12, (uint8_t[]){ 192, 0, 2, 2 }, 4);
    memcpy(b + 16, &dst, 4);
    b[20] = 0x30; b[21] = 0x39;
    b[22] = (uint8_t)(dport >> 8); b[23] = (uint8_t)dport;
    return 40;
}

static size_t query(uint8_t *b, const char *name, uint16_t qtype)
{
    memset(b, 0, 12);
    b[0] = 0x12; b[1] = 0x34; b[2] = 0x01; b[5] = 1;
    size_t p = 12;
    const char *s = name;
    while (*s) {
        const char *dot = strchr(s, '.');
        size_t l = dot ? (size_t)(dot - s) : strlen(s);
        b[p++] = (uint8_t)l;
        memcpy(b + p, s, l);
        p += l;
        s += l + (dot ? 1 : 0);
    }
    b[p++] = 0;
    b[p++] = (uint8_t)(qtype >> 8); b[p++] = (uint8_t)qtype;
    b[p++] = 0; b[p++] = 1;
    return p;
}

int main(void)
{
    const uint8_t rabbit[6] = { 0x00, 0x19, 0xdb, 0xde, 0xad, 0xbe };
    const uint8_t other[6]  = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x01 };
    const uint32_t relay = ip4(192, 0, 2, 1), terrier = ip4(203, 0, 113, 7);
    guard_t g;
    uint8_t b[512], out[512];

    /* --- who joins -------------------------------------------------------- */
    guard_init(&g, relay);
    CHECK(guard_join(&g, rabbit) == GUARD_BIND, "join: a new relay binds the first station (the rabbit)");
    CHECK(guard_join(&g, rabbit) == GUARD_REFUSE,
          "join: a second station wearing the rabbit's MAC while it is there is refused");
    CHECK(guard_join(&g, other) == GUARD_REFUSE, "join: another MAC is refused while the rabbit is there");
    guard_leave(&g, other);
    CHECK(g.stations == 1, "leave: a refused station's leaving does not free the rabbit's place");
    guard_leave(&g, rabbit);
    CHECK(guard_join(&g, other) == GUARD_REFUSE, "join: another MAC is refused, the rabbit gone");
    CHECK(guard_join(&g, rabbit) == GUARD_ACCEPT, "join: the rabbit comes back");
    guard_leave(&g, rabbit);
    guard_unbind(&g);
    CHECK(guard_join(&g, other) == GUARD_BIND, "button: forgotten, the next station is bound");
    guard_leave(&g, other);
    guard_bind(&g, rabbit);
    CHECK(guard_join(&g, other) == GUARD_REFUSE, "set-up: the rabbit the relay set up replaces the bound one");
    CHECK(guard_join(&g, rabbit) == GUARD_ACCEPT, "set-up: and is taken when it comes");
    guard_leave(&g, rabbit);
    guard_unbind(&g);
    guard_bind(&g, rabbit);
    CHECK(guard_join(&g, other) == GUARD_REFUSE, "set-up: the window is closed, the first comer is not bound");

    /* --- what a station reaches ------------------------------------------- */
    guard_init(&g, relay);
    guard_add_name(&g, "terrier.example.com");
    size_t n = packet(b, 6, terrier, 80, 0);
    CHECK(!guard_packet(&g, b, n), "route: nothing before the Terrier's address is known");
    guard_note_addr(&g, terrier);
    CHECK(guard_packet(&g, b, n), "route: the Terrier on 80");
    n = packet(b, 6, terrier, 443, 0);
    CHECK(guard_packet(&g, b, n), "route: the Terrier on 443");
    n = packet(b, 6, terrier, 22, 0);
    CHECK(!guard_packet(&g, b, n), "route: the Terrier on another port is refused");
    n = packet(b, 6, ip4(198, 51, 100, 1), 80, 0);
    CHECK(!guard_packet(&g, b, n), "route: the house router's page is refused (a copied MAC reaches no LAN)");
    n = packet(b, 6, ip4(198, 51, 100, 20), 445, 0);
    CHECK(!guard_packet(&g, b, n), "route: a house computer is refused");
    n = packet(b, 6, ip4(1, 1, 1, 1), 443, 0);
    CHECK(!guard_packet(&g, b, n), "route: the internet beyond the Terrier is refused");
    n = packet(b, 6, relay, 80, 0);
    CHECK(!guard_packet(&g, b, n), "route: the relay's own page is not on this side");
    n = packet(b, 17, ip4(8, 8, 8, 8), 53, 0);
    CHECK(!guard_packet(&g, b, n), "route: an outside DNS is refused (no tunnel through it)");
    n = packet(b, 17, relay, 53, 0);
    CHECK(guard_packet(&g, b, n), "route: the relay's DNS");
    n = packet(b, 17, 0xFFFFFFFFu, 67, 0);
    CHECK(guard_packet(&g, b, n), "route: DHCP's discover");
    n = packet(b, 1, terrier, 0, 0);
    CHECK(!guard_packet(&g, b, n), "route: ICMP is refused, to the Terrier too");
    n = packet(b, 6, terrier, 80, 0x2000);
    CHECK(!guard_packet(&g, b, n), "route: a fragment is refused");
    n = packet(b, 6, terrier, 80, 0);
    b[0] = 0x46;
    CHECK(!guard_packet(&g, b, 22), "route: a header longer than the packet is refused");
    CHECK(!guard_packet(&g, b, 10), "route: a runt is refused");

    /* The set-up cell: a phone reaches the page, DHCP and DNS, nothing else. */
    uint8_t phone[6] = { 0x02, 0, 0, 0, 0xAB, 0xCD };
    guard_join(&g, rabbit);             /* the rabbit, bound and here */
    guard_setup(&g, true);
    CHECK(g.stations == 0, "setup: the cell changing name puts everyone off");
    CHECK(guard_join(&g, phone) == GUARD_ACCEPT && !memcmp(g.bound, rabbit, 6),
          "setup: a phone joins, and is not bound in the rabbit's place");
    CHECK(guard_join(&g, other) == GUARD_REFUSE, "setup: one station at a time there too");
    n = packet(b, 6, relay, 80, 0);
    CHECK(guard_packet(&g, b, n), "setup: the relay's page");
    n = packet(b, 6, terrier, 443, 0);
    CHECK(!guard_packet(&g, b, n), "setup: not even the Terrier (an open cell is no way out)");
    n = packet(b, 6, ip4(192, 168, 1, 1), 80, 0);
    CHECK(!guard_packet(&g, b, n), "setup: no house LAN");
    n = packet(b, 6, relay, 22, 0);
    CHECK(!guard_packet(&g, b, n), "setup: the relay on another port is refused");
    n = packet(b, 17, relay, 53, 0);
    CHECK(guard_packet(&g, b, n), "setup: the relay's DNS (its captive answers)");
    guard_setup(&g, false);
    n = packet(b, 6, relay, 80, 0);
    CHECK(!guard_packet(&g, b, n), "setup over: the page is gone from the rabbit's cell");
    CHECK(guard_join(&g, phone) == GUARD_REFUSE, "setup over: the phone is refused on the rabbit's cell");
    CHECK(guard_join(&g, rabbit) == GUARD_ACCEPT, "setup over: the bound rabbit comes back");
    guard_leave(&g, rabbit);

    /* --- what the DNS answers -------------------------------------------- */
    char name[80];
    uint16_t qt;
    size_t qend;
    n = query(b, "Terrier.Example.com", 1);
    CHECK(dns_question(b, n, name, sizeof name, &qt, &qend) && !strcmp(name, "terrier.example.com") && qt == 1,
          "dns: the question is read, in lower case");
    CHECK(guard_name_allowed(&g, name), "dns: the Terrier's name is allowed");
    CHECK(guard_name_allowed(&g, "terrier.example.com."), "dns: with its final dot too");
    CHECK(!guard_name_allowed(&g, "evil.terrier.example.com"), "dns: a sub-domain is not allowed");
    CHECK(!guard_name_allowed(&g, "example.com"), "dns: the parent domain is not allowed");
    size_t a = dns_answer(b, qend, &terrier, 1, out, sizeof out);
    CHECK(a == qend + 16 && (out[3] & 0x0F) == 0 && out[7] == 1 && !memcmp(out + a - 4, &terrier, 4),
          "dns: one A record, the Terrier's address");
    a = dns_answer(b, qend, NULL, 0, out, sizeof out);
    CHECK(a == qend && (out[3] & 0x0F) == 3 && out[7] == 0, "dns: another name gets NXDOMAIN");
    a = dns_answer(b, qend, NULL, -1, out, sizeof out);
    CHECK(a == qend && (out[3] & 0x0F) == 0 && out[7] == 0, "dns: an allowed name's AAAA: no record, no error");
    b[2] |= 0x80;
    CHECK(!dns_question(b, n, name, sizeof name, &qt, &qend), "dns: an answer sent as a query is ignored");
    b[2] &= 0x7F;
    b[12] = 0xC0;
    CHECK(!dns_question(b, n, name, sizeof name, &qt, &qend), "dns: a compression pointer in the question is ignored");
    n = query(b, "a.b", 1);
    b[13] = 0;
    CHECK(!dns_question(b, n, name, sizeof name, &qt, &qend), "dns: a NUL inside a label is ignored");
    CHECK(!dns_question(b, 11, name, sizeof name, &qt, &qend), "dns: a runt is ignored");
    n = query(b, "terrier.example.com", 1);
    CHECK(!dns_question(b, n, name, 8, &qt, &qend), "dns: a name longer than the buffer is ignored");

    /* --- the option: a WPA2 cell for a Nabaztag:tag (v2) ------------------ */
    guard_init(&g, relay);
    guard_add_name(&g, "terrier.example.com");
    guard_note_addr(&g, terrier);
    n = packet(b, 6, terrier, 5222, 0);
    CHECK(!guard_packet(&g, b, n), "v2 option off (the default): XMPP 5222 is refused, as before");
    n = packet(b, 6, terrier, 5223, 0);
    CHECK(!guard_packet(&g, b, n), "v2 option off (the default): XMPP over TLS 5223 is refused, as before");
    guard_v2(&g, true);
    CHECK(guard_packet(&g, b, n), "v2 option on: the Terrier's XMPP over TLS (5223)");
    n = packet(b, 6, terrier, 5222, 0);
    CHECK(guard_packet(&g, b, n), "v2 option on: the Terrier's XMPP (5222)");
    n = packet(b, 6, terrier, 80, 0);
    CHECK(guard_packet(&g, b, n), "v2 option on: the Terrier on 80 still");
    n = packet(b, 6, terrier, 443, 0);
    CHECK(guard_packet(&g, b, n), "v2 option on: the Terrier on 443 still");
    n = packet(b, 6, terrier, 5224, 0);
    CHECK(!guard_packet(&g, b, n), "v2 option on: the Terrier on another port is refused");
    n = packet(b, 6, ip4(192, 0, 2, 50), 5222, 0);
    CHECK(!guard_packet(&g, b, n), "v2 option on: XMPP to a house computer is refused");
    n = packet(b, 6, ip4(1, 1, 1, 1), 5223, 0);
    CHECK(!guard_packet(&g, b, n), "v2 option on: XMPP to the internet beyond the Terrier is refused");
    n = packet(b, 17, terrier, 5222, 0);
    CHECK(!guard_packet(&g, b, n), "v2 option on: UDP to the Terrier is refused");
    n = packet(b, 1, terrier, 0, 0);
    CHECK(!guard_packet(&g, b, n), "v2 option on: ICMP is refused still");
    guard_setup(&g, true);
    n = packet(b, 6, terrier, 5223, 0);
    CHECK(!guard_packet(&g, b, n), "v2 option on: the set-up cell (open) is no way out to XMPP either");
    guard_setup(&g, false);
    guard_v2(&g, false);
    CHECK(!guard_packet(&g, b, n), "v2 option off again: XMPP is refused");
    CHECK(guard_key_ok("carotte8") && guard_key_ok("0123456789012345678901234567890123456789012345678901234567890ab"),
          "key: 8 and 63 characters are taken");
    CHECK(!guard_key_ok("carotte"), "key: 7 characters are refused");
    CHECK(!guard_key_ok("0123456789012345678901234567890123456789012345678901234567890abc"),
          "key: 64 characters are refused (a raw PSK is not a passphrase)");
    CHECK(!guard_key_ok("carotte rapee"), "key: a space is refused (the USB line would cut it)");
    CHECK(!guard_key_ok("carott\xc3\xa9s"), "key: a non-ASCII character is refused");
    CHECK(!guard_key_ok("") && !guard_key_ok(NULL), "key: none is no key (the cell stays open)");

    printf("%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
