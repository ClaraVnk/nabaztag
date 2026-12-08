/**
 * @file board.c
 * @brief Ports, timers, UART, ADC and the SPI bus of the Nabaztag v1.
 *
 * Pins (Newbaztag doc/components.md, checked against what the firmware does):
 *   RB0 head button       RB1 flash RDY/BUSY     RB2 OKI IRQ
 *   RB3/RB4 flash /CS (the two Newbaztag pages disagree; both are watched)
 *   RA2 OKI /CS   RA1 OKI /RST   RB5 TLC5922 XLAT   RA5 TLC5922 MODE
 *   RC3 SCK  RC4 SDI  RC5 SDO     RC6/RC7 UART1 (9600, the firmware's log)
 *   RA4/T0CKI ear 1 sensor (TMR0 counts it), RC0/T13CKI ear 2 (TMR3)
 *   RF0/RD1 and RF2/RF3 ear motors (L293D)
 *   PORTE address, PORTD data, RF7 /IORD, RG4 /IOWR, RF5 /OE, RF6 /WE: the
 *   PCMCIA Wi-Fi card, an 8-bit bus the firmware drives by hand (0x3E7C).
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "board.h"

struct board B;

uint64_t board_ms(void) { return B.pic.cycles / (CYCLES_HZ / 1000); }

void board_log(const char *fmt, ...)
{
  va_list ap;
  printf("[%8llu ms] ", (unsigned long long)board_ms());
  va_start(ap, fmt);
  vprintf(fmt, ap);
  va_end(ap);
  putchar('\n');
  fflush(stdout);
}

/* --- ports --------------------------------------------------------------- */

static int port_of(uint16_t a, int *kind)
{
  if(a >= SFR_PORTA && a <= SFR_PORTG) { *kind = 0; return a - SFR_PORTA; }
  if(a >= SFR_LATA && a <= SFR_LATG)   { *kind = 1; return a - SFR_LATA; }
  if(a >= SFR_TRISA && a <= SFR_TRISG) { *kind = 2; return a - SFR_TRISA; }
  return -1;
}

static uint8_t pins(int p)
{
  return (uint8_t)((B.lat[p] & ~B.tris[p]) | (B.in[p] & B.tris[p]));
}

#define PIN(p, b)  ((pins(p) >> (b)) & 1)

#define CARD_SETTLE 4      /* instruction cycles a strobe is held before the card answers */

static void strobe_short(const char *what)
{
  if(B.short_strobes++ < 8)
    board_log("card: %s strobe too short, the card ignores it (pc %05X)", what, B.pic.pc);
}

static void pins_changed(int p, uint8_t before, uint8_t after)
{
  uint8_t fell = before & ~after, rose = ~before & after;

  if(B.trace_pins && (fell | rose))
    board_log("pins %c: %02X -> %02X  (pc %05X)", 'A' + p, before, after, B.pic.pc);

  if(p == PF && ((fell | rose) & 0x0F))
    board_log("motor pins RF3..0: %X -> %X (pc %05X)", before & 0x0F, after & 0x0F, B.pic.pc);
  /* The card answers only a strobe held long enough: Violet's firmware
   * holds each for eight NOPs (0x376E-0x37FE, 0.8 us at 10 MIPS); ours held
   * one and Lazare's card never took its INITIALIZE (2026-11-25), while the
   * emulator answered at once. A read's data now shows on PORTD only
   * CARD_SETTLE cycles after the fall, and a write strobe shorter than that
   * is dropped, both said. */
  if(p == PF) {
    if(fell & 0x80) { B.strobe_at[0] = B.pic.cycles; B.read_value = prism_io_read(B.lat[PE]); B.read_pending = 1; B.in[PD] = 0xFF; }
    if(fell & 0x20) { B.strobe_at[0] = B.pic.cycles; B.read_value = prism_attr_read(B.lat[PE]); B.read_pending = 1; B.in[PD] = 0xFF; }
    if(fell & 0x40) B.strobe_at[2] = B.pic.cycles;
    if((rose & 0xA0) && B.read_pending) { strobe_short("read"); B.read_pending = 0; }
    if(rose & 0x40) {
      if(B.pic.cycles - B.strobe_at[2] >= CARD_SETTLE) prism_attr_write(B.lat[PE], B.lat[PD]);
      else strobe_short("attribute write");
    }
  }
  if(p == PG && (fell & 0x10)) B.strobe_at[3] = B.pic.cycles;
  if(p == PG && (rose & 0x10)) {
    if(B.pic.cycles - B.strobe_at[3] >= CARD_SETTLE) prism_io_write(B.lat[PE], B.lat[PD]);
    else strobe_short("write");
  }
  if(p == PB && (rose & 0x20)) spi_latch();                    /* XLAT */
  if((p == PB && ((fell | rose) & 0x18)) || (p == PA && ((fell | rose) & 0x04)))
    spi_select();
}

