/*
 * chor.c -- frame 19 (DESIGN.md section 8): a choreography, the ears and
 * the LEDs moved in time, with the sound offered in the same answer or by
 * itself. The bridge's build only.
 *
 * What a tag does with Violet's choreography file (the Terrier's
 * packets.build_choreography), a v1 behind its bridge had as ear places
 * told poll after poll, one a second at best, and no LED. Here the Terrier
 * sends the steps once and the PIC keeps the time.
 *
 * The frame: a byte of flags (bit 0: start with the sound of this answer,
 * not at once; bit 1: under that sound, play the steps again from the
 * first until it ends), then two bytes a step: the tenths of a second
 * since the step before, then what in the three high bits and its value in
 * the five low ones:
 *   0-4  a LED (top, right, middle, left, bottom, as frame 12), bits R1 G2 B4
 *   5    the left ear to a place, 0-16 holes from the top; 17-31: forward
 *        by 1-15 holes from where it is
 *   6    the right ear
 *   7    nothing (a wait longer than 25.5 s is two steps)
 * CHOR_MAX steps at most; what is over is dropped. The LEDs come back to
 * what they showed a second after the last step, the ears to the places
 * the Terrier keeps at the next poll (frame 11, not taken while this
 * plays). An ear still goes forward only, one after the other, 0.43 s a
 * hole (ears.c): the Terrier asks no more than they can do.
 *
 * Again and again, and holes forward (2026-12-22, cp= bit 10): the Advent
 * door on Lazare played its tune with no light. Its dance is 9 changes a
 * second for as long as the tune, 15 s to four minutes: 120 steps are its
 * first 12 s. The Terrier sends one turn of the garland (8 s) and bit 1;
 * the last step's wait closes the turn. And a dance's ears swing back and
 * forth, which an ear that only goes forward does in 15 holes: a twitch
 * is a hole or two forward from where it is. A frame that comes while one
 * plays takes its place (it was dropped: the door's, when the tune's dance
 * outlasted the tune).
 *
 * Under a sound oki_play() holds the main loop: it calls chor_poll() where
 * it calls ears_poll(), and ears.c lets an ear start under a sound while a
 * choreography plays (it did not: a motor started under a sound was not
 * counted before oki_play() polled the ears, 2026-12-16).
 */
#include "board.h"

#ifdef LINK_ESP
#define CHOR_MAX    120
#define ARMED_TICKS (300U * TICKS_PER_S)        /* a sound that never came: forgotten */

#define C_NONE      0
#define C_FILLING   1
#define C_ARMED     2           /* waits for its sound */
#define C_PLAYING   3

static uint8_t  steps[CHOR_MAX * 2];
static uint8_t  state, n, at, flags, got_flags, sixth, wait;
static uint16_t t0;
static uint8_t  five[5];
uint8_t chor_on;

static void chor_start(void)
{
  uint8_t i;
  for(i = 0; i < 5; i++) five[i] = 0;
  at = 0; sixth = 0; t0 = ticks();
  wait = steps[0];
  state = C_PLAYING; chor_on = 1;
  log_s("chor: start, "); log_dec(n); log_line(" steps");
}

static void chor_end(void)
{
  leds_order(five, 1);
  state = C_NONE; chor_on = 0;
  log_line("chor: end");
}

void chor_begin(void)
{
  if(state == C_PLAYING) chor_end();            /* the new one takes its place */
  state = C_FILLING; n = 0; got_flags = 0;
}

void chor_byte(uint8_t c, uint8_t last)
{
  if(state != C_FILLING) return;
  if(!got_flags) { flags = c; got_flags = 1; }
  else if(n < sizeof(steps)) steps[n++] = c;
  if(!last) return;
  n >>= 1;
  if(!n) { state = C_NONE; return; }
  if(flags & 1) { state = C_ARMED; t0 = ticks(); log_line("chor: waits for its sound"); }
  else chor_start();
}

/* The sound starts (sound.c), or will not. */
void chor_sound(uint8_t plays)
{
  if(state != C_ARMED) return;
  if(plays) chor_start();
  else { state = C_NONE; log_line("chor: dropped, no sound"); }
}

void chor_poll(void)
{
  uint8_t b, v;
  if(state == C_ARMED) {
    if((uint16_t)(ticks() - t0) > ARMED_TICKS) chor_sound(0);
    return;
  }
  if(state != C_PLAYING) return;
  /* again and again under its sound: over when the sound is (the main
   * loop's call, oki_play() back) */
  if((flags & 2) && !sound_ready()) { chor_end(); return; }
  /* a tenth of a second is 9.16 ticks of 10.92 ms: nine, and one more
   * every sixth */
  for(;;) {
    b = sixth == 5 ? 10 : 9;
    if((uint16_t)(ticks() - t0) < b) break;
    t0 += b;
    if(++sixth == 6) sixth = 0;
    if(wait) wait--;
  }
  while(!wait) {
    if(at == n) {
      if((flags & 3) == 3) { at = 0; wait = steps[0]; log_line("chor: again"); }
      else chor_end();
      return;
    }
    b = steps[(uint8_t)(at << 1) + 1]; v = b & 0x1F; b >>= 5;
    if(b < 5) { five[b] = v; leds_order(five, 250); }
    else if(b < 7) ears_ask(b == 5 ? EAR_LEFT : EAR_RIGHT, v);
    at++;
    if(at < n) wait = steps[(uint8_t)(at << 1)];
  }
}
#endif
