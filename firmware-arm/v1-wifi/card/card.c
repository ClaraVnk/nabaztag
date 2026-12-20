/**
 * @file card.c
 * @brief The Prism 2 interface Violet's v1 firmware uses, and nothing more.
 *
 * What it must answer was measured, not read from a datasheet
 * (../tools/bus-summary.py on the emulator's --bus-log, 2.0b and 1.4b,
 * 2026-12-20; ../README.md, "Measured"):
 *
 *   attribute  one write, COR (0x3E0) <- 01; the CIS is never read
 *   I/O read   EVSTAT (polled, ~14 000 times a second), STATUS, OFFSET0/1
 *              (the busy bit), RXFID, ALLOCFID, INFOFID (after a link
 *              loss), DATA0
 *   I/O write  CMD, PARAM0, SELECT0/1, OFFSET0/1, DATA1, EVACK, INTEN <- 0
 *   commands   INITIALIZE, ENABLE, ALLOCATE (once, 1600 bytes), TRANSMIT
 *              with reclaim (010B), ACCESS read (FC01, FD40, FD41) and write
 *              (FC00 FC02 FC03 FC06 FC07 FC2A FC84 FCB0 FCB3 FCB4, FCE5 at a
 *              re-initialisation, the WEP RIDs when a key is set)
 *   order      a 16-bit register is two byte cycles, low then high; a write
 *              acts on the high byte, a DATA read advances on the high byte
 *
 * Reads through BAP0, writes through BAP1. Frames are 802.3 with an
 * RFC 1042 (LLC/SNAP) payload at offset 60, as the Prism hands them to its
 * host; the network side here is Ethernet II, as a modern Wi-Fi chip's
 * driver gives and takes it.
 */
#include <stdarg.h>
#include <stdatomic.h>
#include <string.h>

#include "card.h"

#define R_CMD      0x00
#define R_PARAM0   0x02
#define R_STATUS   0x08
#define R_RESP0    0x0A
#define R_INFOFID  0x10
#define R_SELECT0  0x18
#define R_SELECT1  0x1A
#define R_OFFSET0  0x1C
#define R_OFFSET1  0x1E
#define R_RXFID    0x20
#define R_ALLOCFID 0x22
#define R_TXCFID   0x24
#define R_EVSTAT   0x30
#define R_EVACK    0x34
#define R_DATA0    0x36
#define R_DATA1    0x38

#define EV_RX      0x0001
#define EV_TX      0x0002
#define EV_ALLOC   0x0008
#define EV_CMD     0x0010
#define EV_INFO    0x0080

#define OFF_BUSY   0x8000
#define OFF_ERR    0x4000

#define NFID       48
#define FIDSIZE    2400
#define NRID       40
#define RIDMAX     64
#define RXQ        40

struct card_stats card_stats;
int card_fault;

/* --- shared between the two sides ------------------------------------------ */

static volatile uint16_t reg[32];            /* by word; EVSTAT apart */
static _Atomic uint16_t evstat;
static _Atomic uint16_t acks;                /* EVACK bits the service side still has to act on */
static volatile uint8_t cmd_pending;
static volatile uint8_t in_reset = 1;
static volatile uint8_t cor, cor_new;
static uint8_t lo_byte[64];                  /* the low byte of a 16-bit write, until its high one */

struct bap {
  volatile uint16_t sel;
  volatile uint16_t off;                     /* byte offset into mem */
  volatile uint16_t req;                     /* the offset asked, while busy */
  volatile uint8_t  busy, err;
  uint8_t *volatile mem;
  volatile uint16_t size;
  uint8_t hi;                                /* the high byte of the word being read */
};
static struct bap bap[2];

/* --- the service side's own state ----------------------------------------- */

struct fid { uint16_t fid; uint8_t used; uint8_t data[FIDSIZE]; };
static struct fid fids[NFID];
static uint16_t next_fid = 0x0100;
struct rid { uint16_t type, len; uint8_t data[RIDMAX]; };
static struct rid rids[NRID];
static uint8_t scratch[2][4 + RIDMAX];       /* a RID as a BAP sees it: words, type, data */
static uint8_t mac[6];
static int enabled, link_up, link_told, house_link;
static uint16_t rxq[RXQ];
static unsigned rxq_n;
/* The RX and info buffers handed to the PIC, freed on its EVACK: kept here,
 * not read back from RXFID/INFOFID, so an acknowledgement that lands while
 * the next frame is being handed over frees the right one. */
static uint16_t rx_given, info_given;

