/*
 * oki.c -- the OKI ML2870A: Violet's register sequence, measured on the
 * emulator's bus log of the 1.4b firmware (2026-11-24, tools/v1-audio-proof.sh)
 * and read in its code (v1-icsp/IMPROVEMENTS.md section 3). The chip has no
 * public datasheet: every value here is Violet's, nothing is understood
 * beyond what the names in IMPROVEMENTS.md say.
 *
 *   bus:   the MSSP at Fosc/4 = 6 MHz for the three chips (main.c), SMP 1
 *          around the OKI's chip select
 *   clock: CCP1 PWM on RC2 at Fosc/4 = 6 MHz (Timer2 prescaler 1, PR2 0,
 *          duty 2 of 4 ticks)
 *   boot:  the 19 register writes below, in Violet's order, with its two
 *          pauses (2 ms after 41, 40 ms after 45); then the sound switch,
 *          read as Violet reads it before its start-up jingle: the MIDI
 *          side on (31 <- 01, 10 ms, 29 <- 02), AN0, and off again
 *          (45, 31, 29 <- 00)
 *   play:  63 <- attenuation, 39 <- 05, 45 <- 00 (the program's VOL); then
 *          45 <- 01, 35 <- rate (3: 8 kHz, 6: 16 kHz, 7: 32 kHz), 29 <- 01,
 *          33 <- 01, 10 ms; then for each burst: 29 <- 00, register 01 then
 *          up to 64 data bytes in one chip select (a burst never crosses a
 *          serial flash page), 29 <- 01; a burst goes when the IRQ line on
 *          RB2 is high; at the end, once register 06 bit 0 is set,
 *          45 <- 00, 33 <- 00, 29 <- 00. Register 31 stays 00 while the
 *          ADPCM plays, as in Violet's.
 *
 * What ../../emulator/tools/v1-oki-timing.sh found on 2026-11-30, the
 * register log of the tone and its bytes being Violet's already and Lazare
 * playing noise: our bus ran at Fosc/16 (1.5 MHz, Violet's 6 MHz); the boot
 * table went out without Violet's two pauses; each sound played with the
 * MIDI side left on (31 = 01, where Violet's has 00: 0x1FE4 is its MIDI
 * start, not the ADPCM's); and delay_ms(10) is "until the next 10.92 ms
 * tick", anything from 0 to 10 ms. All four are Violet's now. Lazare then
 * played with exactly the pace the emulator foretold (21:29, sp= 227
 * bursts, 226 waits, 143 ticks) and still as noise: none of the four was
 * the whole cause, and the bytes themselves are checked next (sc=: the
 * CRC below, sound.c, common/flash.c).
 *
 * The data bytes go to the chip as they are in the file; the nibble order
 * the real ML2870A wants is not settled (IMPROVEMENTS.md #1), so a flag
 * swaps the nibbles of every byte: OKI_SWAP_NIBBLES at build time today, a
 * configuration bit when the page exists. The emulator's OKI is a register
 * log; with --oki-fifo it models a FIFO (an assumption, said as such in
 * ../../emulator/v1/README.md) so the pace can be read too.
 */
#include "board.h"

#ifdef LINK_ESP
#define CHOR_POLL() chor_poll()
#else
#define CHOR_POLL()
#endif

static const __code uint8_t boot_regs[][2] = {
  { 0x11, 0x21 }, { 0x13, 0x00 }, { 0x15, 0x01 }, { 0x19, 0x1D }, { 0x17, 0x00 }, { 0x17, 0x08 },
  { 0x57, 0x00 }, { 0x55, 0xFF }, { 0x41, 0x00 }, { 0x43, 0xFF }, { 0x45, 0x00 },
  { 0x63, 0x0F }, { 0x37, 0x00 }, { 0x39, 0x19 }, { 0x67, 0xCB }, { 0x25, 0x40 }, { 0x21, 0xC0 },
  { 0x23, 0x01 }, { 0x35, 0x03 }
};

/* The OKI is read with the input sampled at the END of the bit (SSPSTAT
 * SMP 1), the serial flash in the middle (SMP 0): Violet's 1.4b sets SMP at
 * start-up (0x639A) and clears it only around the flash's chip select on
 * RB4 (0x1D62/0x1DE8, 0x1E00/0x1E78). Ours read everything with SMP 0, and
 * Lazare played every encoding as noise (2026-11-30) where Violet's
 * firmware, on the same rabbit, spoke. */
