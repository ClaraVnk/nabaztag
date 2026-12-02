/*
 * prism.c -- the PCMCIA Wi-Fi card, an Intersil Prism 2/2.5 (HFA384x) in I/O
 * mode on an 8-bit bus the PIC drives by hand.
 *
 * Read from: Violet's 1.4b bus routines as the emulator models them
 * (emulator/v1/prism.c: a 16-bit register is two byte accesses, the odd
 * (high) one acts; COR in attribute memory; commands, RIDs and frame buffers
 * through the BAPs; events polled in EVSTAT, never an interrupt), and the
 * Prism 2 programmer's model as hostap's hostap_hw.c / hfa384x.h describe
 * it (GPL, read, nothing copied: register offsets, command codes, the
 * TX/RX descriptors). The card does 802.11 itself: the host writes 802.3
 * frames whose payload is LLC/SNAP (RFC 1042), and gets the same back.
 */
#include "board.h"

#define R_CMD      0x00
#define R_PARAM0   0x02
#define R_STATUS   0x08
#define R_INFOFID  0x10
#define R_SELECT0  0x18
#define R_OFFSET0  0x1C
#define R_RXFID    0x20
#define R_ALLOCFID 0x22
#define R_SWSUPPORT0 0x28
#define R_EVSTAT   0x30
#define R_INTEN    0x32
#define R_EVACK    0x34
#define R_DATA0    0x36

#define EV_RX      0x0001
#define EV_TX      0x0002
#define EV_TXEXC   0x0004
#define EV_ALLOC   0x0008
#define EV_CMD     0x0010
#define EV_INFO    0x0080

#define CMD_INIT      0x0000
#define CMD_ENABLE    0x0001
#define CMD_ALLOC     0x000A
#define CMD_TX_RECLAIM 0x010B
#define CMD_ACCESS    0x0021
#define CMD_ACCESS_WR 0x0121

#define RID_PORTTYPE  0xFC00
#define RID_MAC       0xFC01
#define RID_SSID      0xFC02
#define RID_MAXLEN    0xFC07
#define RID_WEPFLAGS  0xFC28
#define RID_AUTH      0xFC2A
#define RID_TXRATES   0xFCB0
#define RID_STAID     0xFD20
#define RID_OWNCHAN   0xFC03
#define RID_SCALE     0xFC06
#define RID_BASICRATES 0xFC84
#define RID_FCB3      0xFCB3
#define RID_FCB4      0xFCB4
#define RID_GENERIC   0xFC48          /* an element for the association request (station firmware 1.7.0) */
#define RID_SSNMODE   0xFCBB          /* "SSN handling mode": WPA is the host's (1.7.0) */
#define INFO_LINK     0xF200

#define TX_BUF_BYTES  1600
#define WAIT_LOOPS    20000u         /* ~100 ms of register polling */

__data uint8_t our_mac[6];
static uint16_t txfid;
static uint8_t  linked;
static uint8_t  info_count;             /* info frames since the join (telemetry) */
static uint16_t info_last, link_last;   /* the last info type, the last LinkStatus */
/* prism_init's view, for the report: the card's registers before and after
 * INITIALIZE (Lazare 2026-11-25: the init itself failed, nothing more). */
static uint16_t init_diag[6];
/* frames, for the network report (Lazare associated and went no further,
 * 2026-11-25): received, refused by the card's status, sent, failed */
uint16_t rx_frames, rx_bad, tx_frames, tx_exc;
uint16_t rx_events, rx_bap_fail, ev_seen;
uint16_t tx_lost, tx_status_last, tx_cmd_status;
uint8_t  tx_head[16];                  /* the last frame handed to the card: dst, src, length, SNAP */   /* transmits never confirmed, the frame's status word, the command's STATUS */   /* EV_RX raised, its BAP refused, every EVSTAT bit seen */
uint16_t rx_status_last;

/* --- the bus ------------------------------------------------------------ */

/* Each strobe held eight instruction cycles, as Violet's firmware holds them
 * (eight NOPs, 0x376E-0x37FE in 1.4b): with one, Lazare's card never took an
 * INITIALIZE and read back 0001/0100/8000 (2026-11-25). */
