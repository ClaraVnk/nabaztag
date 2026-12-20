/**
 * @file buslog.c
 * @brief --bus-log FILE: every PCMCIA cycle the PIC makes, with its timing.
 *
 * 2026-12-20, the ESP32-C3 card study (../../v1-wifi/README.md): what must
 * a thing in the card slot answer, and how fast, for Violet's stock 1.4b and
 * 2.0b to take it for their Prism card. --trace-pins logs ports in ms; this
 * logs each card cycle in PIC instruction cycles (Fosc 24 MHz, HS, no PLL:
 * CONFIG1H 02 in the 2.0b, 22 in the 1.4b; one cycle = 166.7 ns).
 *
 * The wiring is the FCC schematic of the board (vendor/newbaztag/doc/
 * schematics/schematics-630159.pdf, LLC_5_france, 1 Dec 2005): RE0-RE7 the
 * card's A0-A7 (A8 and A9 tied to A7, A10-A25 to ground), RD0-RD7 its
 * D0-D7, RF7 /IORD, RG4 /IOWR, RF5 /OE, RF6 /WE, RF4 RESET; /CE1 and /REG
 * grounded, /CE2, /WAIT and READY/IREQ not connected.
 *
 * One line per cycle (CSV):
 *   fall,rise,kind,addr,data,sample,asetup,dsetup,gap,pc,flags
 * kind: IORD IOWR OER (attribute read) WEW (attribute write); fall and
 * rise: the cycle count during the instruction that moved the strobe;
 * sample: cycles from the fall to the first PORTD read inside the strobe
 * (reads) or -1; asetup / dsetup: cycles since PORTE / PORTD (pins or
 * direction) last changed before the fall; gap: cycles since the previous
 * cycle's rise; flags: A (address moved inside the strobe), D (data moved
 * inside a write strobe), Z (a write with PORTD not driven), N (a read with
 * no PORTD read inside the strobe). Lines starting with '#' are RESET (RF4)
 * level and direction changes, and the end-of-run hold figures.
 */
#include <stdio.h>
#include <string.h>

#include "board.h"

static FILE *out;
static uint8_t s_lat[NPORTS], s_tris[NPORTS], s_pin[NPORTS];
static uint64_t last_change[NPORTS];
static uint64_t last_rise;
static int have_rise;
/* the cycle in progress */
static int active = -1;               /* 0 IORD, 1 IOWR, 2 OER, 3 WEW */
static uint64_t fall_at;
static uint8_t addr_at_fall, data_at_fall;
static int sample, flagA, flagD, flagZ;
static uint8_t read_value;
static uint32_t pc_fall;
static uint64_t asetup, dsetup, gap;
/* after a rise: how long the PIC keeps the address and the data */
static int hold_watch;                /* 1: waiting for E or D to move after a rise */
static uint64_t hold_from;
static int hold_kind;
static uint64_t hold_min_a[4] = { ~0ull, ~0ull, ~0ull, ~0ull };
static uint64_t hold_min_d[4] = { ~0ull, ~0ull, ~0ull, ~0ull };
static int hold_a_done, hold_d_done;
static unsigned long n_cycles;

static const char *kinds[4] = { "IORD", "IOWR", "OER", "WEW" };

static uint8_t eff(int p) { return (uint8_t)((B.lat[p] & ~B.tris[p]) | (B.in[p] & B.tris[p])); }

int buslog_open(const char *path)
{
  out = fopen(path, "w");
  if(!out) return -1;
  fprintf(out, "fall,rise,kind,addr,data,sample,asetup,dsetup,gap,pc,flags\n");
  for(int p = 0; p < NPORTS; p++) { s_lat[p] = B.lat[p]; s_tris[p] = B.tris[p]; s_pin[p] = eff(p); }
  return 0;
}

/* Which strobe is low, from the pins: one at a time on this board. */
static int strobe_low(void)
{
  uint8_t f = eff(PF), g = eff(PG);
  if(!(B.tris[PF] & 0x80) && !(f & 0x80)) return 0;
  if(!(B.tris[PG] & 0x10) && !(g & 0x10)) return 1;
  if(!(B.tris[PF] & 0x20) && !(f & 0x20)) return 2;
  if(!(B.tris[PF] & 0x40) && !(f & 0x40)) return 3;
  return -1;
}