/* --- timers -------------------------------------------------------------- */

static void timers(unsigned cyc)
{
  uint8_t *ram = B.pic.ram;
  uint8_t t1con = ram[SFR_T1CON], t2con = ram[SFR_T2CON];

  if((t1con & 0x01) && !(t1con & 0x02)) {             /* TMR1 on, Fosc/4 */
    unsigned pre = 1u << ((t1con >> 4) & 3);
    B.t1_frac += cyc;
    while(B.t1_frac >= pre) {
      B.t1_frac -= pre;
      if(++B.tmr1 == 0) ram[SFR_PIR1] |= 0x01;
    }
  }
  if(t2con & 0x04) {                                  /* TMR2 on */
    static const unsigned pres[4] = { 1, 4, 16, 16 };
    unsigned pre = pres[t2con & 3];
    B.t2_frac += cyc;
    while(B.t2_frac >= pre) {
      B.t2_frac -= pre;
      if(B.tmr2 == ram[SFR_PR2]) { B.tmr2 = 0; ram[SFR_PIR1] |= 0x02; }
      else B.tmr2++;
    }
  }
}

/* The ear sensors are the timers' external clocks; the motor model calls
 * this for each slot that passes the photo-sensor. */
void board_ear_pulse(int ear)
{
  if(ear == 0 && (B.pic.ram[SFR_T0CON] & 0xA0) == 0xA0) B.tmr0++;
  if(ear == 1 && (B.pic.ram[SFR_T3CON] & 0x03) == 0x03) B.tmr3++;
}

/* --- the clocks the OKI lives on ----------------------------------------- */

/* One SPI bit in instruction cycles (DS39612 table 15-1, SSPM): Fosc/4 is
 * one cycle, Fosc/16 four, Fosc/64 sixteen, TMR2/2 two Timer2 periods. */
unsigned board_sck_cycles(void)
{
  static const unsigned pres[4] = { 1, 4, 16, 16 };
  switch(B.pic.ram[SFR_SSPCON1] & 0x0F) {
    case 0: return 1;
    case 1: return 4;
    case 2: return 16;
    case 3: return 2u * (B.pic.ram[SFR_PR2] + 1u) * pres[B.pic.ram[SFR_T2CON] & 3];
  }
  return 1;                             /* slave and I2C modes: not on this board */
}

/* The CCP1 PWM on RC2, the OKI's master clock: period (PR2 + 1) x 4 Tosc x
 * the Timer2 prescaler, high for CCPR1L:CCP1CON<5:4> x Tosc x the prescaler
 * (DS39612 16.4). 0 when the PWM is off, Timer2 stopped or RC2 an input. */
unsigned board_mclk_hz(unsigned *duty_pct)
{
  static const unsigned pres[4] = { 1, 4, 16, 16 };
  uint8_t *ram = B.pic.ram;
  unsigned pre = pres[ram[SFR_T2CON] & 3];
  unsigned period = (ram[SFR_PR2] + 1u) * 4u * pre;                /* in Tosc */
  unsigned high = (((unsigned)ram[SFR_CCPR1L] << 2) | ((ram[SFR_CCP1CON] >> 4) & 3u)) * pre;
  if(duty_pct) *duty_pct = high >= period ? 100 : high * 100 / period;
  if((ram[SFR_CCP1CON] & 0x0C) != 0x0C || !(ram[SFR_T2CON] & 0x04) || (B.tris[PC] & 0x04)) return 0;
  return FOSC_HZ / period;
}