#define hold() do { nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); } while(0)

static uint8_t rd8(uint8_t a)
{
  uint8_t v;
  CARD_DATA_TRIS = 0xFF;
  CARD_ADDR = a;
  CARD_IORD = 0;
  hold();
  v = CARD_DATA_IN;
  CARD_IORD = 1;
  return v;
}

static void wr8(uint8_t a, uint8_t v)
{
  CARD_ADDR = a;
  CARD_DATA_OUT = v;
  CARD_DATA_TRIS = 0;
  CARD_IOWR = 0;
  hold();
  CARD_IOWR = 1;
}

static uint16_t rd16(uint8_t r)
{
  uint8_t lo = rd8(r);
  return ((uint16_t)rd8(r + 1) << 8) | lo;
}

static void wr16(uint8_t r, uint16_t v)
{
  wr8(r, (uint8_t)v);
  wr8(r + 1, (uint8_t)(v >> 8));
}

static void attr_wr8(uint8_t a, uint8_t v)
{
  CARD_ADDR = a;
  CARD_DATA_OUT = v;
  CARD_DATA_TRIS = 0;
  CARD_WE = 0;
  hold();
  CARD_WE = 1;
}

/* Besides the bus, Violet's 1.4b drives three pins the emulator gives no
 * meaning to, measured with --trace-pins (2026-11-24): RG0 and RG3 low at
 * 3 ms, and RF4 low at 284 ms, 110 ms before its COR write. The card's
 * reset or power enable are likely among them; this firmware sets them the
 * same way and in the same order, and phase 2 reads the schematic. */
static void bus_init(void)
{
  CARD_IORD = 1; CARD_IOWR = 1; CARD_OE = 1; CARD_WE = 1;
  TRISE = 0;
  TRISFbits.TRISF5 = 0; TRISFbits.TRISF6 = 0; TRISFbits.TRISF7 = 0;
  TRISGbits.TRISG4 = 0;
  LATGbits.LATG0 = 0; LATGbits.LATG3 = 0;
  TRISGbits.TRISG0 = 0; TRISGbits.TRISG3 = 0;
  CARD_DATA_TRIS = 0xFF;
  delay_ms(100);
  LATFbits.LATF4 = 0; TRISFbits.TRISF4 = 0;
  delay_ms(100);
}

/* --- commands and BAPs -------------------------------------------------- */

static uint8_t wait_event(uint16_t bit)
{
  uint16_t n;
  for(n = 0; n < WAIT_LOOPS; n++) {
    if(rd16(R_EVSTAT) & bit) return 0;
    clrwdt();
  }
  return 1;
}

/* Returns the result code (STATUS bits 14..8), 0xFF on a timeout. */
static uint8_t cmd(uint16_t code, uint16_t p0)
{
  uint16_t st;
  wr16(R_PARAM0, p0);
  wr16(R_CMD, code);
  if(wait_event(EV_CMD)) return 0xFF;
  st = rd16(R_STATUS);
  wr16(R_EVACK, EV_CMD);
  return (uint8_t)((st >> 8) & 0x7F);
}

/* Select a buffer (FID or RID) in BAP n, at a byte offset; 0 when ready. */
static uint8_t bap_setup(uint8_t n, uint16_t sel, uint16_t off)
{
  uint16_t k, o;
  uint8_t rs = R_SELECT0 + 2 * n, ro = R_OFFSET0 + 2 * n;
  wr16(rs, sel);
  wr16(ro, off);
  for(k = 0; k < WAIT_LOOPS; k++) {
    o = rd16(ro);
    if(!(o & 0x8000)) return (o & 0x4000) ? 2 : 0;    /* busy clear; error bit */
  }
  return 1;
}

static uint16_t bap_rd(uint8_t n) { return rd16(R_DATA0 + 2 * n); }
static void bap_wr(uint8_t n, uint16_t v) { wr16(R_DATA0 + 2 * n, v); }