#define OKI_SEL()   do { SSPSTATbits.SMP = 1; OKI_CS = 0; } while(0)
#define OKI_DESEL() do { OKI_CS = 1; SSPSTATbits.SMP = 0; } while(0)

static void oki_wr(uint8_t reg, uint8_t v)
{
  OKI_SEL();
  spi_xfer(reg); spi_xfer(v);
  OKI_DESEL();
}

static uint8_t oki_rd(uint8_t reg)
{
  uint8_t v;
  OKI_SEL();
  spi_xfer(reg); v = spi_xfer(0);
  OKI_DESEL();
  return v;
}

/* Milliseconds counted on TMR1 (6 MHz, 6000 counts each), as exact as
 * Violet's loop at 0x1884: delay_ms() waits for ticks of 10.92 ms, so its
 * "10 ms" is anything from 0 to 10.9 ms, and the chip's pauses were not
 * kept (2026-11-30). */
static uint16_t tmr1_now(void)
{
  uint8_t lo = TMR1L;           /* RD16: reading the low byte latches the high one */
  return ((uint16_t)TMR1H << 8) | lo;
}

static void oki_ms(uint8_t ms)
{
  uint16_t until = tmr1_now();
  while(ms--) {
    until += 6000;
    while((int16_t)(tmr1_now() - until) < 0) timer_poll();
    clrwdt();
  }
}

/* The attenuation register 0x63 takes for each position of the sound
 * switch. Violet's programs set VOL 255 and a master volume of 0, 160 or
 * 200 (Sylvain Huet's demo.vasm); the firmware multiplies them, keeps the
 * high byte and writes (0xFF - volume) >> 4 (0x0110, 0x1FBC): 0F, 06, 03.
 * Only its start-up jingle plays at 00. Ours played every sound at 00 on
 * Lazare, whose switch reads raw FD/FE in every position and was taken for
 * "loud" (input.c had Violet's two upper bands the wrong way round): Clara,
 * 2026-11-30, "painfully loud". */
/* 2026-11-30, later: the Terrier's program for a v1 plays with no VOL of
 * its own, so under Violet's firmware a sound keeps the start-up jingle's
 * volume: C8 on "normal", register 63 at 03 (0x5FFA). That is what Clara
 * hears from Violet's on Lazare and finds cleaner than ours at 06: both
 * positions are 03 now, and 00 (the jingle's "loud") stays out. */
static const __code uint8_t att[3] = { 0x0F, 0x03, 0x03 };
static uint8_t oki_level;       /* the switch at the last start: 0 silent, 1 normal, 2 loud */
#ifdef LINK_ESP
/* The volume the owner set on the Terrier (frame 18, 2026-12-22): the
 * value of register 63 for the sounds, 03 (the loudest we ever play, the
 * switch's own) to 0F; FF: none set. A v1 had its three-position switch
 * and nothing else. The switch on silent still silences. */
uint8_t oki_att = 0xFF;
#endif

void oki_init(void)
{
  uint8_t i;
  TRISCbits.TRISC2 = 0;
  TRISBbits.TRISB2 = 1;         /* the OKI's IRQ: room in its FIFO */
  PR2 = 0;
  CCPR1L = 0;
  CCP1CON = 0x2C;               /* PWM, the duty's two low bits = 2 */
  T2CON = 0x04;                 /* on, prescaler 1 */
  /* Violet's 1.4b (0x63B0-0x63D2), the clock already running: RA1 high
   * 10 ms, low a few microseconds, high, and 50 ms before the first
   * register. Ours released it after the whole boot low and wrote the
   * registers 2 ms later. */
  OKI_RST = 1;
  oki_ms(10);
  OKI_RST = 0;
  nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop();
  OKI_RST = 1;
  oki_ms(50);
  /* The table, with the two pauses Violet's 0x1F48 makes in it: 2 ms after
   * the ninth pair (41 <- 00), 40 ms after the eleventh (45 <- 00). */
  for(i = 0; i < sizeof(boot_regs) / 2; i++) {
    oki_wr(boot_regs[i][0], boot_regs[i][1]);
    if(i == 8) oki_ms(2);
    if(i == 10) oki_ms(40);
  }
  /* The sound switch, where Violet's reads it for its jingle (0x5FDE):
   * 0x200A (45, 31, 29 <- 00), 0x1FE4 (45 <- 00, 31 <- 01, 10 ms,
   * 29 <- 02), the switch, and 0x200A again. 0x1FE4 is the MIDI side's
   * start (0x03BC): ours ran it before every ADPCM sound and left 31 at 01
   * for the whole sound, where Violet's plays with 00. So the switch is
   * read here, once: a move counts from the next start-up. */
  oki_wr(0x45, 0x00); oki_wr(0x31, 0x00); oki_wr(0x29, 0x00);
  oki_wr(0x45, 0x00); oki_wr(0x31, 0x01); oki_ms(10); oki_wr(0x29, 0x02);
  oki_level = input_volume_read();
  oki_wr(0x45, 0x00); oki_wr(0x31, 0x00); oki_wr(0x29, 0x00);
}

