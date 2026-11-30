/*
 * oki.c -- the OKI ML2870A: Violet's register sequence, measured on the
 * emulator's bus log of the 1.4b firmware (2026-11-24, tools/v1-audio-proof.sh)
 * and read in its code (v1-icsp/IMPROVEMENTS.md section 3). The chip has no
 * public datasheet: every value here is Violet's, nothing is understood
 * beyond what the names in IMPROVEMENTS.md say.
 *
 *   clock: CCP1 PWM on RC2 at Fosc/4 = 6 MHz (Timer2 prescaler 1, PR2 0,
 *          duty 2 of 4 ticks)
 *   boot:  the 22 register writes below, in Violet's order
 *   play:  45 <- 01, 35 <- rate (3: 8 kHz, 6: 16 kHz, 7: 32 kHz), 29 <- 01,
 *          33 <- 01, 10 ms; then for each burst: 29 <- 00, register 01 then
 *          up to 64 data bytes in one chip select (a burst never crosses a
 *          serial flash page: Violet's page cache did not, and the bytes
 *          and burst lengths are compared with its log), 29 <- 01; the FIFO
 *          status (register 06, bit 0) is read before each burst; at the
 *          end 33 <- 00, 29 <- 00.
 *
 * The data bytes go to the chip as they are in the file; the nibble order
 * the real ML2870A wants is not settled (IMPROVEMENTS.md #1), so a flag
 * swaps the nibbles of every byte: OKI_SWAP_NIBBLES at build time today, a
 * configuration bit when the page exists. The emulator's OKI is a register
 * log whose FIFO status is always "room": the proof is the sequence and the
 * bytes, not the pace.
 */
#include "board.h"

static const __code uint8_t boot_regs[][2] = {
  { 0x11, 0x21 }, { 0x13, 0x00 }, { 0x15, 0x01 }, { 0x19, 0x1D }, { 0x17, 0x00 }, { 0x17, 0x08 },
  { 0x57, 0x00 }, { 0x55, 0xFF }, { 0x41, 0x00 }, { 0x43, 0xFF }, { 0x45, 0x00 },
  { 0x63, 0x0F }, { 0x37, 0x00 }, { 0x39, 0x19 }, { 0x67, 0xCB }, { 0x25, 0x40 }, { 0x21, 0xC0 },
  { 0x23, 0x01 }, { 0x35, 0x03 }, { 0x45, 0x00 }, { 0x31, 0x00 }, { 0x29, 0x00 }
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
  delay_ms(10);
  OKI_RST = 0;
  nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop(); nop();
  OKI_RST = 1;
  delay_ms(50);
  for(i = 0; i < sizeof(boot_regs) / 2; i++) oki_wr(boot_regs[i][0], boot_regs[i][1]);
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
  /* The volume wheel at its lowest is the rabbit's silent mode: nothing
   * plays (Clara, 2026-11-25: "le mode silencieux de lazare (matériel) est
   * ignoré"; it was only read and reported). */
  {
    /* The three-way sound switch, as Violet's 1.4b sets it before a sound
     * (0x5FE6 -> 0x1FBC: level 0, 1, 2 -> volume 0x00, 0xC8, 0xFF, written
     * as the attenuation (0xFF - volume) >> 4 to 0x63, then 0x39 <- 5):
     * silent, normal, loud. */
    static const uint8_t att[3] = { 0x0F, 0x03, 0x00 };
    uint8_t lvl;
    /* The chip's power-up, then the switch, as Violet's 0x5FDE: 0x200A
     * (0x31 <- 0, 0x29 <- 0), 0x1FE4 (0x31 <- 1, 10 ms, 0x29 <- 2). */
    oki_wr(0x31, 0x00); oki_wr(0x29, 0x00);
    oki_wr(0x31, 0x01); delay_ms(10); oki_wr(0x29, 0x02);
    lvl = input_volume_read();
    oki_bursts = 0; oki_stalls = 0; oki_waits = 0; oki_ticks = 0;
    if(lvl == 0) {
      oki_wr(0x29, 0x00); oki_wr(0x31, 0x00);
      log_line("oki: silent (sound switch)"); oki_last = 2; return;
    }
    oki_wr(0x63, att[lvl]); oki_wr(0x39, 0x05);
  }
  flash_read(page, 8, &rate, 1);
  rate = rate == 0x1F ? 3 : rate == 0x7D ? 7 : 6;
  log_s("oki: play "); log_dec((uint16_t)length); log_s(" B rate "); log_dec(rate); log_nl();
  oki_ticks = ticks();
  oki_wr(0x45, 0x01); oki_wr(0x35, rate); oki_wr(0x29, 0x01); oki_wr(0x33, 0x01);
  delay_ms(10);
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
    { uint16_t k; for(k = 0; k < 50000 && !PORTBbits.RB2; k++) { clrwdt(); timer_poll(); }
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
  { uint16_t k; for(k = 0; k < 60000 && !(oki_rd(0x06) & 1); k++) { clrwdt(); timer_poll(); } }
  oki_ticks = ticks() - oki_ticks;
  oki_wr(0x33, 0x00); oki_wr(0x29, 0x00);
  oki_last = 1;
  log_line("oki: done");
}