/* A RID read: words of its data land in buf (the length and type skipped). */
static uint8_t rid_read(uint16_t rid, __data uint16_t *buf, uint8_t words)
{
  uint16_t len;
  if(cmd(CMD_ACCESS, rid)) return 1;
  if(bap_setup(0, rid, 0)) return 2;
  /* Only the words the record holds (its length counts the type word):
   * past them the BAP gives stale bytes, and the first card report
   * (emulator, 2026-11-25) read the SSID record as an empty BSSID. */
  len = bap_rd(0);
  if(bap_rd(0) != rid) return 3;
  len = len ? len - 1 : 0;
  while(words--) *buf++ = len ? (len--, bap_rd(0)) : 0xFFFF;
  return 0;
}

static uint8_t rid_write(uint16_t rid, __data const uint16_t *buf, uint8_t words)
{
  if(bap_setup(0, rid, 0)) return 2;
  bap_wr(0, (uint16_t)(words + 1));
  bap_wr(0, rid);
  while(words--) bap_wr(0, *buf++);
  return cmd(CMD_ACCESS_WR, rid) ? 1 : 0;
}

static uint8_t rid_write1(uint16_t rid, uint16_t v)
{
  uint16_t w = v;
  return rid_write(rid, &w, 1);
}

/* --- init, join --------------------------------------------------------- */

uint8_t prism_init(void)
{
  uint16_t w[4];
  uint8_t r;
  bus_init();
  attr_wr8(0xE0, 0x01);                   /* COR: I/O mode, as Violet's firmware */
  delay_ms(50);                           /* (Violet: 0.2 s to INITIALIZE) */
  init_diag[0] = rd16(R_CMD); init_diag[1] = rd16(R_EVSTAT); init_diag[2] = rd16(R_SWSUPPORT0);
  r = cmd(CMD_INIT, 0);
  init_diag[3] = rd16(R_CMD); init_diag[4] = rd16(R_EVSTAT); init_diag[5] = rd16(R_STATUS);
  /* Interrupts off, as Violet writes them (INTEN 0000, v1-tx-compare.sh):
   * in I/O mode the card's IREQ is the READY pin, and ours never wrote it;
   * Lazare's card sent frames and never raised a receive (2026-11-25). */
  wr16(R_INTEN, 0);
  if(r) { log_s("card: init failed "); log_hex8(r); log_nl(); return 1; }
  if(rid_read(RID_MAC, w, 3)) { log_line("card: no MAC"); return 2; }
  our_mac[0] = (uint8_t)w[0]; our_mac[1] = (uint8_t)(w[0] >> 8);
  our_mac[2] = (uint8_t)w[1]; our_mac[3] = (uint8_t)(w[1] >> 8);
  our_mac[4] = (uint8_t)w[2]; our_mac[5] = (uint8_t)(w[2] >> 8);
  log_s("card: mac "); log_mac(our_mac); log_nl();
  /* No station-firmware read (FD20) here: Violet reads none, and ours is
   * to match Violet's set-up exactly until Lazare hears (2026-11-25). */
  if(cmd(CMD_ALLOC, TX_BUF_BYTES) || wait_event(EV_ALLOC)) { log_line("card: no txbuf"); return 3; }
  txfid = rd16(R_ALLOCFID);
  wr16(R_EVACK, EV_ALLOC);
  return 0;
}