/* --trace-clocks: the registers that set the SPI bus and the OKI's clock,
 * each time one changes, with the cycle and the PC. Violet's 1.4b and the
 * native firmware sent the OKI the same bytes and Lazare played noise with
 * ours (2026-11-30): what differed was not in the register log. */
static void clocks_trace(uint16_t a, uint8_t v)
{
  static const uint16_t regs[6] = { SFR_SSPSTAT, SFR_SSPCON1, SFR_T2CON, SFR_PR2, SFR_CCP1CON, SFR_CCPR1L };
  static const char *names[6] = { "SSPSTAT", "SSPCON1", "T2CON", "PR2", "CCP1CON", "CCPR1L" };
  int i;
  unsigned duty, hz;
  for(i = 0; i < 6; i++) if(regs[i] == a) break;
  if(i == 6) return;
  if(i == 0) v &= 0xC0;                 /* SMP, CKE: the rest is status */
  if(i == 1) v &= 0x3F;                 /* not WCOL, SSPOV */
  if((B.clk_seen >> i) & 1 && B.clk_shadow[i] == v) return;
  B.clk_seen |= 1 << i;
  B.clk_shadow[i] = v;
  if(i < 2)
    board_log("clocks: %s <- %02X: SPI %s, SMP %d CKE %d CKP %d, SCK %u kHz (cycle %llu, pc %05X)", names[i], v,
              (B.pic.ram[SFR_SSPCON1] & 0x20) ? "on" : "off", (B.pic.ram[SFR_SSPSTAT] >> 7) & 1,
              (B.pic.ram[SFR_SSPSTAT] >> 6) & 1, (B.pic.ram[SFR_SSPCON1] >> 4) & 1,
              CYCLES_HZ / 1000 / board_sck_cycles(), (unsigned long long)B.pic.cycles, B.pic.pc);
  else {
    hz = board_mclk_hz(&duty);
    board_log("clocks: %s <- %02X: RC2 PWM %u kHz, duty %u %% (cycle %llu, pc %05X)", names[i], v,
              hz / 1000, duty, (unsigned long long)B.pic.cycles, B.pic.pc);
  }
}

/* --- SFR hooks ----------------------------------------------------------- */

/* UART1's rate: Fosc / (16 or 64) / (SPBRG1 + 1), BRGH choosing. */
unsigned board_uart_baud(void)
{
  return (unsigned)(4 * CYCLES_HZ / ((B.pic.ram[SFR_TXSTA1] & 0x04) ? 16 : 64) / (B.pic.ram[SFR_SPBRG1] + 1u));
}

static unsigned byte_cycles(void)
{
  unsigned baud = board_uart_baud();
  return baud ? (unsigned)(10 * CYCLES_HZ / baud) : 1;
}

/* Bytes from the bridge, one every ten bit times from `after_ms` on. */
void board_uart_to_pic(const uint8_t *p, unsigned n, double after_ms)
{
  uint64_t start = B.pic.cycles + (uint64_t)(after_ms * CYCLES_HZ / 1000) + byte_cycles();
  if(B.rx_head == B.rx_tail) B.rx_next_at = start;
  while(n--) {
    B.rx_queue[B.rx_head] = *p++;
    B.rx_head = (B.rx_head + 1) % sizeof(B.rx_queue);
  }
}

/* The bytes that are whole by now into the receiver: two fit, the third
 * finds it full and is lost, with OERR set until CREN is cleared (DS39612
 * 16.2.2). Called whenever the firmware looks at the receiver. */
static void uart_rx_pump(void)
{
  while(B.rx_head != B.rx_tail && B.pic.cycles >= B.rx_next_at) {
    uint8_t c = B.rx_queue[B.rx_tail];
    B.rx_tail = (B.rx_tail + 1) % sizeof(B.rx_queue);
    B.rx_next_at += byte_cycles();
    if(!(B.pic.ram[SFR_RCSTA1] & 0x10)) continue;               /* CREN off: deaf */
    if(B.pic.ram[SFR_RCSTA1] & 0x02) continue;                  /* overrun: deaf until cleared */
    if(B.rx_count == 2) {
      B.pic.ram[SFR_RCSTA1] |= 0x02;
      B.rx_overruns++;
      board_log("uart: receive overrun, a byte from the bridge lost (%u so far) at pc %05X", B.rx_overruns, B.pic.pc);
      continue;
    }
    B.rx_fifo[B.rx_count++] = c;
  }
}

