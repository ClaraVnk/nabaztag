/*
 * main.c -- a native firmware for the Nabaztag v1 (2005): the application,
 * linked from APP_BASE behind the loader. Boot, log, LEDs, serial flash,
 * the Wi-Fi card joined, DHCP, DNS, the Terrier polled over HTTP, the ears
 * moved once, an offered image downloaded (update.c), the watchdog fed. No
 * interrupt anywhere: one loop polls everything, as Violet's firmware did,
 * so the emulator's PIC core (which has none) runs it as is.
 */
#include "board.h"

/* The header the loader and mkimage.py read: who this image is for and how
 * long it is (mkimage.py fills the length after the link). */
__code __at(APP_BASE + APP_HDR_OFF) struct app_hdr app_hdr = {
  { 'N', 'B', 'V', '1' }, 1, BOARD_ID, APP_VERSION, 0, 0, { 0, 0, 0 }
};

/* The configuration page of the serial flash (DESIGN.md, memory map): page
 * 0, "NAB1", a format byte, a boot counter. Nothing else is written yet. */
/* The configuration page (format 2, 2026-11-25): the boot count, and the
 * network and server frame 15 set from the Terrier, taken at the next boot;
 * empty, the build's SSID and SERVER_NAME. */
struct config { uint8_t magic[4]; uint8_t format; uint8_t pad; uint16_t boots; char ssid[33]; char server[48]; };
__data char net_ssid[33], net_server[48];

static void copy_code(__data char *to, const __code char *from, uint8_t room)
{
  while(*from && --room) *to++ = *from++;
  *to = 0;
}

static void copy_data(__data char *to, __data const char *from, uint8_t room)
{
  while(*from && --room) *to++ = *from++;
  *to = 0;
}

static void config_boot(void)
{
  struct config c;
  uint8_t density = flash_init();
  log_s("flash: ");
  if(density == 0x09) log_line("AT45DB081B");
  else if(density == 0x0B) log_line("AT45DB161");
  else { log_line("none"); return; }
  flash_read(PG_CONFIG, 0, (__data uint8_t *)&c, sizeof(c));
  if(c.magic[0] != 'N' || c.magic[1] != 'A' || c.magic[2] != 'B' || c.magic[3] != '1' || (c.format != 1 && c.format != 2)) {
    c.magic[0] = 'N'; c.magic[1] = 'A'; c.magic[2] = 'B'; c.magic[3] = '1';
    c.boots = 0;
    log_s("config: new page; ");
  }
  if(c.format != 2) { c.ssid[0] = 0; c.server[0] = 0; }   /* format 1 had neither */
  c.format = 2; c.pad = 0;
  c.ssid[32] = 0; c.server[47] = 0;
  if(c.ssid[0]) copy_data(net_ssid, c.ssid, 33); else copy_code(net_ssid, SSID, 33);
  if(c.server[0]) copy_data(net_server, c.server, 48); else copy_code(net_server, SERVER_NAME, 48);
  c.boots++;
  flash_write(PG_CONFIG, (__data const uint8_t *)&c, sizeof(c));
  flash_read(PG_CONFIG, 0, (__data uint8_t *)&c, sizeof(c));
  log_s("config: boot #"); log_dec(c.boots); log_nl();
  log_s("config: network "); log_str(net_ssid); log_s(", server "); log_str(net_server); log_nl();
  update_init();
}

/* The sound directory's autoplay: sound 0 at boot (tools/v1-audio-proof.sh). */
static void sound_boot(void)
{
  struct snd_dir d;
  flash_read(PG_SOUNDS, 0, (__data uint8_t *)&d, 6 + sizeof(d.s[0]));
  if(d.magic[0] != 'S' || d.magic[1] != 'N' || d.magic[2] != 'D' || d.magic[3] != '1' || !d.count || !d.autoplay) return;
  oki_play(d.s[0].page, d.s[0].length);
}

/* The bottom LED breathing at rest: violet until the Terrier says (frame 16,
 * the owner's colour on the rabbit's page; Clara, 2026-11-26). 0: dark. */
static uint16_t led_rest = LED_BOT_R | LED_BOT_B;
#define LED_REST led_rest
static uint16_t leds, net_leds, order_until, breath_at;
static uint8_t  breath = 0x7F, breath_up;
static uint8_t  ordered;
#ifdef LINK_ESP
static uint16_t key_bits = LEDS_NO_KEY; /* the adoption key's colours, while they are shown */
#define KEYED (key_bits != LEDS_NO_KEY)
#else
#define KEYED 0
#endif
#ifdef LINK_ESP
/* No server (2026-12-22; a Naboot rabbit's boot_noserver, in Clara's words
 * of what Nabazprout showed, 2026-11-19: "ventre + nez clignotent violet et
 * la respiration est verte"): the bridge says the Wi-Fi is up and no poll
 * was answered for two minutes. The nose and the belly's three LEDs blink
 * violet, the base breathes green, until a poll is answered. A Wi-Fi that
 * is down keeps the look it had (the base blue): a Wi-Fi problem still
 * looks like one. Not while asleep: the rabbit that lost its server in
 * the night stays as it was. */
