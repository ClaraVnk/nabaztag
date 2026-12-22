/*
 * input.c -- what the rabbit has to tell the Terrier: the head button and
 * the ears turned by hand, in the poll's sd=, as Violet's v1 reported them
 * (the Terrier's nabv1.parse_sd: 0003 a click, 0001 a double click, 0004 a
 * long press, 8R0L the ears' places, a nibble each). One report waits at a
 * time; it goes with the next poll and is dropped once that poll is
 * answered. The sound switch (AN0) is read at each sound, in three levels as Violet's
 * firmware reads it (thresholds 0x40 and 0xC0, 0x5A4C in 1.4b); what it
 * changes is not known yet, so it is only reported.
 */
#include "board.h"

#define LONG_TICKS      MS_TO_TICKS(1500)       /* a press longer than this is long */
#define DOUBLE_TICKS    MS_TO_TICKS(400)        /* a second click within this is a double */
#define DEBOUNCE_TICKS  MS_TO_TICKS(40)

static uint16_t sd;                     /* the report waiting, 0 none */
static uint8_t  down, clicks, long_sent;
static uint16_t since, up_at;
static uint8_t  volume = 0xFF;

static void report(uint16_t v)
{
  sd = v;
  log_s("input: sd "); log_hex8((uint8_t)(v >> 8)); log_hex8((uint8_t)v); log_nl();
#ifdef LINK_ESP
  /* Told at once: with the Terrier's ring live the polls are 30 s apart,
   * and a press that wakes the rabbit or stops an alarm cannot wait for
   * the next one (2026-12-22). */
  net_poll_now();
#endif
}

void input_init(void)
{
  TRISBbits.TRISB0 = 1;
  ADCON2 = 0x06;                        /* left justified, Fosc/64 */
}

void input_poll(void)
{
  uint8_t now = BUTTON_DOWN;
  uint16_t t = ticks();
  if(now != down && (uint16_t)(t - since) > DEBOUNCE_TICKS) {
    down = now; since = t;
    if(!down) {                         /* released */
      if(long_sent) long_sent = 0;
      else { clicks++; up_at = t; }
    }
  }
  if(down && !long_sent && (uint16_t)(t - since) > LONG_TICKS) {
    long_sent = 1; clicks = 0;
    report(0x0004);
  }
  if(!down && clicks && (uint16_t)(t - up_at) > DOUBLE_TICKS) {
#ifdef LINK_ESP
    /* Three presses in a row open the bridge's set-up access point, as a
     * Naboot rabbit's triple press opens its own (2026-12-22): until now
     * only a start with the button held did, the rabbit unplugged first.
     * Not a press the Terrier hears of. */
    if(clicks >= 3) { esp_setup_wanted = 1; log_line("input: three presses"); }
    else
#endif
    report(clicks >= 2 ? 0x0001 : 0x0003);
    clicks = 0;
  }
}

/* The ears' places after a turn by hand (ears.c calls it once both have
 * been still for a second): 8R0L, 16 sent as 15 as the Terrier reads it. */
void input_ears(uint8_t right, uint8_t left)
{
  if(right > 15) right = 15;
  if(left > 15) left = 15;
  report(0x8000 | ((uint16_t)right << 8) | left);
}

uint16_t input_sd(void) { return sd; }
/* The poll that carried `v` was answered: that report is done (a newer one
 * that came meanwhile waits for the next poll). */
void input_sent(uint16_t v) { if(sd == v) sd = 0; }

/* The sound switch (AN0): a three-position slider, left silent, middle
 * normal, right loud (Clara, 2026-11-26). Its divider is fed by the sound
 * side, so AN0 reads 0 at rest and only means something with the sound chip
 * powered: Violet's 1.4b reads it at each sound's start, after the chip's
 * power-up (0x5FDE: 0x200A, 0x1FE4, then 0x5A4C: below 0x40 silent, below
 * 0xC0 LOUD, else NORMAL -- `cpfslt` skips the `retlw 1`, and the emulator
 * shows it: 0x80 gives 63 <- 00, Violet's 0xFF. Ours had the two upper
 * bands the other way round until 2026-11-30, so Lazare, which reads FD/FE,
 * played everything as loud). Read at rest, ours saw 00 in every position and
 * a spike at each move, took the spikes for presses, and counted them
 * round: Lazare said "silent" with the slider in the middle. oki.c reads it
 * as Violet does, through input_volume_read(), once at start-up since
 * 2026-11-30 (the power-up it needs is the MIDI side's, and must not be
 * left on under an ADPCM sound); the last level is kept
 * in the EEPROM (0x79) for the poll's vl= before the first sound. */
#define EE_VOLUME 0x79
uint8_t input_volume_adc;               /* the last raw reading, for &va= */

void input_volume_poll(void) { }

uint8_t input_volume_read(void)
{
  uint8_t v, k, lvl;
  ADCON0 = 0x01;                        /* AN0, on */
  for(k = 0; k < 60; k++) nop();        /* acquisition */
  ADCON0bits.GO = 1;
  while(ADCON0bits.GO) ;
  v = ADRESH;
  input_volume_adc = v;
  lvl = v < 0x40 ? 0 : v < 0xC0 ? 2 : 1;
  if(lvl != input_volume()) { volume = lvl; ee_put(EE_VOLUME, volume); }
  log_s("input: sound switch "); log_dec(lvl); log_s(" (raw "); log_hex8(v); log_line(")");
  return lvl;
}

uint8_t input_volume(void)
{
  if(volume > 2) { volume = ee_get(EE_VOLUME); if(volume > 2) volume = 1; }
  return volume;
}

/* The sound state, sent with each poll (&vl=0N: 0 silent, 1 normal, 2 loud). */
uint8_t input_volume_raw(void) { return input_volume(); }
