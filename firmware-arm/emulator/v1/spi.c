/**
 * @file spi.c
 * @brief The three chips on the v1's SPI bus.
 *
 * AT45DB161 serial flash (where frame 05, the program, is written), the OKI
 * ML2870A audio codec, and the TLC5922 LED driver, which has no chip select:
 * it shifts in everything on the bus and only XLAT decides what it shows.
 */
#include <stdio.h>
#include <string.h>

#include "board.h"

/* --- AT45DB161: 4096 pages of 528 bytes ---------------------------------- */
/* Or an AT45DB081B, 4096 pages of 264 bytes addressed on 9 bits: the flash
 * of Clara's 1.4b rabbit (Lazare, photo 2026-11-24). The 1.4b firmware wrote
 * its program on 9-bit pages; read back on the 161's 10, it found what it
 * had not written and never polled again (`--flash-chip 081`). */
static unsigned page_size = 528, page_shift = 10;
static uint8_t  status_ready = 0xAC;                   /* ready, density 1011 */
void spi_flash_chip(int db081)
{
  if(db081) { page_size = 264; page_shift = 9; status_ready = 0xA4; }  /* density 1001 */
}

#define PAGES      4096
#define PAGE_SIZE  528

static uint8_t mem[PAGES][PAGE_SIZE];
static uint8_t buf[2][PAGE_SIZE];
static const char *flash_path;
static int dirty;

struct flash_cmd {
  int      active;
  uint8_t  op;
  unsigned n;           /* bytes received, opcode included */
  uint32_t addr;        /* the 24 address bits */
  unsigned page, byte;
};
static struct flash_cmd fc;

int flash_load(const char *path)
{
  FILE *f;
  flash_path = path;
  memset(mem, 0xFF, sizeof(mem));
  if(!path || !(f = fopen(path, "rb"))) return 0;
  size_t n = fread(mem, 1, sizeof(mem), f);
  fclose(f);
  return (int)n;
}

int flash_save(void)
{
  FILE *f;
  if(!dirty || !flash_path || !(f = fopen(flash_path, "wb"))) return 0;
  fwrite(mem, 1, sizeof(mem), f);
  fclose(f);
  dirty = 0;
  return 1;
}

int flash_ready(void) { return 1; }

/* --flash-busy MS: a page programmed (with or without its erase) or erased
 * keeps the chip busy that long, status bit 7 low, as the AT45DB's tEP
 * (up to 20 ms) and tPE do; 0, the default, is a chip always ready. The
 * native firmware writes a fetched sound a page at a time from inside the
 * network's receive (2026-12-20): instant writes hid what that costs. */
static uint64_t busy_cycles, busy_until;
static unsigned long flash_busy_reads;    /* reads of the main memory while a page programmed */
void spi_flash_busy(unsigned ms) { busy_cycles = (uint64_t)ms * CYCLES_HZ / 1000; }

static unsigned addr_bytes(uint8_t op)
{
  switch(op) {
    case 0x57: case 0xD7: return 0;
    default: return 3;
  }
}

static unsigned dummy_bytes(uint8_t op)
{
  switch(op) {
    case 0x52: case 0xD2: case 0x68: case 0xE8: return 4;
    case 0x54: case 0x56: case 0xD4: case 0xD6: return 1;
    default: return 0;
  }
}

static void flash_begin(void)
{
  memset(&fc, 0, sizeof(fc));
  fc.active = 1;
}

/* CS rising: the self-timed operations happen now. */
static void flash_end(void)
{
  unsigned page = fc.page;
  if(!fc.active || fc.n == 0) { fc.active = 0; return; }
  switch(fc.op) {
    case 0x53: memcpy(buf[0], mem[page], page_size); break;
    case 0x55: memcpy(buf[1], mem[page], page_size); break;
    case 0x83: case 0x88: case 0x82: memcpy(mem[page], buf[0], page_size); dirty = 1; break;
    case 0x86: case 0x89: case 0x85: memcpy(mem[page], buf[1], page_size); dirty = 1; break;
    case 0x81: memset(mem[page], 0xFF, page_size); dirty = 1; break;
    case 0x50: for(unsigned k = 0; k < 8; k++) memset(mem[(page & ~7u) + k], 0xFF, page_size); dirty = 1; break;
    case 0x58: case 0x59: break;
  }
  switch(fc.op) {
    case 0x83: case 0x88: case 0x82: case 0x86: case 0x89: case 0x85: case 0x81: case 0x50:
      busy_until = B.pic.cycles + busy_cycles;
  }
  if(B.trace_bus && fc.op != 0x57 && fc.op != 0xD7)
    board_log("flash: op %02X page %u byte %u, %u bytes on the wire", fc.op, page, fc.byte, fc.n);
  fc.active = 0;
}