#define NOSERVER_TICKS  (120 * TICKS_PER_S)
#define NOSERVER_ON     (LED_TOP_R | LED_TOP_B | LED_MR_R | LED_MR_B | LED_MID_R | LED_MID_B | LED_ML_R | LED_ML_B)
static uint8_t  noserver;               /* 1 lit, 2 dark: the blink's half */
static uint16_t served_at, blink_at;
#define NOSERVER noserver
#else
#define NOSERVER 0
#endif
#ifdef LINK_ESP
/* The nose (frame 17, 2026-12-22), as a tag's says "something waits for
 * you": the top LED in violet over whatever shows, a flash every two
 * seconds, or two. Not over LEDs the Terrier ordered, the key's colours,
 * "no server", nor asleep. */
uint8_t nose_mode;
static uint8_t  nose_step;
static uint16_t nose_at;
#endif
static void show(uint16_t on)
{
  net_leds = on;                        /* the network's LEDs, back after an order */
  if(ordered || KEYED) return;
  if(on != leds) { leds = on; leds_set(on); }
}

/* Frame 15: settings from the Terrier, type-length-value (1 the server, 2
 * the network), written to the configuration page; they take effect at the
 * next boot (DESIGN.md section 8). */
#ifndef LINK_ESP
/* The card's build only. Behind the bridge the server is the bridge's
 * page's, and changes there with the head button, as on Naboot (its review
 * of 2026-12-20); frame 15 would move the rabbit to another server on the
 * word of whoever answers a poll, and its network is not the PIC's to
 * know. Not taken there (2026-12-22). */
static struct { uint8_t type, len, n; char v[48]; uint8_t got_ssid, got_server; char ssid[33], server[48]; } f15;

void config_frame_byte(uint8_t c, uint8_t last)
{
  if(f15.type == 0) { f15.type = c; f15.len = 0xFF; }
  else if(f15.len == 0xFF) { f15.len = c; f15.n = 0; if(!c) f15.type = 0; }
  else {
    if(f15.n < sizeof(f15.v) - 1) f15.v[f15.n] = (char)c;
    if(++f15.n == f15.len) {
      f15.v[f15.n < sizeof(f15.v) ? f15.n : sizeof(f15.v) - 1] = 0;
      if(f15.type == 1) { copy_data(f15.server, f15.v, 48); f15.got_server = 1; }
      if(f15.type == 2) { copy_data(f15.ssid, f15.v, 33); f15.got_ssid = 1; }
      f15.type = 0;
    }
  }
  if(last) {
    struct config c;
    flash_read(PG_CONFIG, 0, (__data uint8_t *)&c, sizeof(c));
    if(f15.got_server) copy_data(c.server, f15.server, 48);
    if(f15.got_ssid) copy_data(c.ssid, f15.ssid, 33);
    c.format = 2;
    flash_write(PG_CONFIG, (__data const uint8_t *)&c, sizeof(c));
    log_s("config: set, network "); log_str(c.ssid); log_s(", server "); log_str(c.server); log_line(" (next boot)");
    f15.type = 0; f15.got_server = f15.got_ssid = 0;
  }
}
#endif

/* Frame 12: five LEDs, top first, each byte bit 0 R, 1 G, 2 B, for
 * `seconds` (0: ten), then the network's LEDs again. LED i's bits in
 * leds_set(): R 15-3i, B 14-3i, G 13-3i. */
/* Frame 16: one byte, bit 0 R, 1 G, 2 B, as each LED of frame 12. */
void leds_rest(uint8_t c)
{
  uint16_t want = (c & 1 ? LED_BOT_R : 0) | (c & 4 ? LED_BOT_B : 0) | (c & 2 ? LED_BOT_G : 0);
  if(want == led_rest) return;
  if(net_leds == led_rest) net_leds = want;    /* at rest: the new colour now */
  led_rest = want;
  if(!ordered) { leds = ~net_leds; show(net_leds); }
  log_s("leds: rest "); log_hex8(c); log_nl();
}

#ifdef LINK_ESP
/* The adoption key's colours (the bridge's 'S' since LINK_VERSION 3,
 * ../../v1-esp32/REBORN.md): while the key waits for its owner the five
 * LEDs show them, top first as frame 12, in place of the network's and of
 * the breath, for the owner to compare with the rabbit's page. 15 bits,
 * three a LED, the top one's highest; the page's palette: 0 red, 1 green,
 * 2 blue, 3 yellow, 4 cyan, 5 magenta, 6 white, 7 orange. Orange is red
 * and green with the green at half, by its dot correction (the page's
 * #ff8000; to be looked at on a real rabbit). LEDS_NO_KEY: the key is
 * confirmed, refused or gone, and the network's LEDs come back. */