/* CRC-16/CCITT-FALSE, a byte at a time (board.h):
 *   crc = (crc >> 8) | (crc << 8); crc ^= b; crc ^= (uint8_t)crc >> 4;
 *   crc ^= crc << 12; crc ^= (crc & 0xFF) << 5; */
uint16_t crc_v;
/* The same sum a byte at a time on its two halves: the 16-bit shifts by 12
 * and by 5 above were loops on this PIC, and with the rest of a sound's
 * byte they cost 62 microseconds where the line brings one every 87
 * (2026-12-22: a sound came in at 6 kB a second, the chip plays 8). */
void crc_add(uint8_t b)
{
  uint8_t x = (uint8_t)(crc_v >> 8) ^ b;
  x ^= x >> 4;
  crc_v = ((uint16_t)(uint8_t)((uint8_t)crc_v ^ (uint8_t)(x << 4) ^ (uint8_t)(x >> 3)) << 8)
        | (uint8_t)(x ^ (uint8_t)(x << 5));
}

/* What the last sound did, for the next poll's sp= (net.c; Clara,
 * 2026-11-26: "aucun des tests sons ne fonctionne sur lazare", and the
 * rabbit has no serial line to read): oki_last 1 played to the end, 2 the
 * switch on silent, 3 the download cut short, 4 refused (size); the bursts
 * sent, and how many found the FIFO never saying "room" (a time-out). */
uint8_t  oki_last;
uint16_t oki_bursts, oki_stalls;
/* The pace, measured (2026-11-30: 0 stalls and still noise): bursts that
 * found the IRQ line low and waited, and the play's length in ticks of
 * 10.92 ms (the tone is 1.5 s: about 137 ticks if the FIFO sets the pace). */
uint16_t oki_waits, oki_ticks;

/* An "Audi" file in the serial flash from page `page`: 16-byte header (byte
 * 8 gives the rate), the ADPCM from offset 16, `length` data bytes. */