static uint8_t flash_byte(uint8_t in)
{
  uint8_t out = 0xFF;
  unsigned na = addr_bytes(fc.op), nd;

  if(fc.n == 0) {
    fc.op = in;
    fc.n = 1;
    return 0xFF;
  }
  na = addr_bytes(fc.op);
  nd = dummy_bytes(fc.op);
  if(fc.n <= na) {
    fc.addr = (fc.addr << 8) | in;
    fc.n++;
    if(fc.n == na + 1) { fc.page = (fc.addr >> page_shift) & 0xFFF; fc.byte = fc.addr & ((1u << page_shift) - 1); }
    return 0xFF;
  }
  if(fc.n <= na + nd) { fc.n++; return 0xFF; }
  fc.n++;
  switch(fc.op) {
    case 0x57: case 0xD7: out = B.pic.cycles < busy_until ? (uint8_t)(status_ready & 0x7F) : status_ready; break;
    case 0x52: case 0xD2:
      out = mem[fc.page][fc.byte];
      fc.byte = (fc.byte + 1) % page_size;
      break;
    case 0x68: case 0xE8:                               /* continuous array read */
      out = mem[fc.page][fc.byte];
      /* A page programming: the main memory cannot be read (the AT45DB
       * answers its status only). Zeros here, and counted, so a firmware
       * that reads then is heard and seen. */
      if(B.pic.cycles < busy_until) { out = 0x00; if(fc.n == na + nd + 2) flash_busy_reads++; }
      if(++fc.byte == page_size) { fc.byte = 0; fc.page = (fc.page + 1) % PAGES; }
      break;
    case 0x54: case 0xD4: out = buf[0][fc.byte]; fc.byte = (fc.byte + 1) % page_size; break;
    case 0x56: case 0xD6: out = buf[1][fc.byte]; fc.byte = (fc.byte + 1) % page_size; break;
    case 0x84: buf[0][fc.byte] = in; fc.byte = (fc.byte + 1) % page_size; break;
    case 0x87: buf[1][fc.byte] = in; fc.byte = (fc.byte + 1) % page_size; break;
    case 0x82: buf[0][fc.byte] = in; fc.byte = (fc.byte + 1) % page_size; break;
    case 0x85: buf[1][fc.byte] = in; fc.byte = (fc.byte + 1) % page_size; break;
    default:
      if(fc.n == na + nd + 2) board_log("flash: opcode %02X is not modelled", fc.op);
      break;
  }
  return out;
}

/* --- OKI ML2870A: register pairs, and a FIFO of ADPCM -------------------- */

static int oki_on, oki_n;
static uint8_t oki_reg, oki_first;
static unsigned long oki_bytes;
static char oki_hex[2 * 64 + 1];       /* the burst's bytes, for --trace-oki */
static uint8_t oki_regs[256], oki_set[256];   /* the last value written to each register, and whether one was */

/* --trace-oki-time: when each data burst starts, how long its chip select
 * lasts and how long after the last one, in microseconds of the PIC's
 * cycle count; and the bus the chip is spoken to on (SCK rate, SMP, CKE,
 * CKP) with the clock it gets on RC2, each time one changes. The register
 * log alone said Violet's 1.4b and the native firmware were equal while
 * Lazare played noise with ours (2026-11-30). */
static uint64_t oki_sel_at, oki_last_burst, oki_last_release;
static unsigned oki_burst_no, oki_bus_sig = ~0u;