static uint8_t sfr_read(struct pic18 *pic, uint16_t a)
{
  int kind, p = port_of(a, &kind);

  if(p >= 0 && p < NPORTS) {
    if(kind == 0) return pins(p);
    if(kind == 1) return B.lat[p];
    return B.tris[p];
  }
  switch(a) {
    case SFR_TMR0L: B.tmr0h_buf = (uint8_t)(B.tmr0 >> 8); return (uint8_t)B.tmr0;
    case SFR_TMR0H: return B.tmr0h_buf;
    case SFR_TMR1L:
      if(pic->ram[SFR_T1CON] & 0x80) B.tmr1h_buf = (uint8_t)(B.tmr1 >> 8);
      return (uint8_t)B.tmr1;
    case SFR_TMR1H:
      return (pic->ram[SFR_T1CON] & 0x80) ? B.tmr1h_buf : (uint8_t)(B.tmr1 >> 8);
    case SFR_TMR3L:
      if(pic->ram[SFR_T3CON] & 0x80) B.tmr3h_buf = (uint8_t)(B.tmr3 >> 8);
      return (uint8_t)B.tmr3;
    case SFR_TMR3H:
      return (pic->ram[SFR_T3CON] & 0x80) ? B.tmr3h_buf : (uint8_t)(B.tmr3 >> 8);
    case SFR_TMR2: return B.tmr2;
    case SFR_PIR1:
      if(B.esp) {
        uart_rx_pump();
        return (uint8_t)((pic->ram[a] & ~0x30) | (B.rx_count ? 0x20 : 0) | (pic->cycles >= B.tx_free_at ? 0x10 : 0));
      }
      return (uint8_t)(pic->ram[a] | 0x10);                      /* TXIF: always room */
    case SFR_TXSTA1:
      if(B.esp) return (uint8_t)((pic->ram[a] & ~0x02) | (pic->cycles >= B.tx_free_at ? 0x02 : 0));
      return (uint8_t)(pic->ram[a] | 0x02);                      /* TRMT */
    case SFR_RCREG1:
      if(B.esp) {
        uint8_t v;
        uart_rx_pump();
        if(!B.rx_count) return 0;
        v = B.rx_fifo[0]; B.rx_fifo[0] = B.rx_fifo[1]; B.rx_count--;
        return v;
      }
      return pic->ram[a];
    case SFR_RCSTA1:
      if(B.esp) uart_rx_pump();
      return pic->ram[a];
    case SFR_SSPBUF: pic->ram[SFR_SSPSTAT] &= (uint8_t)~1; B.spi_unread = 0; return pic->ram[a];
  }
  return pic->ram[a];
}

void board_uart_line(uint8_t c);
void esp_from_pic(uint8_t c);

static void uart_tx(uint8_t c)
{
  /* With a bridge on the line, at the bridge's rate: every byte is the
   * bridge's, which hands back what is log. At another rate (the loader's
   * 9600) the bridge hears noise, and the log is printed as before. */
  if(B.esp) {
    B.tx_free_at = B.pic.cycles + byte_cycles();
    if(board_uart_baud() > 100000) { esp_from_pic(c); return; }
  }
  board_uart_line(c);
}

void board_uart_line(uint8_t c)
{
  if(c == '\r') return;
  if(c == '\n' || B.line_len >= sizeof(B.line) - 1) {
    B.line[B.line_len] = 0;
    board_log("uart: %s", B.line);
    B.line_len = 0;
    if(c == '\n') return;
  }
  B.line[B.line_len++] = (char)((c >= 0x20 && c < 0x7F) ? c : '.');
}