static void close_cycle(uint64_t now)
{
  char flags[8]; int n = 0;
  uint8_t data = active == 1 || active == 3 ? eff(PD) : read_value;
  if(flagA) flags[n++] = 'A';
  if(flagD) flags[n++] = 'D';
  if(flagZ) flags[n++] = 'Z';
  if((active == 0 || active == 2) && sample < 0) flags[n++] = 'N';
  flags[n] = 0;
  fprintf(out, "%llu,%llu,%s,%02X,%02X,%d,%llu,%llu,%llu,%05X,%s\n",
          (unsigned long long)fall_at, (unsigned long long)now, kinds[active], addr_at_fall, data,
          sample, (unsigned long long)asetup, (unsigned long long)dsetup, (unsigned long long)gap,
          pc_fall, flags);
  n_cycles++;
  last_rise = now; have_rise = 1;
  hold_watch = 1; hold_from = now; hold_kind = active; hold_a_done = hold_d_done = 0;
  active = -1;
}

/* Called after every write to a PORT, LAT or TRIS register. */
void buslog_port(int p)
{
  uint64_t now = B.pic.cycles;
  uint8_t pin;
  if(!out || p < 0 || p >= NPORTS) return;
  pin = eff(p);
  if(pin == s_pin[p] && B.tris[p] == s_tris[p] && B.lat[p] == s_lat[p]) return;
  int moved = pin != s_pin[p] || B.tris[p] != s_tris[p];
  if(p == PF && ((pin ^ s_pin[p]) & 0x10 || (B.tris[p] ^ s_tris[p]) & 0x10))
    fprintf(out, "# %llu RESET RF4 %s %d (pc %05X)\n", (unsigned long long)now,
            (B.tris[PF] & 0x10) ? "input, floats; pin reads" : "driven", (pin >> 4) & 1, B.pic.pc);
  if(moved && (p == PD || p == PE)) {
    if(active >= 0) {
      if(p == PE) flagA = 1;
      if(p == PD && (active == 1 || active == 3)) flagD = 1;
    }
    if(hold_watch && active < 0) {
      uint64_t h = now - hold_from;
      if(p == PE && !hold_a_done) { if(h < hold_min_a[hold_kind]) hold_min_a[hold_kind] = h; hold_a_done = 1; }
      if(p == PD && !hold_d_done) { if(h < hold_min_d[hold_kind]) hold_min_d[hold_kind] = h; hold_d_done = 1; }
      if(hold_a_done && hold_d_done) hold_watch = 0;
    }
    last_change[p] = now;
  }
  s_lat[p] = B.lat[p]; s_tris[p] = B.tris[p]; s_pin[p] = pin;
  if(p != PF && p != PG) return;
  int s = strobe_low();
  if(active >= 0 && s != active) close_cycle(now);
  if(s >= 0 && active < 0) {
    active = s;
    fall_at = now;
    addr_at_fall = eff(PE);
    data_at_fall = eff(PD);
    sample = -1; flagA = flagD = 0;
    flagZ = (s == 1 || s == 3) && B.tris[PD] != 0;
    pc_fall = B.pic.pc;
    asetup = now - last_change[PE];
    dsetup = now - last_change[PD];
    gap = have_rise ? now - last_rise : 0;
    hold_watch = 0;
  }
}

/* Called on every read of PORTD, with what the pins give. */
void buslog_portd_read(uint8_t v)
{
  if(!out || active < 0 || (active != 0 && active != 2) || sample >= 0) return;
  sample = (int)(B.pic.cycles - fall_at);
  read_value = v;
}

void buslog_close(void)
{
  if(!out) return;
  for(int k = 0; k < 4; k++)
    if(hold_min_a[k] != ~0ull || hold_min_d[k] != ~0ull)
      fprintf(out, "# hold after %s rise: address >= %lld cycles, data bus >= %lld cycles\n", kinds[k],
              hold_min_a[k] == ~0ull ? -1ll : (long long)hold_min_a[k],
              hold_min_d[k] == ~0ull ? -1ll : (long long)hold_min_d[k]);
  fprintf(out, "# %lu card cycles\n", n_cycles);
  fclose(out);
  out = NULL;
}