uint8_t prism_join(__data const char *ssid)
{
  uint16_t w[17];
  uint8_t n = 0, i;
  __data uint8_t *b = (__data uint8_t *)(w + 1);
  for(i = 0; i < 32; i++) b[i] = 0;
  while(ssid[n] && n < 32) { b[n] = (uint8_t)ssid[n]; n++; }
  w[0] = n;
  /* What Violet's 1.4b writes, in its order and with its values (the
   * emulator's RID trace, 2026-11-25): on Lazare our first set (no FC03,
   * FC06, FC84, FCB3, FCB4; 2304 and automatic rates) never associated,
   * the belly stuck at blue. Copied as they are before anything is
   * simplified; FCB3 and FCB4 are undocumented. */
  if(rid_write1(RID_PORTTYPE, 1)) return 1;          /* BSS: an access point */
  if(rid_write(RID_SSID, w, 17)) return 2;
  if(rid_write1(RID_OWNCHAN, 0)) return 3;
  if(rid_write1(RID_SCALE, 3)) return 3;
  if(rid_write1(RID_MAXLEN, 1514)) return 3;
  if(rid_write1(RID_BASICRATES, 0x000F)) return 6;
  if(rid_write1(RID_TXRATES, 0x0001)) return 6;      /* 1 Mb/s, as Violet's */
  if(rid_write1(RID_FCB3, 0x000F)) return 6;
  if(rid_write1(RID_FCB4, 0x000F)) return 6;
  if(rid_write1(RID_AUTH, 1)) return 4;              /* open system */
#ifdef WPA2
  /* WPA2 is the host's work on this card, and only from station firmware
   * 1.7.0 (Lazare's came with 1.4.2: these two records do not exist there
   * and the join stops here, result 8). As Linux's hostap sets them up
   * (hostap_main.c hostap_set_encryption, hostap_hw.c prism2_setup_rids):
   * FC28 = privacy invoked, the host encrypts, the host decrypts, frames in
   * clear not excluded (the handshake's are); FCBB = 1; FC48 = the RSN
   * element the card puts in its association request, behind its length. */
  if(wpa_on) {
    if(rid_write1(RID_WEPFLAGS, 0x0091)) return 4;
    if(rid_write1(RID_SSNMODE, 1)) return 8;
    w[0] = 22;
    wpa_rsn(b);
    if(rid_write(RID_GENERIC, w, 12)) return 8;
    wpa_link();
  }
#endif
  /* No WEPFLAGS write: Violet writes none (its sequence ends at FC2A, then
   * ENABLE), and Lazare's card never sent a frame after ours (2026-11-25). */
  linked = 0;
  info_count = 0; info_last = 0; link_last = 0;
  return cmd(CMD_ENABLE, 0) ? 7 : 0;
}

#ifdef WPA2
/* On a WPA2 network the link is there once the keys are: until then only
 * the handshake's frames may go out. */
uint8_t prism_link(void) { return linked && (!wpa_on || wpa_keys); }
#else
uint8_t prism_link(void) { return linked; }
#endif

/* What the card says when it does not associate, kept in the PIC's data
 * EEPROM from 0x40 (the loader's key is at 0x00-0x1F), read back over ICSP:
 * Lazare's native firmware stayed at blue twice (2026-11-24/25) and the
 * rabbit has no readable serial log, so the card's own answers go where a
 * PICkit can read them (as v1-icsp/wifi-probe.py did). Written once.
 *   40 'C' 1          magic, format
 *   42 join result, info frames seen, last info type (2), last LinkStatus (2)
 *   48 FD40 port status (2)     4A FD4D current channel (2)
 *   4C FD42 current BSSID (6)   52 FD43 comms quality, signal, noise (6)
 *   58 FD41 current SSID: length then 8 bytes
 *   64 CMD, EVSTAT, SWSUPPORT0 before INITIALIZE; CMD, EVSTAT, STATUS after
 *   (2 bytes each). Join result 0x80 + n: prism_init failed at step n. */
uint8_t ee_get(uint8_t a)
{
  EEADRH = 0; EEADR = a; EECON1 = 0x01;   /* the data EEPROM, RD */
  return EEDATA;
}

void ee_put(uint8_t a, uint8_t v)
{
  EEADRH = 0; EEADR = a; EEDATA = v;
  EECON1 = 0x04;                          /* the data EEPROM, WREN */
  __asm__("movlw 0x55\n\tmovwf _EECON2\n\tmovlw 0xaa\n\tmovwf _EECON2\n\tbsf _EECON1, 1");
  while(EECON1 & 0x02) clrwdt();
  EECON1 = 0;
}

void ee_words(uint8_t a, __data const uint16_t *w, uint8_t n)
{
  while(n--) { ee_put(a++, (uint8_t)*w); ee_put(a++, (uint8_t)(*w >> 8)); w++; }
}