static void sfr_write(struct pic18 *pic, uint16_t a, uint8_t v)
{
  int kind, p = port_of(a, &kind);

  if(p >= 0 && p < NPORTS) {
    uint8_t before = pins(p);
    if(kind == 2) B.tris[p] = v; else B.lat[p] = v;
    pic->ram[SFR_PORTA + p] = pins(p);
    pins_changed(p, before, pins(p));
    return;
  }
  if(B.trace_clocks) clocks_trace(a, v);
  switch(a) {
    case SFR_TMR0L: B.tmr0 = (uint16_t)((B.tmr0h_buf << 8) | v); return;
    case SFR_TMR0H: B.tmr0h_buf = v; return;
    case SFR_TMR1L: B.tmr1 = (uint16_t)((B.tmr1 & 0xFF00) | v); return;
    case SFR_TMR1H: B.tmr1 = (uint16_t)((B.tmr1 & 0x00FF) | (v << 8)); return;
    case SFR_TMR3L: B.tmr3 = (uint16_t)((B.tmr3 & 0xFF00) | v); return;
    case SFR_TMR3H: B.tmr3 = (uint16_t)((B.tmr3 & 0x00FF) | (v << 8)); return;
    case SFR_TMR2: B.tmr2 = v; return;
    case SFR_TXREG1: uart_tx(v); return;
    case SFR_RCSTA1:
      /* OERR is the receiver's: kept while CREN stays set, cleared with it */
      pic->ram[a] = (uint8_t)((v & ~0x02) | ((v & 0x10) ? (pic->ram[a] & 0x02) : 0));
      return;
    /* The data EEPROM (1 KB, DS39612 section 7), for the Wi-Fi card probe
     * (v1-icsp/wifi-probe.py, 2026-11-24): a write takes WREN, then 55h and
     * AAh on EECON2 right before WR, as the datasheet demands; it lands at
     * once (the real one takes ~4 ms) and is logged. Neither Violet
     * firmware touches it. */
    case SFR_EECON2:
      B.ee_unlock = (v == 0x55) ? 1 : (B.ee_unlock == 1 && v == 0xAA) ? 2 : 0;
      return;
    case SFR_EECON1:
      if((v & 0x01) && !(v & 0xC0)) {       /* RD: a data EEPROM byte, at once */
        unsigned at = ((pic->ram[SFR_EEADRH] & 3u) << 8) | pic->ram[SFR_EEADR];
        pic->ram[SFR_EEDATA] = B.eeprom[at];
        v &= (uint8_t)~0x01;
        pic->ram[SFR_EECON1] = v;
      }
      if(v & 0x02) {                        /* WR: start a write */
        /* The row or block written is the one TBLPTR points at when WR is
         * set (DS39612 6.5, DS39646 6.5), not the last TBLWT's: a loader
         * that leaves the pointer in the next row writes the wrong one on
         * the real part, and now here too (2026-11-24). */
        uint32_t tbl = (uint32_t)(pic->ram[SFR_TBLPTRL] | (pic->ram[SFR_TBLPTRH] << 8) |
                                  ((pic->ram[SFR_TBLPTRU] & 0x3F) << 16));
        unsigned wb = pic->write_block;
        if(!((v & 0x04) && B.ee_unlock == 2)) {
          board_log("nvm: write refused (WREN %d, unlock %d)", !!(v & 0x04), B.ee_unlock);
        } else if(v & 0x80) {               /* EEPGD: program (flash) memory */
          uint32_t row = tbl & ~0x3Fu, blk = tbl & ~(uint32_t)(wb - 1);
          if(row + 64 > pic->flash_end) {
            board_log("flash: write past end at %06X", row);
          } else if(v & 0x10) {             /* FREE: erase the 64-byte row */
            for(int i = 0; i < 64; i++) pic->flash[row + i] = 0xFF;
            B.flash_erases++;
            if(B.trace_flash) board_log("flash: erase row %05X", row);
          } else {                          /* write the holding latches */
            for(unsigned i = 0; i < wb; i++) pic->flash[blk + i] = pic->flash_latch[i];
            memset(pic->flash_latch, 0xFF, sizeof(pic->flash_latch));
            B.flash_writes++;
            if(B.trace_flash || B.flash_writes <= 2)
              board_log("flash: write %s %05X (latch[0]=%02X)", wb == 64 ? "row" : "block", blk, pic->flash[blk]);
          }
        } else if(!(v & 0x40)) {            /* data EEPROM (EEPGD=0, CFGS=0) */
          unsigned at = ((pic->ram[SFR_EEADRH] & 3u) << 8) | pic->ram[SFR_EEADR];
          B.eeprom[at] = pic->ram[SFR_EEDATA];
          board_log("eeprom: [%03X] <- %02X", at, B.eeprom[at]);
        }
        pic->ram[SFR_EECON1] = v & (uint8_t)~0x02;
      }
      B.ee_unlock = 0;
      return;
    /* A byte takes eight SCK periods, and BF and SSPIF come when it is out
     * (2026-11-30: it was done at once, so a bus at Fosc/16 and one at
     * Fosc/4 gave the same log, and the pace of a burst could not be
     * compared). A write while a byte is on the wire is refused, WCOL.
     *
     * BF: on the part only a read of SSPBUF clears it (DS39612 15.3), so a
     * routine that writes, waits for BF and does not read finds BF still
     * set at its next write and does not wait at all. That is --mssp-strict,
     * and every such write is counted either way (spi_stale). By default
     * BF also falls when a byte starts: Violet's 1.4b writes through
     * 0x1D40 (movwf SSPBUF, wait for BF, no read) and reads through 0x1D4C
     * (clrf SSPBUF, wait, read), and under the strict rule its flash reads
     * come one byte late here and it never reaches its card, which it does
     * on the rabbit: something of the real timing (its calls are exactly
     * eight cycles apart at Fosc/4) is not in this model. */
    case SFR_SSPBUF:
      pic->ram[SFR_SSPBUF] = B.spi_in;
      if(B.spi_busy) { pic->ram[SFR_SSPCON1] |= 0x80; board_log("spi: write collision (pc %05X)", pic->pc); return; }
      B.spi_bytes++;
      if(B.spi_unread) B.spi_stale++;
      B.spi_in = spi_transfer(v);
      B.spi_busy = 1;
      B.spi_done_at = pic->cycles + 8u * board_sck_cycles();
      if(!B.mssp_strict) pic->ram[SFR_SSPSTAT] &= (uint8_t)~1;
      return;
    case SFR_ADCON0:
      if(v & 0x02) {                        /* GO: done at once */
        uint16_t r = B.adc[(v >> 2) & 0x0F];
        if(pic->ram[SFR_ADCON2] & 0x80) { pic->ram[SFR_ADRESH] = (uint8_t)(r >> 8); pic->ram[SFR_ADRESL] = (uint8_t)r; }
        else { pic->ram[SFR_ADRESH] = (uint8_t)(r >> 2); pic->ram[SFR_ADRESL] = (uint8_t)(r << 6); }
        pic->ram[SFR_ADCON0] = v & (uint8_t)~0x02;
        pic->ram[SFR_PIR1] |= 0x40;
      }
      return;
  }
}