/* --oki-fifo DEPTH: the ADPCM FIFO as far as the two firmwares show it,
 * the chip having no public datasheet. A MODEL, not the chip: DEPTH bytes;
 * it empties at the rate register 35 names (3: 8 kHz, 6: 16 kHz, 7: 32 kHz,
 * two samples a byte) while register 33 bit 0 plays; the IRQ line on RB2 is
 * high when register 29 bit 0 enables it and the FIFO is at most half full
 * (Violet's 1.4b sends bursts while that pin is high, 0x0776 -> 0x2292);
 * register 06 bit 0 says "empty" (Violet stops on it once all is sent,
 * 0x07A6); a byte written to a full FIFO is lost. Without the option RB2
 * stays high and 06 reads 1, as before: the firmware then sets the pace
 * alone and nothing of it can be read. */
static unsigned fifo_depth, fifo_level;
static uint64_t fifo_at, fifo_start;
static unsigned long fifo_in, fifo_lost, fifo_dry;
static int fifo_fed;
static unsigned fifo_low;                /* the least it held when a refill came, once it had been half full */
static int fifo_primed;
/* What the chip was given, to hold against the file (a sound played while
 * it arrives, 2026-12-22): the CRC-16/CCITT-FALSE of the bytes written to
 * register 01 since the start, and when the first of them came. */
static uint16_t fed_crc;

static void fed_add(uint8_t b)
{
  fed_crc = (uint16_t)((fed_crc >> 8) | (fed_crc << 8));
  fed_crc ^= b;
  fed_crc ^= (uint8_t)fed_crc >> 4;
  fed_crc ^= (uint16_t)(fed_crc << 12);
  fed_crc ^= (uint16_t)((fed_crc & 0xFF) << 5);
}

void spi_oki_fifo(unsigned depth) { fifo_depth = depth; }

static unsigned fifo_cycles_per_byte(void)
{
  switch(oki_regs[0x35]) {
    case 3: return CYCLES_HZ / 4000;
    case 7: return CYCLES_HZ / 16000;
    default: return CYCLES_HZ / 8000;
  }
}

static void fifo_irq(void)
{
  int high = (oki_regs[0x29] & 2) || ((oki_regs[0x29] & 1) && fifo_level <= fifo_depth / 2);
  if(high) B.in[PB] |= 0x04; else B.in[PB] &= (uint8_t)~0x04;
}

void spi_oki_tick(void)
{
  unsigned per;
  if(!fifo_depth) return;
  /* Not playing, or nothing to play: the sample clock has nothing to take,
   * and a byte that arrives lasts its whole period. */
  if(!(oki_regs[0x33] & 1) || !fifo_level) { fifo_at = B.pic.cycles; fifo_irq(); return; }
  per = fifo_cycles_per_byte();
  while(B.pic.cycles - fifo_at >= per) {
    fifo_at += per;
    if(fifo_level && --fifo_level == 0 && fifo_fed) {
      fifo_dry++;
      if(B.trace_oki_time) board_log("oki: fifo empty (%lu bytes in so far)", fifo_in);
    }
  }
  fifo_irq();
}

void spi_oki_report(void)
{
  if(fifo_depth && fifo_in)
    board_log("oki: fifo of %u: %lu bytes in, %lu lost on a full fifo, empty %lu time(s)", fifo_depth, fifo_in, fifo_lost, fifo_dry);
}

/* One chip select = one register, then its bytes: a register write is two
 * bytes, the ADPCM data (register 01, the FIFO) and the MIDI score (03) are a
 * register byte followed by a burst of 64 (2.0b 0x28FE / 1.4b 0x21EC). Logged
 * by burst, not by pair, since 2026-11-24: pairing turned a burst into
 * fictitious register writes. */
