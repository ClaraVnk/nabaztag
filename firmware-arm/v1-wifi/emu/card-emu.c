/**
 * @file card-emu.c
 * @brief The v1 emulator with ../card/card.c in its slot instead of prism.c.
 *
 * nabv1-card is ../../emulator/v1 linked with this file in place of its
 * Prism model: the PIC runs Violet's firmware (2.0b or 1.4b) unchanged and
 * every card cycle goes to the replacement card's own logic, the C that
 * runs on the RP2350. What the platform does around that logic is
 * modelled here, each with an environment variable:
 *
 *   the bus answer time         --card-latency NS (the emulator's option)
 *   core 0's service cadence    V1CARD_SERVICE_US (default 0: every ~170 us,
 *                               the emulator's housekeeping tick)
 *   the Wi-Fi join (WPA2/WPA3)  V1CARD_JOIN_MS (default 3000)
 *   core 0 still starting       V1CARD_BOOT_MS: no command, seek or frame
 *                               served before (the Wi-Fi chip's firmware
 *                               loading); the bus side answers from reset
 *   a fault, for the controls   V1CARD_FAULT = none | no-link-rid | bap-order
 *   no card in the slot         V1CARD_ABSENT=1 (every read floats, FF)
 *
 * The network behind is the emulator's gateway (gw.c through net.c): an
 * Ethernet II frame the card sends is turned into the LLC/SNAP payload gw
 * eats, and a frame gw sends is turned into Ethernet II for the card, so the
 * card's own 802.3/RFC 1042 conversion is what runs. RESET (RF4) is the
 * pin as the PIC drives it, with a pull-down on the card side: floating at
 * power-on is "not in reset". 2026-12-20, ../README.md.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "prism.h"
#include "../card/card.h"

uint8_t prism_mac[6] = { 0x00, 0x19, 0xdb, 0x00, 0xbe, 0xef };
char prism_ssid[33] = "Terrier";

static int absent, started;
static uint64_t service_every, last_service, boot_ms;
static uint64_t join_ms = 3000, join_at;
static int joining;
static uint64_t down_at, down_until;
static int down_forever, is_down;

void card_hal_log(const char *fmt, ...)
{
  char line[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  board_log("%s", line);
}

/* Ethernet II out of the card -> the LLC/SNAP payload net.c hands gw. */
void card_hal_tx(const uint8_t *eth, unsigned len)
{
  static uint8_t buf[60 + 8 + 2400];
  unsigned plen;
  if(len < 14 || len - 14 > 2400) return;
  plen = len - 14 + 8;
  memset(buf, 0, 60);
  buf[44] = (uint8_t)plen; buf[45] = (uint8_t)(plen >> 8);
  memcpy(buf + 46, eth, 12);
  static const uint8_t snap[6] = { 0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00 };
  memcpy(buf + 60, snap, 6);
  memcpy(buf + 66, eth + 12, len - 12);
  prism_transmitted(buf, 60 + plen);
}

void card_hal_join(const char *ssid, int port_type)
{
  if(port_type == 3) board_log("wifi: an open access point \"%s\" for the setup page, %llu ms", ssid, (unsigned long long)join_ms);
  else board_log("wifi: joining the house network \"%s\" (WPA2/WPA3), %llu ms", prism_ssid, (unsigned long long)join_ms);
  joining = 1;
  join_at = board_ms() + join_ms;
}

void card_hal_leave(void) { joining = 0; card_net_link(0); }

static void stats(void)
{
  board_log("card: %lu reads, %lu writes, %lu commands, %lu seeks (%lu OFFSET reads while busy), "
            "%lu frames out, %lu in, %lu dropped, %lu info frames",
            card_stats.reads, card_stats.writes, card_stats.commands, card_stats.seeks, card_stats.seek_busy_reads,
            card_stats.tx, card_stats.rx, card_stats.rx_dropped, card_stats.info);
}

/* --- what the emulator calls -------------------------------------------- */