static const struct pic18_board board_ops = { sfr_read, sfr_write };

void board_init(void)
{
  memset(&B, 0, sizeof(B));
  memset(B.eeprom, 0xFF, sizeof(B.eeprom));
  B.pic.board = &board_ops;
  for(int i = 0; i < 16; i++) B.adc[i] = 512;
  /* Inputs at rest: button released (pulled up), flash ready, OKI IRQ idle,
   * ear sensors high between slots. */
  B.in[PA] = 0xFF;
  B.in[PB] = 0xFF;
  B.in[PC] = 0xFF;
  B.in[PD] = 0xFF;
  B.in[PE] = 0xFF;
  B.in[PF] = 0xFF;
  B.in[PG] = 0xFF;
}

void board_reset(void)
{
  pic18_reset(&B.pic);
  for(int p = 0; p < NPORTS; p++) { B.tris[p] = 0xFF; B.lat[p] = 0; }
  prism_reset();
}

void board_step(void)
{
  unsigned cyc = pic18_step(&B.pic);
  timers(cyc);
  if(B.spi_busy && B.pic.cycles >= B.spi_done_at) {
    B.spi_busy = 0;
    B.pic.ram[SFR_SSPBUF] = B.spi_in;
    B.pic.ram[SFR_SSPSTAT] |= 1;          /* BF */
    B.pic.ram[SFR_PIR1] |= 0x08;          /* SSPIF */
    B.spi_unread = 1;
  }
  spi_oki_tick();
  if(B.read_pending) {
    if(B.pic.cycles - B.strobe_at[0] >= CARD_SETTLE) { B.in[PD] = B.read_value; B.read_pending = 0; }
  }
}