static uint8_t oki_byte(uint8_t in)
{
  if(oki_n++ == 0) { oki_reg = in; return 0; }
  /* Register 06, the FIFO's status: bit 0 set, room (Violet's 1.4b refills
   * when it is, 0x07A6). It read 0 here, which hid a firmware that waited
   * for the opposite (2026-11-26). With --oki-fifo: bit 0 set, empty. */
  if(oki_n == 2 && oki_reg == 0x06) { oki_first = in; return fifo_depth ? (fifo_level == 0) : 0x01; }
  if(oki_n == 2) oki_first = in;
  if(oki_n <= 65) snprintf(oki_hex + 2 * (oki_n - 2), 3, "%02X", in);
  oki_bytes++;
  if(fifo_depth && oki_reg == 0x01) {
    if(fifo_level > fifo_depth / 2) fifo_primed = 1;
    if(oki_n == 2 && fifo_primed && fifo_level < fifo_low) fifo_low = fifo_level;
    if(!fifo_in) board_log("oki: first sample");
    fed_add(in);
    fifo_in++; fifo_fed = 1;
    if(fifo_level >= fifo_depth) fifo_lost++; else fifo_level++;
  }
  return 0;
}

static void oki_selected(void)
{
  unsigned duty, mclk = board_mclk_hz(&duty), sck = CYCLES_HZ / 1000 / board_sck_cycles();
  unsigned stat = B.pic.ram[SFR_SSPSTAT], con = B.pic.ram[SFR_SSPCON1];
  unsigned sig = (sck << 16) ^ (mclk / 1000 << 4) ^ ((stat >> 6) & 3) << 2 ^ ((con >> 4) & 1) ^ (duty << 24);
  oki_n = 0;
  oki_sel_at = B.pic.cycles;
  if(B.trace_oki_time && sig != oki_bus_sig) {
    oki_bus_sig = sig;
    board_log("oki: bus SCK %u kHz, SMP %u CKE %u CKP %u; clock on RC2 %u kHz, duty %u %%",
              sck, (stat >> 7) & 1, (stat >> 6) & 1, (con >> 4) & 1, mclk / 1000, duty);
  }
}

static unsigned long us(uint64_t cycles) { return (unsigned long)(cycles * 1000000ull / CYCLES_HZ); }

static void oki_release(void)
{
  /* Register 31 powers the sound side, and with it the sound switch's
   * divider on AN0 (main.c): Violet's 1.4b reads the switch only after
   * writing 31 <- 1 (0x1FE4). */
  if(oki_n == 2 && oki_reg == 0x31) B.oki_power = oki_first & 1;
  /* A pause of half a millisecond or more before a register write: the
   * chip's power-up and its table have some (Violet's 0x1F48: 2 ms after
   * 41, 40 ms after 45), and ours had none (2026-11-30). */
  if(B.trace_oki_time && oki_n == 2 && oki_last_release && oki_sel_at - oki_last_release >= CYCLES_HZ / 2000)
    board_log("oki: pause %lu us before reg %02X", us(oki_sel_at - oki_last_release), oki_reg);
  if(oki_n >= 2) oki_last_release = B.pic.cycles;
  /* Odd registers are written, even ones read (06, 2C): only the written
   * ones are kept. */
  if(oki_n == 2 && (oki_reg & 1)) {
    if(fifo_depth && oki_reg == 0x33) {
      if((oki_first & 1) && !(oki_regs[0x33] & 1)) {
        fifo_level = 0; fifo_fed = 0; fifo_at = fifo_start = B.pic.cycles;
        fifo_in = fifo_lost = fifo_dry = 0; fifo_low = fifo_depth; fifo_primed = 0;
        fed_crc = 0xFFFF;
      }
      if(!(oki_first & 1) && (oki_regs[0x33] & 1))
        board_log("oki: fifo of %u: %lu bytes in, %lu lost on a full fifo, empty %lu time(s), %lu ms from start to stop, %u bytes left at the leanest refill",
                  fifo_depth, fifo_in, fifo_lost, fifo_dry, us(B.pic.cycles - fifo_start) / 1000, fifo_low);
      if(!(oki_first & 1) && (oki_regs[0x33] & 1))
        board_log("oki: fed crc %04X, %lu read(s) of the serial flash while it programmed", fed_crc, flash_busy_reads);
    }
    oki_regs[oki_reg] = oki_first;
    oki_set[oki_reg] = 1;
    if(oki_reg == 0x33 && (oki_first & 1)) {
      oki_burst_no = 0; oki_last_burst = 0;
      /* What the chip holds when a sound starts: every register written
       * since the reset, with its last value. */
      if(B.trace_oki_time) {
        char st[128 * 6 + 1], *q = st;
        for(int r = 1; r < 256; r += 2) if(oki_set[r]) q += sprintf(q, " %02X=%02X", r, oki_regs[r]);
        board_log("oki: registers at the start:%s", st);
      }
    }
  }
  if(B.trace_oki_time && oki_n > 2 && oki_reg == 0x01) {
    board_log("oki: burst %u: %d bytes at %lu us, %lu us long, %lu us after the last",
              ++oki_burst_no, oki_n - 1, us(oki_sel_at), us(B.pic.cycles - oki_sel_at),
              oki_last_burst ? us(oki_sel_at - oki_last_burst) : 0);
    oki_last_burst = oki_sel_at;
  }
  if(!(B.trace_bus || B.trace_oki) || oki_n < 2) return;
  if(oki_n == 2) board_log("oki: reg %02X <- %02X", oki_reg, oki_first);
  else if(B.trace_oki) board_log("oki: reg %02X <- %d bytes %s", oki_reg, oki_n - 1, oki_hex);
  else board_log("oki: reg %02X <- %d bytes (%02X ...)", oki_reg, oki_n - 1, oki_first);
}