/* The link as the card sees it, associated (net_report, from `at`): FD42
 * the access point's BSSID (6), FD40 port status (2), FD41 the SSID's
 * length and first 8 bytes (10), and the MAC this firmware read and puts
 * in its frames (6). Lazare sent 81 frames and heard none (2026-11-25):
 * a MAC read in the wrong byte order would do exactly that. */
void prism_report_link(uint8_t at)
{
  uint16_t w[5];
  uint8_t i;
  for(i = 0; i < 5; i++) w[i] = 0xFFFF;
  rid_read(0xFD42, w, 3); ee_words(at, w, 3);
  w[0] = 0xFFFF; rid_read(0xFD40, w, 1); ee_words(at + 6, w, 1);
  for(i = 0; i < 5; i++) w[i] = 0xFFFF;
  rid_read(0xFD41, w, 5); ee_words(at + 8, w, 5);
  for(i = 0; i < 6; i++) ee_put(at + 18 + i, our_mac[i]);
}

void prism_report(uint8_t join_result)
{
  uint16_t w[6];
  uint8_t i;
  ee_put(0x40, 'C'); ee_put(0x41, 1);
  ee_put(0x42, join_result); ee_put(0x43, info_count);
  ee_words(0x44, &info_last, 1); ee_words(0x46, &link_last, 1);
  for(i = 0; i < 6; i++) w[i] = 0xFFFF;
  rid_read(0xFD40, w, 1); ee_words(0x48, w, 1);
  rid_read(0xFD4D, w, 1); ee_words(0x4A, w, 1);
  rid_read(0xFD42, w, 3); ee_words(0x4C, w, 3);
  rid_read(0xFD43, w, 3); ee_words(0x52, w, 3);
  rid_read(0xFD41, w, 5); ee_words(0x58, w, 5);
  ee_words(0x64, init_diag, 6);
#ifdef WPA2
  /* 70 the station firmware (FD20: id, variant, major, minor; WPA2 needs
   * 1.7.0). F4 the handshake: 'W', the card associated (it is then the
   * keys that are missing), the stages seen (1: message 1, 2: message 3
   * and the keys, 4: a group key), EAPOL frames, wrong MICs, frames
   * dropped. */
  for(i = 0; i < 4; i++) w[i] = 0xFFFF;
  rid_read(RID_STAID, w, 4); ee_words(0x70, w, 4);
  if(wpa_on) {
    ee_put(0xF4, 'W'); ee_put(0xF5, linked); ee_put(0xF6, wpa_stage);
    ee_put(0xF7, wpa_eapols); ee_put(0xF8, wpa_mic_bad); ee_put(0xF9, wpa_dropped);
  }
#endif
  log_line("card: report in EEPROM 0x40");
}

/* --- receiving: the frame in BAP1, read in order ------------------------ */

static uint16_t rx_pos, rx_end;
static uint8_t  rx_hi, rx_have_hi;

void rx_seek(uint16_t offset)
{
  bap_setup(1, rd16(R_RXFID), offset & 0xFFFE);
  rx_have_hi = 0;
  rx_pos = offset & 0xFFFE;
  if(offset & 1) rx_byte();
}

#ifdef WPA2
static uint8_t rx_crypt;                /* the reader decrypts (CCMP) what it reads */
static uint8_t rx_raw(void)
#else
uint8_t rx_byte(void)
#endif
{
  uint8_t v;
  if(rx_have_hi) { rx_have_hi = 0; v = rx_hi; }
  else {
    v = rd8(R_DATA0 + 2);                 /* the low byte: the word is loaded */
    rx_hi = rd8(R_DATA0 + 3);             /* the high byte: the BAP advances */
    rx_have_hi = 1;
  }
  rx_pos++;
  return v;
}

#ifdef WPA2
uint8_t rx_byte(void)
{
  uint8_t v = rx_raw();
  return rx_crypt ? ccm_dec(v) : v;
}
void rx_stream(__data uint8_t *dst, uint16_t n) { while(n--) *dst++ = rx_byte(); }
#endif

uint16_t rx_be16(void)
{
  uint8_t hi = rx_byte();
  return ((uint16_t)hi << 8) | rx_byte();
}