#define KEY_ORANGE_G    0x40            /* of 0x7F */
void leds_key(uint16_t bits)
{
  /* a LED's three outputs, R B G as leds_set() has them */
  static const __code uint8_t pal[8] = { 4, 1, 2, 5, 3, 6, 7, 5 };
  uint16_t on = 0, dim = 0;
  uint8_t i, c;
  if(bits == key_bits) return;
  key_bits = bits;
  log_s("leds: key ");
  if(bits == LEDS_NO_KEY) {
    log_line("off");
    leds_dc(0, 0x7F);
    leds = ~net_leds;                   /* forces the write */
    show(net_leds);
    return;
  }
  log_hex8((uint8_t)(bits >> 8)); log_hex8((uint8_t)bits); log_nl();
  for(i = 0; i < 5; i++) {
    c = (uint8_t)(bits >> 12) & 7;
    bits <<= 3;
    on = (on << 3) | pal[c];
    dim <<= 3;
    if(c == 7) dim |= 1;
  }
  breath = 0x7F; breath_up = 0;         /* the breath stops; the loop must not undo the orange */
  ordered = 0;
  leds_dc(dim << 1, KEY_ORANGE_G);
  leds = on << 1; leds_set(leds);
}
#endif

void leds_order(__data const uint8_t *five, uint8_t seconds)
{
  uint16_t on;
  uint8_t i;
  /* The colours are what the owner is looking at; the Terrier holds a
   * rabbit whose key is pending and sends it no order anyway. */
  if(KEYED) return;
  /* seconds x 92 ticks, in shifts: the 16-bit multiply is a library
   * routine of 314 bytes. */
  on = seconds ? seconds : 10;
  order_until = ticks() + (on << 6) + (on << 4) + (on << 3) + (on << 2);
  on = 0;
  for(i = 0; i < 5; i++) {
    uint8_t sh = 15 - 3 * i;
    if(five[i] & 1) on |= (uint16_t)1 << sh;
    if(five[i] & 4) on |= (uint16_t)1 << (sh - 1);
    if(five[i] & 2) on |= (uint16_t)1 << (sh - 2);
  }
  ordered = 1;
  leds = on; leds_set(on);
  log_s("leds: ordered "); log_hex8((uint8_t)(on >> 8)); log_hex8((uint8_t)on); log_nl();
}

/* EEPROM 0x7C: the boots since the image was written (2 bytes), RCON at this
 * start, and RCON's TO bit seen (a watchdog reset). */
uint8_t boot_rcon;                         /* the first poll's rc= (net.c) */

static void boot_mark(void)
{
  uint16_t n;
  uint8_t rc = RCON;
  boot_rcon = rc;
  EEADRH = 0; EEADR = 0x7C; EECON1 = 0x01; n = EEDATA;
  EEADR = 0x7D; EECON1 = 0x01; n |= (uint16_t)EEDATA << 8;
  n = n == 0xFFFF ? 1 : n + 1;
  ee_put(0x7C, (uint8_t)n); ee_put(0x7D, (uint8_t)(n >> 8));
  ee_put(0x7E, rc);
  RCON |= 0x1F;                           /* TO, PD, POR, BOR set again: the next start shows its own */
}