void oki_play(uint16_t page, uint32_t length)
{
  uint8_t  buf[64], n, i, rate;
  uint16_t off = 16;
  /* The switch on silent is the rabbit's silent mode: nothing plays
   * (Clara, 2026-11-25: "le mode silencieux de lazare (matériel) est
   * ignoré"). */
  oki_bursts = 0; oki_stalls = 0; oki_waits = 0; oki_ticks = 0;
  if(oki_level == 0) { log_line("oki: silent (sound switch)"); oki_last = 2; return; }
  /* The program's VOL, as Violet's 0x1FBC writes it: the attenuation, the
   * ADPCM volume, and 45 <- 00 as long as nothing plays (0x1F9A). */
#ifdef LINK_ESP
  oki_wr(0x63, oki_att <= 0x0F ? oki_att : att[oki_level]);
#else
  oki_wr(0x63, att[oki_level]);
#endif
  oki_wr(0x39, 0x05); oki_wr(0x45, 0x00);
  flash_read(page, 8, &rate, 1);
  rate = rate == 0x1F ? 3 : rate == 0x7D ? 7 : 6;
  log_s("oki: play "); log_dec((uint16_t)length); log_s(" B rate "); log_dec(rate); log_nl();
  oki_ticks = ticks();
  /* Violet's start (0x217E), and nothing else before it. */
  oki_wr(0x45, 0x01); oki_wr(0x35, rate); oki_wr(0x29, 0x01); oki_wr(0x33, 0x01);
  oki_ms(10);
  while(length) {
    uint16_t room = flash_page_size - off;
    n = room < 64 ? (uint8_t)room : 64;
    if(length < n) n = (uint8_t)length;
    flash_read(page, off, buf, n);
    off += n; length -= n;
    if(off == flash_page_size) { off = 0; page++; }
    /* Room in the FIFO: the OKI's IRQ line, RB2, high. Violet's 1.4b polls
     * that pin before each burst (0x0776 -> 0x2292: btfsc PORTB,2) and
     * reads register 0x06 only once everything is sent, to stop when its
     * bit 0 says the chip is done (0x07A6 -> 0x03C0 -> stopADPCM 0x21CA).
     * Ours waited for that bit before every burst: once the reads were
     * right (SMP, 2026-11-30) the FIFO ran dry between bursts and Lazare
     * played a loud robot, then noise. */
    /* ears_poll() between bursts: an ear pushed or turning while a sound
     * plays is still stopped on time (a blocked one restarts a 1.4b in
     * ~200 ms; the sound plays from inside the network's receive). */
    ears_poll(); CHOR_POLL();
    { uint16_t k; for(k = 0; k < 50000 && !PORTBbits.RB2; k++) { clrwdt(); timer_poll(); if(!(k & 63)) { ears_poll(); CHOR_POLL(); } }
      if(k) oki_waits++;
      if(k == 50000) oki_stalls++; }
    timer_poll();
    oki_bursts++;
    oki_wr(0x29, 0x00);
    OKI_SEL();
    spi_xfer(0x01);
    for(i = 0; i < n; i++) {
#ifdef OKI_SWAP_NIBBLES
      spi_xfer((uint8_t)((buf[i] << 4) | (buf[i] >> 4)));
#else
      spi_xfer(buf[i]);
#endif
    }
    OKI_DESEL();
    oki_wr(0x29, 0x01);
    clrwdt();
  }
  /* The tail still in the FIFO plays out: stop when register 0x06 bit 0
   * says the chip is done, as Violet does, not on the last byte sent. */
  { uint16_t k; for(k = 0; k < 60000 && !(oki_rd(0x06) & 1); k++) { clrwdt(); timer_poll(); if(!(k & 63)) { ears_poll(); CHOR_POLL(); } } }
  oki_ticks = ticks() - oki_ticks;
  oki_wr(0x45, 0x00); oki_wr(0x33, 0x00); oki_wr(0x29, 0x00);    /* Violet's stop, 0x21CA */
  oki_last = 1;
  log_s("oki: done, "); log_dec(oki_bursts); log_s(" bursts, "); log_dec(oki_waits);
  log_s(" waited, "); log_dec(oki_ticks); log_line(" ticks");
}

#ifdef LINK_ESP
/*
 * A sound played while it is still arriving (2026-12-22, Lazare: a sound
 * taken by the rabbit at 22:45:17 and a long silence before its first
 * note). Behind the bridge the line brings 6 kB a second where the chip
 * plays 8: fetched whole, then played, a minute of sound was a minute of
 * silence first. sound.c starts the chip once what is still to come will
 * be in before the chip asks for it; from then on the chip is fed from
 * wherever the firmware waits:
 *
 *   0  the line is silent (between two reads, between two bytes of an
 *      answer being used): the ring filled from the serial flash, the
 *      chip given all it has room for;
 *   1  inside a read of the line: ONE short step, STEP bytes from the
 *      flash to the ring or from the ring to the chip. The receiver holds
 *      two bytes and nothing is interrupt-driven (esp.c): at 115,200 a
 *      step must end before a third byte is whole, 174 microseconds;
 *   2  the serial flash programs a page: it cannot be read, the chip is
 *      fed from the ring alone. The ring, filled to the brim before a
 *      page is written (32 ms), covers the 20 ms a page may take.
 *
 * The chip is never stopped or started again under a sound: if it runs
 * dry (register 06 bit 0 with nothing left to give it) it is left as it
 * is, counted (sf=), and fed again once sound.c says enough is in.
 */
#define RING      256           /* its two indexes are bytes: they wrap by themselves */
#define STEP      8
static uint8_t  ring[RING];
static uint8_t  r_in, r_out;
static uint16_t r_n;
static uint16_t s_page, s_off;  /* the next data byte in the flash */
static uint32_t s_left;         /* data bytes in the flash, not yet in the ring */
uint8_t  oki_streaming, oki_held;
uint16_t oki_first, oki_dry, oki_lead;
uint32_t oki_fed;

static void ring_fill(uint8_t n)
{
  uint16_t room = flash_page_size - s_off;
  if(room < n) n = (uint8_t)room;
  if(s_left < n) n = (uint8_t)s_left;
  flash_read_open(s_page, s_off);
  s_off += n; s_left -= n; r_n += n;
  while(n--) ring[r_in++] = spi_xfer(0xFF);
  FLASH_CS = 1;
  if(s_off == flash_page_size) { s_off = 0; s_page++; }
}