void rx_skip(uint16_t n) { while(n--) rx_byte(); }
void rx_bytes(__data uint8_t *dst, uint8_t n) { while(n--) *dst++ = rx_byte(); }
uint16_t rx_remaining(void) { return rx_end > rx_pos ? rx_end - rx_pos : 0; }

#ifdef WPA2
/* A frame on a WPA2 network. The card was told the host decrypts (FC28),
 * so the frame is as it came off the air: its 802.11 header in the
 * descriptor from offset 14 (frame control, duration, three addresses, the
 * sequence, the fourth address's place, the data length at 44), its body
 * at 60 -- for a protected frame the CCMP header (8), the ciphertext, the
 * MIC (8) (hostap_wlan.h struct hfa384x_rx_frame, hostap_hw.c
 * hostap_rx_skb). CCMP per IEEE 802.11-2016 12.5.3: the frame is read
 * twice, once whole to check its MIC and its packet number before a byte
 * of it is believed, once more for net.c's reader, which decrypts as it
 * goes (nothing is copied, a 1400-byte segment costs no RAM). */
static void wpa_rx(uint16_t fid)
{
  uint8_t fc0, fc1, i;
  uint16_t len, k;
  __data uint8_t *pn;
  if(bap_setup(1, fid, 14)) return;
  rx_have_hi = 0; rx_crypt = 0;
  fc0 = rx_raw(); fc1 = rx_raw();
  /* data, not a QoS or null subtype, from the DS, whole (no fragment) */
  if(fc0 != 0x08 || (fc1 & 0x07) != 0x02) return;
  rx_raw(); rx_raw();
  ccm_aad[1] = 22;
  ccm_aad[2] = 0x08; ccm_aad[3] = (fc1 & 0xC7) | 0x40;
  for(i = 4; i < 22; i++) ccm_aad[i] = rx_raw();     /* addresses 1, 2, 3 */
  if(rx_raw() & 0x0F) return;                        /* a fragment number */
  for(i = 0; i < 7; i++) rx_raw();
  len = rx_raw(); len |= (uint16_t)rx_raw() << 8;
  for(i = 0; i < 14; i++) rx_raw();
  rx_pos = 60;
  if(!(fc1 & 0x40)) {
    /* In clear: the handshake's frames before the keys, nothing after
     * (net_rx takes EAPOL only from a frame that was not decrypted). */
    if(wpa_keys) { wpa_dropped++; return; }
    rx_end = 60 + len;
    net_rx(len);
    return;
  }
  if(len < 16) return;
  /* the CCMP header: PN0 PN1 0 (ExtIV, key index) PN2 PN3 PN4 PN5 */
  for(i = 0; i < 6; i++) ccm_b0[2 + i] = ccm_aad[10 + i];
  ccm_b0[1] = 0;
  ccm_b0[13] = rx_raw(); ccm_b0[12] = rx_raw(); rx_raw(); i = rx_raw();
  ccm_b0[11] = rx_raw(); ccm_b0[10] = rx_raw(); ccm_b0[9] = rx_raw(); ccm_b0[8] = rx_raw();
  if(ccm_aad[4] & 1) {                               /* to a group: the group key */
    if(!wpa_gtk_id || (i >> 6) != wpa_gtk_id) return;
    aes_rk = wpa_rk_gtk; pn = wpa_rx_pn + 6;
  } else {
    if(!wpa_keys || (i >> 6)) return;
    aes_rk = wpa_rk_tk; pn = wpa_rx_pn;
  }
  /* a packet number not above the last accepted: a replay */
  for(i = 0; i < 6; i++) if(ccm_b0[8 + i] != pn[i]) break;
  if(i == 6 || ccm_b0[8 + i] < pn[i]) { wpa_dropped++; return; }
  len -= 16;
  ccm_b0[14] = (uint8_t)(len >> 8); ccm_b0[15] = (uint8_t)len;
  ccm_nomac = 0;
  ccm_begin();
  for(k = len; k; k--) ccm_dec(rx_raw());
  ccm_mic();
  for(i = 0; i < 8; i++) if(rx_raw() != ccm_x[i]) { wpa_mic_bad++; return; }
  for(i = 0; i < 6; i++) pn[i] = ccm_b0[8 + i];
  if(bap_setup(1, fid, 68)) return;
  rx_have_hi = 0; rx_pos = 68; rx_end = 68 + len;
  ccm_nomac = 1;
  ccm_begin();
  rx_crypt = 1;
  net_rx(len);
  rx_crypt = 0;
}
uint8_t rx_decrypted(void) { return rx_crypt; }
#endif