void prism_reset(void)
{
  const char *f = getenv("V1CARD_FAULT"), *s = getenv("V1CARD_SERVICE_US"), *j = getenv("V1CARD_JOIN_MS");
  absent = getenv("V1CARD_ABSENT") && atoi(getenv("V1CARD_ABSENT"));
  if(f && !strcmp(f, "no-link-rid")) card_fault = CARD_FAULT_NO_LINK_RID;
  if(f && !strcmp(f, "bap-order")) card_fault = CARD_FAULT_BAP_ORDER;
  if(s) service_every = strtoull(s, NULL, 10) * (CYCLES_HZ / 1000000);
  if(j) join_ms = strtoull(j, NULL, 10);
  if(getenv("V1CARD_BOOT_MS")) boot_ms = strtoull(getenv("V1CARD_BOOT_MS"), NULL, 10);
  if(!started) {
    board_log("card: the replacement card's logic (v1-wifi/card), fault %s, service every %s us, join %llu ms%s",
              f ? f : "none", s ? s : "~170", (unsigned long long)join_ms, absent ? ", ABSENT" : "");
    started = 1;
    atexit(stats);
  }
  card_init(prism_mac);
  card_reset_pin(0);
}

uint8_t prism_io_read(uint8_t a) { return absent ? 0xFF : card_io_read(a); }
void prism_io_write(uint8_t a, uint8_t v) { if(!absent) card_io_write(a, v); }
/* The v1 wires A8 and A9 to A7: bus address E0 is attribute byte 0x3E0. */
uint8_t prism_attr_read(uint8_t a) { return absent ? 0xFF : card_attr_read((uint16_t)(a | ((a & 0x80) ? 0x300 : 0))); }
void prism_attr_write(uint8_t a, uint8_t v) { if(!absent) card_attr_write((uint16_t)(a | ((a & 0x80) ? 0x300 : 0)), v); }

void prism_link_down(uint64_t at_ms, uint64_t seconds)
{
  down_at = at_ms;
  down_until = at_ms + seconds * 1000;
  down_forever = seconds == 0;
}
void prism_link_back_status(uint16_t st) { (void)st; }
int prism_link_is_down(void) { return is_down; }

void prism_tick(void)
{
  uint64_t now = board_ms();
  int rst = !(B.tris[PF] & 0x10) && (B.lat[PF] & 0x10);
  static int last_rst = -1;
  if(rst != last_rst) { if(last_rst >= 0) board_log("card: RESET %s", rst ? "high (held in reset)" : "low (released)"); last_rst = rst; }
  card_reset_pin(rst);
  if(joining && now >= join_at && !is_down) { joining = 0; board_log("wifi: associated"); card_net_link(1); }
  if(down_at && !is_down && now >= down_at) {
    is_down = 1; down_at = 0; board_log("wifi: the access point is gone%s", down_forever ? " for good" : "");
    card_net_link(0);
  }
  if(is_down && !down_forever && now >= down_until) {
    is_down = 0; board_log("wifi: the access point is back, re-associating");
    joining = 1; join_at = now + join_ms;
  }
  if(now >= boot_ms && B.pic.cycles - last_service >= service_every) {
    last_service = B.pic.cycles;
    card_service((uint32_t)now);
  }
}

void prism_rx_pump(void) {}

/* A frame from gw for the rabbit (dst, src, the LLC/SNAP payload): the
 * Ethernet II frame a Wi-Fi driver hands up. */
void prism_receive(const uint8_t *dst, const uint8_t *src, const uint8_t *llc, unsigned len)
{
  static uint8_t eth[14 + 2400];
  if(absent || is_down || len < 8 || len - 8 > 2400) return;
  memcpy(eth, dst, 6);
  memcpy(eth + 6, src, 6);
  memcpy(eth + 12, llc + 6, len - 6);
  card_net_rx(eth, 14 + len - 8);
}

void prism_rx_queue(uint16_t fid) { (void)fid; }
void prism_scan_results(void) {}
int prism_link_up(void) { return !is_down; }
