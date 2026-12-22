/**
 * @file air.c
 * @brief The radio side of the card's ad hoc cell, as 802.11 frames (--air).
 *
 * In setup mode (head held at power-on) Violet's firmware sets the card to
 * port type 0, an IBSS of its own: SSID nabaztagXX, channel 11, 1 Mb/s,
 * and serves its page at 192.168.0.1. The card does the 802.11 there, so
 * this is the card's part: a beacon every 100 TU, probe responses, and the
 * host's 802.3 frames as 802.11 data frames (ToDS = FromDS = 0, address 3
 * the BSSID). What comes in is taken as that card would take it: a plain
 * data frame, on its channel, for it or for all, in its BSSID; anything
 * else is dropped with its reason, which is what a wrong header from the
 * other side must hit (the relay's own IBSS, ../../v1-relay/main/ibss.c;
 * ../tools/v1-relay-setup-proof.sh).
 *
 * The air is a UDP socket on the loopback: one datagram a frame, the
 * channel in its first byte, no FCS. No ACK, no retry, no rate: the model
 * has no radio, and says nothing of what a real one loses.
 */
#include <arpa/inet.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "board.h"
#include "prism.h"
#include "air.h"

static int sock = -1;
static struct sockaddr_in peer;
static uint64_t next_beacon;
static uint16_t seq;
static unsigned dropped;

static void bssid_of(uint8_t b[6])
{
  /* A random-looking, locally administered one, as an IBSS's starter picks. */
  b[0] = 0x02; b[1] = 0x1b; b[2] = 0x2f;
  memcpy(b + 3, prism_mac + 3, 3);
}

int air_open(unsigned listen_port, unsigned peer_port)
{
  struct sockaddr_in me = { .sin_family = AF_INET, .sin_port = htons((uint16_t)listen_port),
                            .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
  sock = socket(AF_INET, SOCK_DGRAM, 0);
  if(sock < 0 || bind(sock, (struct sockaddr *)&me, sizeof(me)) < 0) { perror("--air"); return -1; }
  fcntl(sock, F_SETFL, O_NONBLOCK);
  peer = me;
  peer.sin_port = htons((uint16_t)peer_port);
  board_log("air: 802.11 frames on udp 127.0.0.1:%u, to :%u", listen_port, peer_port);
  return 0;
}

int air_on(void) { return sock >= 0; }

static void send_frame(int channel, const uint8_t *f, unsigned n)
{
  uint8_t d[2400];
  if(n + 1 > sizeof(d)) return;
  d[0] = (uint8_t)channel;
  memcpy(d + 1, f, n);
  sendto(sock, d, n + 1, 0, (struct sockaddr *)&peer, sizeof(peer));
}

static unsigned header(uint8_t *f, uint8_t fc0, const uint8_t *dst)
{
  uint8_t b[6];
  bssid_of(b);
  memset(f, 0, 24);
  f[0] = fc0;
  memcpy(f + 4, dst, 6);
  memcpy(f + 10, prism_mac, 6);
  memcpy(f + 16, b, 6);
  f[22] = (uint8_t)(seq << 4); f[23] = (uint8_t)(seq >> 4);
  seq = (seq + 1) & 0xFFF;
  return 24;
}

/* A beacon (0x80) or a probe response (0x50): the cell, as an IBSS says it. */
static void announce(uint8_t fc0, const uint8_t *dst, const char *ssid, int channel)
{
  uint8_t f[128];
  unsigned n = header(f, fc0, dst), l = (unsigned)strlen(ssid);
  uint64_t us = board_ms() * 1000;
  for(int i = 0; i < 8; i++) f[n++] = (uint8_t)(us >> (8 * i));
  f[n++] = 100; f[n++] = 0;                      /* 100 TU */
  f[n++] = 0x02; f[n++] = 0x00;                  /* capability: IBSS, no privacy */
  f[n++] = 0; f[n++] = (uint8_t)l; memcpy(f + n, ssid, l); n += l;
  f[n++] = 1; f[n++] = 4; f[n++] = 0x82; f[n++] = 0x84; f[n++] = 0x8b; f[n++] = 0x96;
  f[n++] = 3; f[n++] = 1; f[n++] = (uint8_t)channel;
  f[n++] = 6; f[n++] = 2; f[n++] = 0; f[n++] = 0;  /* IBSS parameters: no ATIM window */
  send_frame(channel, f, n);
}

/* From the card's host: the TX buffer, 802.3 header at 46, LLC/SNAP at 60. */
void air_from_card(const uint8_t *buf, unsigned len)
{
  char ssid[33];
  int channel;
  uint8_t f[2400];
  if(!prism_ibss(ssid, &channel) || len + 24 > sizeof(f)) return;
  unsigned n = header(f, 0x08, buf + 46);
  memcpy(f + n, buf + 60, len);
  send_frame(channel, f, n + len);
}

static void drop(const char *why)
{
  if(dropped++ < 40) board_log("air: dropped, %s", why);
}

static void incoming(const uint8_t *d, unsigned n, const char *ssid, int channel)
{
  static const uint8_t all[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
  uint8_t b[6];
  const uint8_t *f = d + 1;
  bssid_of(b);
  if(n < 1 + 24) { drop("shorter than an 802.11 header"); return; }
  n--;
  if(d[0] != channel) return;                    /* another channel: never heard */
  int mine = !memcmp(f + 4, prism_mac, 6), group = f[4] & 1;
  if(f[0] == 0x40) {                             /* probe request */
    unsigned l = n > 25 && f[24] == 0 ? f[25] : 0;
    if(!mine && !group) return;
    if(l && (l != strlen(ssid) || n < 26 + l || memcmp(f + 26, ssid, l))) return;
    board_log("air: probe request from %02x:%02x:%02x:%02x:%02x:%02x, answered",
              f[10], f[11], f[12], f[13], f[14], f[15]);
    announce(0x50, f + 10, ssid, channel);
    return;
  }
  if((f[0] & 0x0c) != 0x08) return;              /* other management, control: not the host's */
  if(!mine && !group) return;                    /* someone else's */
  if(f[0] != 0x08) { drop("a data frame that is not plain data (QoS, null)"); return; }
  if(f[1] & 0x03) { drop("ToDS or FromDS set: not an IBSS frame"); return; }
  if(f[1] & 0x40) { drop("a protected frame on an open cell"); return; }
  if(memcmp(f + 16, b, 6)) { drop("address 3 is not this cell's BSSID"); return; }
  if(n < 24 + 8 || f[24] != 0xaa || f[25] != 0xaa || f[26] != 0x03) { drop("no LLC/SNAP"); return; }
  prism_receive(mine ? prism_mac : all, f + 10, f + 24, n - 24);
}

void air_poll(void)
{
  char ssid[33];
  int channel;
  uint8_t d[2400];
  if(sock < 0) return;
  int up = prism_ibss(ssid, &channel);
  for(;;) {
    ssize_t n = recv(sock, d, sizeof(d), 0);
    if(n <= 0) break;
    if(up) incoming(d, (unsigned)n, ssid, channel);
  }
  if(!up) { next_beacon = 0; return; }
  if(board_ms() >= next_beacon) {
    static const uint8_t all[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    if(!next_beacon) board_log("air: ad hoc cell \"%s\" on channel %d, beacons every 102 ms", ssid, channel);
    next_beacon = board_ms() + 102;
    announce(0x80, all, ssid, channel);
  }
}