static void handle_rx(void)
{
  uint16_t fid = rd16(R_RXFID), status, len;
  rx_events++;
  if(bap_setup(1, fid, 0)) { rx_bap_fail++; goto done; }
  status = bap_rd(1);
  rx_frames++; rx_status_last = status;
#ifdef WPA2
  /* Bit 1 ("undecryptable") is not an error here: decrypting is ours. */
  if(wpa_on) { if(status & 0x0001) rx_bad++; else wpa_rx(fid); goto done; }
#endif
  if(status & 0x0003) { rx_bad++; goto done; }   /* FCS or other receive error */
  if(bap_setup(1, fid, 44)) goto done;
  rx_have_hi = 0;
  rx_pos = 44;
  len = rx_byte(); len |= (uint16_t)rx_byte() << 8;   /* data length, little-endian */
  rx_skip(14);                            /* the 802.3 header: dst, src, length */
  rx_end = 60 + len;
  net_rx(len);
done:
  wr16(R_EVACK, EV_RX);
}

static void handle_info(void)
{
  uint16_t fid = rd16(R_INFOFID), type;
  if(!bap_setup(1, fid, 0)) {
    bap_rd(1);                            /* length */
    type = bap_rd(1);
    info_count++; info_last = type;
    if(type == INFO_LINK) {
      uint16_t st = bap_rd(1);
      link_last = st;
      linked = st == 1;
#ifdef WPA2
      /* A new association: no key yet, and the access point's address,
       * which goes into every frame's header and into the PTK. */
      if(linked && wpa_on) {
        uint16_t w[3];
        wpa_link();
        rid_read(0xFD42, w, 3);
        for(type = 0; type < 3; type++) { wpa_bssid[2 * type] = (uint8_t)w[type]; wpa_bssid[2 * type + 1] = (uint8_t)(w[type] >> 8); }
      }
#endif
      log_s("card: link "); log_dec(st); log_line(linked ? " up" : " down");
    }
  }
  wr16(R_EVACK, EV_INFO);
}

void prism_poll(void)
{
  uint16_t ev = rd16(R_EVSTAT);
  ev_seen |= ev;
  if(ev & EV_INFO) handle_info();
  if(ev & EV_RX) handle_rx();
  if(ev & EV_TXEXC) { tx_exc++; log_line("card: tx exception"); wr16(R_EVACK, EV_TXEXC); }
  if(ev & EV_TX) wr16(R_EVACK, EV_TX);
}

/* --- transmitting: one buffer, reclaimed after each frame ---------------- */

#ifdef WPA2
/* The frame's bytes into BAP0 one at a time: the low byte waits, the high
 * one writes the word. */
static uint8_t tx_odd;
static void tx_put(uint8_t b) { wr8(R_DATA0 + tx_odd, b); tx_odd ^= 1; }

/* A frame on a WPA2 network: the descriptor carries our own 802.11 header
 * (TX control bit 3, as hostap_hw.c prism2_tx_80211: frame control,
 * address 1 the access point, address 3 the destination; the card fills
 * address 2 and the sequence number, which CCMP's additional data leaves
 * out or, for address 2, is ours anyway), and the body is CCMP's: header,
 * ciphertext, MIC. Before the keys, in clear: the handshake's frames. */