/* --- the bus side ----------------------------------------------------------- */

CARD_FAST uint8_t card_io_read(uint8_t a)
{
  a &= 0x3F;
  card_stats.reads++;
  if(in_reset) return 0xFF;
  switch(a) {
    case R_EVSTAT:     return (uint8_t)atomic_load_explicit(&evstat, memory_order_acquire);
    case R_EVSTAT + 1: return (uint8_t)(atomic_load_explicit(&evstat, memory_order_acquire) >> 8);
    case R_OFFSET0: case R_OFFSET0 + 1: case R_OFFSET1: case R_OFFSET1 + 1: {
      struct bap *p = &bap[a >= R_OFFSET1];
      uint16_t w;
      if(p->busy) { card_stats.seek_busy_reads++; w = (uint16_t)(OFF_BUSY | p->req); }
      else w = (uint16_t)((p->err ? OFF_ERR : 0) | (p->off & 0x0FFF));
      return (a & 1) ? (uint8_t)(w >> 8) : (uint8_t)w;
    }
    case R_DATA0: case R_DATA1: {
      struct bap *p = &bap[a == R_DATA1];
      uint8_t *m = p->mem;
      uint16_t o = p->off;
      if(p->busy || !m || o + 1u >= p->size) { p->hi = 0; return 0; }
      p->hi = m[o + 1];
      if(card_fault == CARD_FAULT_BAP_ORDER) { p->off = (uint16_t)(o + 2); return m[o + 1]; }
      return m[o];
    }
    case R_DATA0 + 1: case R_DATA1 + 1: {
      struct bap *p = &bap[a == R_DATA1 + 1];
      if(card_fault != CARD_FAULT_BAP_ORDER) p->off = (uint16_t)(p->off + 2);
      return p->hi;
    }
  }
  return (a & 1) ? (uint8_t)(reg[a >> 1] >> 8) : (uint8_t)reg[a >> 1];
}

CARD_FAST void card_io_write(uint8_t a, uint8_t v)
{
  a &= 0x3F;
  card_stats.writes++;
  if(in_reset) return;
  if(!(a & 1)) { lo_byte[a] = v; return; }
  uint8_t r = (uint8_t)(a - 1);
  uint16_t w = (uint16_t)(lo_byte[r] | (v << 8));
  switch(r) {
    case R_CMD:
      reg[R_CMD >> 1] = w;
      cmd_pending = 1;                         /* the service side answers with EV_CMD */
      return;
    case R_EVACK:
      atomic_fetch_and_explicit(&evstat, (uint16_t)~w, memory_order_acq_rel);
      atomic_fetch_or_explicit(&acks, w, memory_order_release);
      return;
    case R_SELECT0: case R_SELECT1:
      bap[r == R_SELECT1].sel = w;
      return;
    case R_OFFSET0: case R_OFFSET1: {
      struct bap *p = &bap[r == R_OFFSET1];
      p->req = w & 0x0FFF;
      p->busy = 1;                             /* until card_service has found the buffer */
      return;
    }
    case R_DATA0: case R_DATA1: {
      struct bap *p = &bap[r == R_DATA1];
      uint8_t *m = p->mem;
      uint16_t o = p->off;
      if(!p->busy && m && o + 1u < p->size) { m[o] = (uint8_t)w; m[o + 1] = (uint8_t)(w >> 8); }
      p->off = (uint16_t)(o + 2);
      return;
    }
  }
  reg[r >> 1] = w;                             /* PARAM0-2, INTEN, SWSUPPORT... */
}

CARD_FAST uint8_t card_attr_read(uint16_t a)
{
  if(a == 0x3E0) return cor;
  /* The CIS: never read by either firmware (measured); a lone end tuple. */
  return 0xFF;
}

CARD_FAST void card_attr_write(uint16_t a, uint8_t v)
{
  if(a != 0x3E0) return;
  cor = v;
  cor_new = 1;                                 /* logged by card_service: no printf on core 1 */
}

/* --- RIDs ------------------------------------------------------------------- */

static struct rid *rid_find(uint16_t type, int create)
{
  for(int i = 0; i < NRID; i++) if(rids[i].type == type) return &rids[i];
  if(!create) return 0;
  for(int i = 0; i < NRID; i++) if(!rids[i].type) { rids[i].type = type; rids[i].len = 0; return &rids[i]; }
  return 0;
}

static void rid_set(uint16_t type, const void *d, unsigned n)
{
  struct rid *r = rid_find(type, 1);
  if(!r) return;
  if(n > RIDMAX) n = RIDMAX;
  memcpy(r->data, d, n);
  r->len = (uint16_t)n;
}

