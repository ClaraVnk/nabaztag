/**
 * @file relaygw.c
 * @brief The v1 relay (ESP32-C3) in the gateway's place: `rabbit-vm --relay`.
 *
 * The relay's own rules, not a model of them: ../../v1-relay/main/guard.c
 * and dnsmsg.c, the files the C3 is built from, asked as relay.c asks them
 * -- guard_packet() on every IPv4 packet that comes from the cell, before
 * any routing (relay_ip4_input); the DNS that answers the Terrier's name
 * with the address resolved on the house's side and any other name with
 * NXDOMAIN (dns_task). So a rabbit that boots and binds here did it with
 * what the relay lets through and nothing else (2026-12-23: a Nabaztag:tag
 * behind the relay's WPA2 cell needs its XMPP ports, which a v1 never did).
 *
 * The Terrier is given an address of its own (TEST-NET-3, RFC 5737), as
 * the relay learns one from the house's DNS; the gateway then carries the
 * connection to --warren, as its NAT would to the internet.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "dnsmsg.h"
#include "guard.h"

#include "gw.h"
#include "relaygw.h"
#include "sim.h"

static guard_t relay_guard;
static const uint8_t TERRIER_ADDR[4] = { 203, 0, 113, 80 };
static uint32_t relay_passed, relay_refused;

/* Each new kind of packet said once, with its verdict, as relay.c logs it. */
static int relay_packet(const uint8_t *ip, uint32_t length)
{
  static uint32_t seen[64];
  static unsigned nseen;
  int ok = guard_packet(&relay_guard, ip, length);

  if(ok) relay_passed++; else relay_refused++;
  if(length >= 20 && (ip[0] >> 4) == 4) {
    uint32_t ihl = (uint32_t)(ip[0] & 15) * 4;
    uint16_t port = length >= ihl + 4 ? (uint16_t)(ip[ihl + 2] << 8 | ip[ihl + 3]) : 0;
    uint32_t key = (uint32_t)ip[19] << 24 ^ (uint32_t)ip[9] << 16 ^ port ^ (ok ? 0x8000u : 0);
    unsigned i;
    for(i = 0; i < nseen && seen[i] != key; i++)
      ;
    if(i == nseen && nseen < 64) {
      seen[nseen++] = key;
      sim_log("relay: %s to %u.%u.%u.%u port %u: %s",
              ip[9] == 6 ? "TCP" : ip[9] == 17 ? "UDP" : ip[9] == 1 ? "ICMP" : "IP",
              ip[16], ip[17], ip[18], ip[19], port, ok ? "passed" : "refused");
    }
  }
  return ok;
}

static uint32_t relay_dns(const uint8_t *query, uint32_t length, uint8_t *out, uint32_t max)
{
  char name[GUARD_NAME_LEN + 8];
  uint16_t qtype;
  size_t qend;
  int ok, k;

  if(!dns_question(query, length, name, sizeof(name), &qtype, &qend)) return 0;
  ok = guard_name_allowed(&relay_guard, name);
  k = ok ? relay_guard.n_addrs : 0;
  if(ok && qtype != 1) k = -1;            /* AAAA and others: no record, no error */
  sim_log("relay: DNS %s type %u: %s", name, qtype,
          k > 0 ? "the Terrier's address" : k < 0 ? "no record" : "NXDOMAIN");
  return (uint32_t)dns_answer(query, qend, relay_guard.addrs, k, out, max);
}

void relaygw_init(const char *terrier_name, int v2, const char *relay_ip)
{
  unsigned a = 192, b = 168, c = 4, d = 1;
  uint8_t ip[4];
  uint32_t addr;

  if(relay_ip) sscanf(relay_ip, "%u.%u.%u.%u", &a, &b, &c, &d);
  ip[0] = (uint8_t)a; ip[1] = (uint8_t)b; ip[2] = (uint8_t)c; ip[3] = (uint8_t)d;
  memcpy(&addr, ip, 4);                   /* as in a packet: guard.c swaps nothing */
  guard_init(&relay_guard, addr);
  guard_add_name(&relay_guard, terrier_name);
  memcpy(&addr, TERRIER_ADDR, 4);
  guard_note_addr(&relay_guard, addr);
  guard_v2(&relay_guard, v2 != 0);
  gw_packet_hook = relay_packet;
  gw_dns_hook = relay_dns;
  sim_log("relay: the gateway is a v1 relay at %u.%u.%u.%u, its guard and its DNS "
          "(v1-relay/main/guard.c): the Terrier is %s, the cell is %s",
          a, b, c, d, terrier_name,
          v2 ? "WPA2, a Nabaztag:tag's (XMPP ports open)" : "open, a v1's (ports 80 and 443 only)");
}

void relaygw_report(void)
{
  if(gw_packet_hook)
    sim_log("relay: %u packets passed, %u refused", relay_passed, relay_refused);
}