static void ring_feed(uint8_t n)
{
  oki_bursts++;
  oki_fed += n;
  r_n -= n;
  oki_wr(0x29, 0x00);
  OKI_SEL();
  spi_xfer(0x01);
  while(n--) {
#ifdef OKI_SWAP_NIBBLES
    spi_xfer((uint8_t)((ring[r_out] << 4) | (ring[r_out] >> 4)));
#else
    spi_xfer(ring[r_out]);
#endif
    r_out++;
  }
  OKI_DESEL();
  oki_wr(0x29, 0x01);
}

uint8_t oki_silent(void) { return oki_level == 0; }

uint8_t oki_stream_begin(uint16_t page)
{
  uint8_t rate;
  if(oki_level == 0) return 0;
  oki_bursts = 0; oki_stalls = 0; oki_waits = 0; oki_dry = 0; oki_fed = 0;
  r_in = 0; r_out = 0; r_n = 0; s_left = 0; oki_held = 0;
  s_page = page; s_off = 16;
  oki_wr(0x63, oki_att <= 0x0F ? oki_att : att[oki_level]);
  oki_wr(0x39, 0x05); oki_wr(0x45, 0x00);
  flash_read(page, 8, &rate, 1);
  rate = rate == 0x1F ? 3 : rate == 0x7D ? 7 : 6;
  log_s("oki: play as it comes, rate "); log_dec(rate); log_nl();
  oki_ticks = ticks();
  oki_wr(0x45, 0x01); oki_wr(0x35, rate); oki_wr(0x29, 0x01); oki_wr(0x33, 0x01);
  oki_ms(10);
  oki_streaming = 1;
  return 1;
}

void oki_stream_more(uint32_t n) { s_left += n; }

void oki_pump(uint8_t where)
{
  if(!oki_streaming || oki_held) return;
  if(where == 1) {
    if(r_n && PORTBbits.RB2) ring_feed(r_n < STEP ? (uint8_t)r_n : STEP);
    else if(r_n <= RING - STEP && s_left && flash_idle()) ring_fill(STEP);
    return;
  }
  /* timer_poll() at each turn: an answer's bytes, the ring filled, the
   * chip fed and a page written are more than a tick (10.92 ms) between
   * two of the main loop's, and a tick not seen is lost: a dance under
   * its tune ran 21 ms late after 8 s (v1-reborn-scenes-proof.sh). */
  for(;;) {
    timer_poll();
    if(where == 0) while(r_n < RING && s_left && flash_idle()) { ring_fill(RING - r_n < 64 ? (uint8_t)(RING - r_n) : 64); timer_poll(); }
    if(!r_n || !PORTBbits.RB2) break;
    ring_feed(r_n < 64 ? (uint8_t)r_n : 64);
  }
  /* Nothing left to give and the chip empty: the sound overtook its own
   * download. Left alone until sound.c lets it go on. */
  if(where == 0 && !r_n && !s_left && (oki_rd(0x06) & 1)) {
    oki_held = 1; oki_dry++;
    log_line("oki: dry, waits for more");
  }
}

void oki_stream_end(void)
{
  uint16_t k;
  oki_held = 0;
  while(!flash_idle()) { oki_pump(2); clrwdt(); timer_poll(); }
  while(r_n || s_left) {
    ears_poll(); chor_poll();
    for(k = 0; k < 50000 && !PORTBbits.RB2; k++) { clrwdt(); timer_poll(); if(!(k & 63)) { ears_poll(); chor_poll(); } }
    if(k) oki_waits++;
    if(k == 50000) oki_stalls++;
    timer_poll();
    if(r_n <= RING - 64 && s_left) ring_fill(64);
    ring_feed(r_n < 64 ? (uint8_t)r_n : 64);
    clrwdt();
  }
  for(k = 0; k < 60000 && !(oki_rd(0x06) & 1); k++) { clrwdt(); timer_poll(); if(!(k & 63)) { ears_poll(); chor_poll(); } }
  oki_ticks = ticks() - oki_ticks;
  oki_wr(0x45, 0x00); oki_wr(0x33, 0x00); oki_wr(0x29, 0x00);
  oki_streaming = 0;
  oki_last = 1;
  log_s("oki: done, "); log_dec(oki_bursts); log_s(" bursts, "); log_dec(oki_dry);
  log_s(" dry, "); log_dec(oki_ticks); log_line(" ticks");
}
#endif