static void rid_word(uint16_t type, uint16_t v)
{
  uint8_t d[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
  rid_set(type, d, 2);
}

static void rid_words(uint16_t type, uint16_t a, uint16_t b, uint16_t c, uint16_t d4)
{
  uint8_t d[8] = { (uint8_t)a, (uint8_t)(a >> 8), (uint8_t)b, (uint8_t)(b >> 8),
                   (uint8_t)c, (uint8_t)(c >> 8), (uint8_t)d4, (uint8_t)(d4 >> 8) };
  rid_set(type, d, 8);
}

static void rid_defaults(void)
{
  memset(rids, 0, sizeof(rids));
  rid_set(0xFC01, mac, 6);                     /* own MAC: the rabbit's sn */
  rid_words(0xFD0B, 0x8013, 1, 1, 0);          /* NIC identity: a Prism 2.5 */
  rid_words(0xFD02, 0x0015, 1, 1, 1);          /* primary firmware 1.1.1 */
  rid_words(0xFD20, 0x001F, 1, 7, 6);          /* station firmware 1.7.6 */
  rid_word(0xFC00, 1);                         /* port type: BSS */
  rid_word(0xFC07, 2304);
  rid_word(0xFD40, 1);                         /* port status: disabled */
}

/* The PIC's desired SSID (FC02: length word, then up to 32 bytes). */
static void desired_ssid(char out[33])
{
  struct rid *r = rid_find(0xFC02, 0);
  unsigned n = 0;
  if(r && r->len >= 2) {
    n = (unsigned)(r->data[0] | (r->data[1] << 8));
    if(n > 32) n = 32;
    if(n > r->len - 2u) n = r->len - 2u;
    memcpy(out, r->data + 2, n);
  }
  out[n] = 0;
}

/* What the PIC reads while connected: the port status and the SSID it
 * asked for (echoed, whatever the house network is called: the rabbit's
 * own configuration page knows nothing of WPA), a BSSID, a quality. */
static void link_rids(void)
{
  if(link_up && card_fault != CARD_FAULT_NO_LINK_RID) {
    uint8_t ss[34] = { 0 };
    char s[33];
    static const uint8_t bssid[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x01 };
    desired_ssid(s);
    if(!s[0]) strcpy(s, "house");
    ss[0] = (uint8_t)strlen(s);
    memcpy(ss + 2, s, strlen(s));
    struct rid *pt = rid_find(0xFC00, 0);
    rid_word(0xFD40, pt && pt->len >= 2 && pt->data[0] == 3 ? 3 : 4);   /* connected: IBSS, or ESS */
    rid_set(0xFD41, ss, sizeof(ss));
    rid_set(0xFD42, bssid, 6);
    rid_words(0xFD43, 60, 30, 90, 0);
    rid_word(0xFD44, 11);
    rid_word(0xFD4D, 6);
  } else {
    rid_word(0xFD40, enabled ? 2 : 1);         /* searching, or disabled */
    rid_set(0xFD41, "\0\0", 2);
  }
}

/* --- frame buffers (service side only) ------------------------------------- */

static struct fid *fid_find(uint16_t f)
{
  for(int i = 0; i < NFID; i++) if(fids[i].used && fids[i].fid == f) return &fids[i];
  return 0;
}

static struct fid *fid_new(void)
{
  for(int i = 0; i < NFID; i++) if(!fids[i].used) {
    fids[i].used = 1;
    fids[i].fid = next_fid;
    next_fid = (uint16_t)(next_fid + 2);
    if(next_fid >= 0x0F00) next_fid = 0x0100;
    memset(fids[i].data, 0, FIDSIZE);
    return &fids[i];
  }
  return 0;
}

static void fid_free(uint16_t f)
{
  struct fid *b = fid_find(f);
  if(b) b->used = 0;
}

static void info_frame(uint16_t type, const uint8_t *body, unsigned n)
{
  struct fid *b = fid_new();
  uint16_t words = (uint16_t)(1 + (n + 1) / 2);
  if(!b) return;
  b->data[0] = (uint8_t)words; b->data[1] = (uint8_t)(words >> 8);
  b->data[2] = (uint8_t)type;  b->data[3] = (uint8_t)(type >> 8);
  memcpy(b->data + 4, body, n);
  reg[R_INFOFID >> 1] = b->fid;
  info_given = b->fid;
  card_stats.info++;
  atomic_fetch_or_explicit(&evstat, EV_INFO, memory_order_release);
}

/* --- frames ------------------------------------------------------------------- */

static const uint8_t snap[6] = { 0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00 };

/* A TX buffer as the PIC wrote it: data length at 44, the 802.3 header at
 * 46 (destination, source, length), the LLC/SNAP payload at 60. */
static void transmit(const uint8_t *b)
{
  static uint8_t eth[14 + FIDSIZE];
  unsigned len = (unsigned)(b[44] | (b[45] << 8));
  if(len > FIDSIZE - 60) len = FIDSIZE - 60;
  if(len < 8 || memcmp(b + 60, snap, 6)) { card_hal_log("card: TX not LLC/SNAP, %u bytes, dropped", len); return; }
  memcpy(eth, b + 46, 6);                      /* destination */
  memcpy(eth + 6, mac, 6);                     /* source: ours */
  memcpy(eth + 12, b + 66, 2);                 /* the type in the SNAP header */
  memcpy(eth + 14, b + 68, len - 8);
  card_stats.tx++;
  if(link_up) card_hal_tx(eth, 14 + len - 8);
}

void card_net_rx(const uint8_t *eth, unsigned len)
{
  struct fid *b;
  unsigned plen;
  if(!enabled || !link_up || len < 14) return;
  if(!(eth[0] & 1) && memcmp(eth, mac, 6)) return;         /* not ours, not group */
  if(rxq_n >= RXQ || !(b = fid_new())) { card_stats.rx_dropped++; return; }
  plen = len - 14 + 8;
  if(plen > FIDSIZE - 60) plen = FIDSIZE - 60;
  /* the Prism RX descriptor: 7 signal, 8 rate; the 802.11 header at 14
   * (data, from DS), then the 802.3 one at 44 */
  b->data[7] = 0x40;
  b->data[8] = 110;
  b->data[14] = 0x08; b->data[15] = 0x02;
  memcpy(b->data + 18, eth, 6);
  memcpy(b->data + 24, eth + 6, 6);
  memcpy(b->data + 30, eth + 6, 6);
  b->data[44] = (uint8_t)plen; b->data[45] = (uint8_t)(plen >> 8);
  memcpy(b->data + 46, eth, 6);
  memcpy(b->data + 52, eth + 6, 6);
  b->data[58] = (uint8_t)(plen >> 8); b->data[59] = (uint8_t)plen;
  memcpy(b->data + 60, snap, 6);
  memcpy(b->data + 66, eth + 12, 2);
  memcpy(b->data + 68, eth + 14, plen - 8);
  rxq[rxq_n++] = b->fid;
  card_stats.rx++;
}

void card_net_link(int up)
{
  house_link = up;
}

/* --- commands ----------------------------------------------------------------- */

static void command(void)
{
  uint16_t cmd = reg[R_CMD >> 1], code = cmd & 0x3F, p0 = reg[R_PARAM0 >> 1];
  uint16_t result = 0;
  card_stats.commands++;
  switch(code) {
    case 0x00:                                         /* INITIALIZE */
      enabled = 0; link_up = 0; link_told = 0; rxq_n = 0; rx_given = info_given = 0;
      memset(fids, 0, sizeof(fids));
      rid_defaults();
      card_hal_log("card: initialize");
      break;
    case 0x01: {                                       /* ENABLE */
      char s[33];
      desired_ssid(s);
      enabled = 1; link_up = 0; link_told = 0;
      link_rids();
      struct rid *pt = rid_find(0xFC00, 0);
      int port = pt && pt->len >= 2 ? pt->data[0] : 1;
      card_hal_log("card: enable, port type %d, the PIC asks for SSID \"%s\"", port, s);
      card_hal_join(s, port);
      break;
    }
    case 0x02:                                         /* DISABLE */
      enabled = 0; link_up = 0;
      link_rids();
      card_hal_leave();
      break;
    case 0x0A: {                                       /* ALLOCATE */
      struct fid *b = fid_new();
      if(b) { reg[R_ALLOCFID >> 1] = b->fid; atomic_fetch_or_explicit(&evstat, EV_ALLOC, memory_order_release); }
      else result = 0x7F;
      break;
    }
    case 0x0B: {                                       /* TRANSMIT */
      struct fid *b = fid_find(p0);
      if(b) transmit(b->data);
      reg[R_TXCFID >> 1] = p0;
      atomic_fetch_or_explicit(&evstat, EV_TX, memory_order_release);
      break;
    }
    case 0x11:                                         /* INQUIRE: no scan results to give */
      break;
    case 0x21:                                         /* ACCESS */
      if(cmd & 0x100) {                                /* write: the RID BAP1 filled */
        uint16_t words = (uint16_t)(scratch[1][0] | (scratch[1][1] << 8));
        unsigned n = words ? (words - 1u) * 2u : 0;
        if(n > RIDMAX) n = RIDMAX;
        rid_set(p0, scratch[1] + 4, n);
        if(p0 == 0xFC01 && n == 6) memcpy(mac, scratch[1] + 4, 6);
      } else if(!rid_find(p0, 0)) {
        result = 0x04;                                 /* unknown RID */
      }
      break;
    default:
      break;
  }
  reg[R_RESP0 >> 1] = 0;
  reg[R_STATUS >> 1] = (uint16_t)(code | (result << 8));
  cmd_pending = 0;
  atomic_fetch_or_explicit(&evstat, EV_CMD, memory_order_release);
}

/* An OFFSETn write: find what SELECTn names and clear the busy bit. */
static void seek(int n)
{
  struct bap *p = &bap[n];
  uint16_t sel = p->sel;
  uint8_t *m = 0;
  uint16_t size = 0;
  card_stats.seeks++;
  if(sel >= 0xFC00) {
    struct rid *r = rid_find(sel, 0);
    uint16_t words = (uint16_t)(1 + ((r ? r->len : 0) + 1) / 2);
    memset(scratch[n], 0, sizeof(scratch[n]));
    scratch[n][0] = (uint8_t)words; scratch[n][1] = (uint8_t)(words >> 8);
    scratch[n][2] = (uint8_t)sel;   scratch[n][3] = (uint8_t)(sel >> 8);
    if(r) memcpy(scratch[n] + 4, r->data, r->len);
    m = scratch[n]; size = sizeof(scratch[n]);
  } else {
    struct fid *b = fid_find(sel);
    if(b) { m = b->data; size = FIDSIZE; }
  }
  p->mem = m;
  p->size = size;
  p->err = m == 0;
  p->off = p->req;
  atomic_thread_fence(memory_order_release);
  p->busy = 0;
}

void card_reset_pin(int level)
{
  if(level) { in_reset = 1; return; }
  if(!in_reset) return;
  memset((void *)reg, 0, sizeof(reg));
  memset((void *)bap, 0, sizeof(bap));
  memset(fids, 0, sizeof(fids));
  atomic_store(&evstat, 0);
  atomic_store(&acks, 0);
  cmd_pending = 0; cor = 0; cor_new = 0;
  enabled = 0; link_up = 0; link_told = 0; rxq_n = 0; rx_given = info_given = 0;
  rid_defaults();
  in_reset = 0;
}

void card_init(const uint8_t m[6])
{
  memcpy(mac, m, 6);
  in_reset = 1;
  card_reset_pin(0);
}

void card_service(uint32_t now_ms)
{
  (void)now_ms;
  if(in_reset) return;
  if(cor_new) { cor_new = 0; card_hal_log("card: COR <- %02X (%s)", cor, (cor & 0x3F) ? "I/O mode" : "memory mode"); }
  uint16_t a = atomic_exchange_explicit(&acks, 0, memory_order_acq_rel);
  if((a & EV_INFO) && info_given) { fid_free(info_given); info_given = 0; }
  if((a & EV_RX) && rx_given) { fid_free(rx_given); rx_given = 0; }
  for(int n = 0; n < 2; n++) if(bap[n].busy) seek(n);
  if(cmd_pending) command();
  /* the link: the house network as the PIC must see it, and a LinkStatus
   * info frame on each change, as the Prism sends (the 1.4b reads it after
   * a loss: INFOFID in the link-down log) */
  int up = enabled && house_link;
  if(up != link_up) { link_up = up; link_rids(); }
  if(enabled && link_told != (link_up ? 1 : 2) && (link_up || link_told == 1) &&
     !info_given) {
    uint8_t d[2] = { link_up ? 1 : 2, 0 };
    link_told = link_up ? 1 : 2;
    card_hal_log("card: link status %d (%s)", d[0], link_up ? "connected" : "disconnected");
    info_frame(0xF200, d, 2);
  }
  if(rxq_n && !rx_given) {
    reg[R_RXFID >> 1] = rx_given = rxq[0];
    memmove(rxq, rxq + 1, (--rxq_n) * sizeof(rxq[0]));
    atomic_fetch_or_explicit(&evstat, EV_RX, memory_order_release);
  }
}