/* --- TLC5922: 16 outputs, a shift register, XLAT ------------------------- */

static uint8_t tlc_shift[14];          /* 112 bits: enough for dot correction */
static uint16_t tlc_onoff = 0xFFFF;

static void tlc_byte(uint8_t in)
{
  memmove(tlc_shift, tlc_shift + 1, sizeof(tlc_shift) - 1);
  tlc_shift[sizeof(tlc_shift) - 1] = in;
}

static uint8_t tlc_dc[14];             /* the last dot correction latched */

void spi_latch(void)
{
  int dc_mode = ((B.lat[PA] & ~B.tris[PA]) >> 5) & 1;   /* MODE: RA5 */
  uint16_t v = (uint16_t)((tlc_shift[12] << 8) | tlc_shift[13]);
  /* The dot correction: 7 bits per output, 112 bits, how bright each LED
   * is -- the belly's colours (2026-11-23: Violet's wait program shows its
   * sources there; only the on/off word was logged, so the belly showed
   * nothing). Output 15 first: the 16 values from the shift register. */
  if(dc_mode) {
    if(memcmp(tlc_dc, tlc_shift, sizeof(tlc_dc))) {
      char s[16 * 3 + 1], *q = s;
      for(int out = 15; out >= 0; out--) {
        int bit = out * 7, val = 0;
        for(int b = 6; b >= 0; b--) {
          int pos = bit + b, byte = 13 - pos / 8, sh = pos % 8;
          val = (val << 1) | ((tlc_shift[byte] >> sh) & 1);
        }
        q += sprintf(q, "%02x ", val);
      }
      q[-1] = 0;
      board_log("leds dc: %s", s);
      memcpy(tlc_dc, tlc_shift, sizeof(tlc_dc));
    }
    return;
  }
  if(v != tlc_onoff) {
    char s[17];
    for(int i = 0; i < 16; i++) s[i] = (v >> (15 - i)) & 1 ? '#' : '.';
    s[16] = 0;
    board_log("leds: %s", s);
  }
  tlc_onoff = v;
}

/* --- the bus ------------------------------------------------------------- */

static int sel_flash, sel_oki;

/* A chip select is asserted when its pin is an output driven low. */
static int asserted(int p, int bit)
{
  return !((B.tris[p] >> bit) & 1) && !((B.lat[p] >> bit) & 1);
}

void spi_select(void)
{
  int f = asserted(PB, 3) || asserted(PB, 4);
  int o = asserted(PA, 2);

  if(f && !sel_flash) flash_begin();
  if(!f && sel_flash) flash_end();
  if(o && !sel_oki) oki_selected();
  if(!o && sel_oki) oki_release();
  sel_flash = f;
  sel_oki = o;
  oki_on = o;
}

uint8_t spi_transfer(uint8_t out)
{
  uint8_t in = 0xFF;
  tlc_byte(out);
  if(sel_flash) in = flash_byte(out);
  if(sel_oki) in = oki_byte(out);
  return in;
}