void main(void)
{
  uint8_t r, last_net = 0xFF, join_r = 0xFF, reported = 0;
  uint16_t t0, last_report;
  uint16_t last_polls = 0;

  boot_mark();
  ADCON1 = 0x0E;                /* AN0 analog (the volume), the rest digital */
  CMCON = 0x07;                 /* comparators off */
  timer_init();
  uart_init();
  spi_init();
  /* The bus at Fosc/4 = 6 MHz, where Violet's 1.4b runs its three chips
   * (0x638A-0x6396: SSPCON1 = 0x20); ours ran them at Fosc/16, the one
   * thing v1-oki-timing.sh found different on the wire while Lazare played
   * every sound as noise (2026-11-30). The loader keeps its own Fosc/16
   * (common/flash.c), proven on the rabbit. The MSSP is disabled to change
   * its mode (DS39612 15.3.2). */
  SSPCON1 = 0x00;
  SSPCON1 = 0x20;
  ears_init();
  input_init();
  log_nl(); log_line("nabv1 native " FW_VERSION);
#ifdef APP_BROKEN
  for(;;) ;                     /* a test image that never feeds the watchdog (the loader's fallback proof) */
#endif
  show(LED_BOT_R);
  config_boot();
  oki_init();
  sound_boot();

  r = prism_init();
  if(r) { join_r = 0x80 | r; log_s("card: init error "); log_dec(r); log_nl(); }
  else {
    show(LED_BOT_B);
    r = prism_join(net_ssid);
    join_r = r;
    if(r) { log_s("card: join error "); log_dec(r); log_nl(); }
    else { log_s("card: joining "); log_str(net_ssid); log_nl(); }
  }
  net_init();
  t0 = last_report = ticks();

  for(;;) {
    clrwdt();
    /* 30 s without an association: what the card says goes to the EEPROM
     * (prism_report), for a rabbit with no readable serial log. */
    if(!(reported & 1) && !prism_link() && (uint16_t)(ticks() - t0) > 30 * TICKS_PER_S) {
      reported |= 1;
      prism_report(join_r);
    }
    /* Every step of the network into the EEPROM (net_report) at 40 s, then
     * every 40 s: Lazare's first try of it left nothing, the firmware never
     * ran 2 minutes in one go (2026-11-25). The boot count and the reset's
     * cause (RCON) are written once at the start, beside it. */
    if((uint16_t)(ticks() - last_report) > 40 * TICKS_PER_S) {
      last_report = ticks();
      net_report();
    }
    timer_poll();
    prism_poll();
    net_poll();
    ears_poll();
#ifdef LINK_ESP
    chor_poll();
#endif
    /* A fetched sound, once the ears are still; then the next poll at
     * once: it says what the sound did and brings the next one. */
    if(sound_poll()) net_poll_now();
    input_poll();
    input_volume_poll();
    if(ordered && (int16_t)(ticks() - order_until) >= 0) {
      ordered = 0;
      leds = ~net_leds;                 /* forces the write */
      show(net_leds);
    }
    /* At rest on the Terrier: everything dark but the bottom LED, violet,
     * breathing, as a v2's base (Clara, 2026-11-25: the network's green
     * progress stayed lit, all but one LED). An order lights at full. */
#ifdef LINK_ESP
    if(r == NET_READY && !noserver && !net_slept && (uint16_t)(ticks() - served_at) > NOSERVER_TICKS) {
      noserver = 2;
      log_line("leds: no server");
    }
    if(noserver && (uint16_t)(ticks() - blink_at) > MS_TO_TICKS(500)) {
      blink_at = ticks();
      noserver ^= 3;
      show(noserver == 1 ? NOSERVER_ON | LED_BOT_G : LED_BOT_G);
    }
    if((uint16_t)(ticks() - nose_at) > MS_TO_TICKS(250)) {
      uint16_t on = leds & ~(LED_TOP_R | LED_TOP_B);
      nose_at = ticks();
      nose_step = (nose_step + 1) & 7;
      if(nose_mode && !ordered && !KEYED && !noserver && !net_slept && net_leds == LED_REST
         && (nose_step == 0 || (nose_step == 2 && nose_mode == 2))) on |= LED_TOP_R | LED_TOP_B;
      if(on != leds && !ordered && !KEYED && !noserver) { leds = on; leds_set(on); }
    }
#endif
    if(KEYED) ;
    else if(((net_leds == LED_REST && LED_REST) || NOSERVER) && !ordered) {
      if((uint16_t)(ticks() - breath_at) > MS_TO_TICKS(40)) {
        breath_at = ticks();
        /* Plain steps: SDCC kept breath at 0x7F with the assignment inside
         * the test (the emulator, 2026-11-25). */
        if(breath_up) breath = breath + 3;
        else breath = breath - 3;
        if(breath >= 0x7C) breath_up = 0;
        if(breath <= 4) breath_up = 1;
        leds_breath(breath);
      }
    } else if(breath != 0x7F) { breath = 0x7F; breath_up = 0; leds_breath(0x7F); }

    r = net_state();
    if(r != last_net) {
      last_net = r;
#ifdef LINK_ESP
      noserver = 0; served_at = ticks();    /* two minutes from the Wi-Fi coming up */
#endif
      show(r == NET_DOWN ? (prism_link() ? LED_BOT_G : LED_BOT_B)
         : r == NET_DHCP ? LED_BOT_G
         : r == NET_DNS  ? (LED_BOT_G | LED_MID_G)
         :                 (LED_BOT_G | LED_MID_G | LED_ML_G | LED_MR_G));
    }
    if(polls_answered != last_polls) {
      last_polls = polls_answered;
#ifdef LINK_ESP
      noserver = 0; served_at = ticks();
#endif
      show(LED_REST);
      update_confirm();
      ears_go();
    }
    /* No Terrier: the ears look for their homes all the same. */
    if(!(reported & 2) && (uint16_t)(ticks() - t0) > 20 * TICKS_PER_S) { reported |= 2; ears_go(); }
  }
}