static void wpa_tx(__data const uint8_t *frame, uint16_t n)
{
  uint8_t i, prot = wpa_keys;
  uint16_t k = prot ? n + 16 : n;
  for(i = 0; i < 6; i++) bap_wr(0, 0);
  bap_wr(0, 0x0008);
  ccm_aad[1] = 22;
  ccm_aad[2] = 0x08; ccm_aad[3] = prot ? 0x41 : 0x01;     /* data, to the DS, protected */
  for(i = 0; i < 6; i++) { ccm_aad[4 + i] = wpa_bssid[i]; ccm_aad[10 + i] = our_mac[i]; ccm_aad[16 + i] = frame[i]; }
  tx_odd = 0;
  tx_put(ccm_aad[2]); tx_put(ccm_aad[3]); tx_put(0); tx_put(0);
  for(i = 4; i < 22; i++) tx_put(ccm_aad[i]);
  for(i = 0; i < 8; i++) tx_put(0);                        /* sequence, address 4 */
  tx_put((uint8_t)k); tx_put((uint8_t)(k >> 8));           /* data length */
  for(i = 0; i < 12; i++) tx_put(0);                       /* the 802.3 header: unused, but its length */
  tx_put((uint8_t)(k >> 8)); tx_put((uint8_t)k);
  frame += 14;
  if(prot) {
    i = 5;
    do { if(++wpa_tx_pn[i]) break; } while(i--);           /* the packet number, never used twice */
    ccm_b0[1] = 0;
    for(i = 0; i < 6; i++) { ccm_b0[2 + i] = our_mac[i]; ccm_b0[8 + i] = wpa_tx_pn[i]; }
    ccm_b0[14] = (uint8_t)(n >> 8); ccm_b0[15] = (uint8_t)n;
    aes_rk = wpa_rk_tk;
    ccm_nomac = 0;
    ccm_begin();
    tx_put(wpa_tx_pn[5]); tx_put(wpa_tx_pn[4]); tx_put(0); tx_put(0x20);
    tx_put(wpa_tx_pn[3]); tx_put(wpa_tx_pn[2]); tx_put(wpa_tx_pn[1]); tx_put(wpa_tx_pn[0]);
    while(n--) tx_put(ccm_enc(*frame++));
    ccm_mic();
    for(i = 0; i < 8; i++) tx_put(ccm_x[i]);
  } else while(n--) tx_put(*frame++);
  if(tx_odd) tx_put(0);
}
#endif

void prism_tx(__data const uint8_t *frame, uint16_t len)
{
  uint8_t i;
  uint16_t n;
  for(i = 0; i < 16; i++) tx_head[i] = i < len ? frame[i] : 0;
  if(bap_setup(0, txfid, 0)) { log_line("card: tx bap"); return; }
#ifdef WPA2
  if(wpa_on) { wpa_tx(frame, len - 14); goto send; }
#endif
  for(i = 0; i < 6; i++) bap_wr(0, 0);    /* status .. retry/rate */
  bap_wr(0, 0x0000);                      /* tx_control: 802.3 frame, no TX events, as Violet
                                             (v1-tx-compare.sh: Violet 0000, ours was 0006;
                                             Lazare sent 39 frames, heard none, 2026-11-25) */
  for(i = 0; i < 15; i++) bap_wr(0, 0);   /* the 802.11 header: the card's job */
  bap_wr(0, len - 14);                    /* data length, little-endian */
  for(n = 0; n + 1 < len; n += 2) bap_wr(0, (uint16_t)frame[n] | ((uint16_t)frame[n + 1] << 8));
  if(n < len) bap_wr(0, frame[n]);
#ifdef WPA2
send:
#endif
  if(cmd(CMD_TX_RECLAIM, txfid)) { log_line("card: tx cmd"); return; }
  tx_frames++;
  /* With no TX events asked for, the reclaimed buffer comes back as an
   * Alloc event; the next frame waits for it (or the emulator's TX). */
  if(wait_event(EV_ALLOC | EV_TX | EV_TXEXC)) { tx_lost++; log_line("card: tx lost"); }
  else if(rd16(R_EVSTAT) & EV_ALLOC) wr16(R_EVACK, EV_ALLOC);
  /* What the card wrote on the frame (its status word, then the transmit
   * command's own STATUS): Lazare's card never signalled a frame out
   * (2026-11-25). */
  tx_cmd_status = rd16(R_STATUS);
  if(!bap_setup(0, txfid, 0)) tx_status_last = bap_rd(0);
}
