/*
 * ears.c -- the two ear motors and their hole sensors.
 *
 * A DC motor behind an L293D each, one direction per pin; a photo-sensor on
 * the gear gives 17 holes a turn (low ~190 ms, high ~240 ms, a 1.4 s gap
 * at the start of the turn: Newbaztag, measured on a scope). TMR0 counts
 * ear 0's rising edges on T0CKI, TMR3 ear 1's on T13CKI, as Violet's
 * firmware does. Non-blocking: next_move() starts, ears_poll() stops when the
 * count is reached, or after a timeout -- Lazare's right ear draws current
 * and never turns (2026-11-24): a stalled motor is stopped and said so,
 * not waited for.
 *
 * The home (2026-12-16): at each start an ear turns forward until the gap
 * goes by, as Violet's v2 does (ears.mtl earResetRun) and as the Terrier's
 * program makes Violet's v1 firmware do (nabv1.py HOME): holes come every
 * 0.43 s, the one after the gap 1.59 s after the last, so a hole more than
 * a second after the one before it (or after the start) is that one, and it
 * is two before upright (Violet's EARS_OFFZERO): place 15. From there the
 * places are the wheel's, whatever the ears' places at power-on; before,
 * they were counted from wherever the ears stood, taken as the top. An ear
 * that shows no hole for 3 s is left alone until the next start; a move
 * that stalls later sends the ear looking for its home again.
 *
 * A blocked ear restarts the rabbit before any timeout: on a 1.4b (brown-out
 * reset on) the stall current pulls the supply under 2.7 V in about 200 ms
 * (Lazare, 2026-12-20: its right ear's gears out of place, a restart at
 * every move). A hole takes ~430 ms and the gap 1.4 s, so a sensor edge
 * cannot be waited for under 200 ms. Each move therefore starts in short
 * pushes, PUSH_ON on and PUSH_OFF off for the supply to recover, until the
 * sensor changes level (the ear turns: driven on from there) or until the
 * pushes add up to more than the longest still stretch of a turn (the ear
 * is blocked: left alone until the next start). An ear that restarted the
 * rabbit is left alone for that start only: gears put back free it
 * (Lazare, 2026-12-20). tools/v1-native-blocked-ear-proof.sh.
 *
 * One motor at a time, always (two at once restarted Lazare), and forward
 * only: what moves is one ear, kept in plain statics (SDCC's pic16 code for
 * a field of ear[e] is a pointer computed each time; the application has
 * 500 bytes left on the 6525).
 */
#include "board.h"

#define HOLE_TIMEOUT_TICKS  (3 * TICKS_PER_S)   /* one hole takes ~430 ms */
/* A hole this long after the last one is the one after the gap. The loop
 * may be held up to 0.4 s (the 40-second report's EEPROM writes), and the
 * ticks it loses then make the wait look shorter: an ordinary hole is seen
 * at most 0.83 s late, the gap's at least 1.19 s. */
#define GAP_TICKS           TICKS_PER_S
#define EAR_HOME            (EAR_HOLES - 2)     /* the hole after the gap: two before upright */
#define PUSH_ON     MS_TO_TICKS(100)    /* well under the ~200 ms to a brown-out */
#define PUSH_OFF    MS_TO_TICKS(150)
#define PUSH_BUDGET MS_TO_TICKS(1900)   /* the 1.4 s gap and a low (190 ms) and slack, turning */

#define H_NONE      0           /* place unknown: look for the gap at the next chance */
#define H_SEEK      1           /* turning, waiting for the gap */
#define H_DONE      2           /* the places are the wheel's */
#define H_STALLED   3           /* never turned (pushes) or no hole in 3 s while looking: left alone until the next start */
#define H_DEAD      4           /* it restarted the rabbit: left alone until the next start */

static uint8_t  pos[2];         /* holes from the top, 0-16 */
static uint8_t  want[2];        /* where frame 11 asked it to be, 0xFF: nowhere */
static uint8_t  home[2];        /* H_* */
static uint8_t  gap[2];         /* ticks from the last hole to the one after the gap, 0xFF at most (eh=) */
static uint8_t  seen[2];        /* holes counted before the gap (eh=) */
static uint16_t last_count[2];
static uint8_t  mv = 0xFF;      /* the ear being driven, 0xFF: none */
static uint8_t  left;           /* its holes still to go */
static uint16_t started;        /* ticks at its last hole */
static uint16_t start_tick;
/* ear_blocked: a bit per ear left alone until the next start (eb=). */
uint8_t ear_blocked;
static uint8_t  pushing;        /* 1 a push on, 2 between two pushes, 0 driven on */
static uint8_t  level;          /* the sensor at the move's start */
static uint16_t push_at;        /* ticks at this push's start or end */
static uint16_t pushed;         /* ticks of pushing so far */
static uint8_t  by_hand;        /* an ear turned with no motor on: report it */
static uint16_t hand_at;
static uint8_t  home_news;      /* the homes changed: eh= on the next polls */
static uint8_t  go;             /* ears_go() was called: the motors may run */

static uint16_t count(uint8_t e)
{
  uint8_t lo, hi;
  if(e == 0) { lo = TMR0L; hi = TMR0H; }      /* reading L latches H */
  else       { lo = TMR3L; hi = TMR3H; }
  return ((uint16_t)hi << 8) | lo;
}

static uint8_t sensor(uint8_t e) { return e == 0 ? PORTAbits.RA4 : PORTCbits.RC0; }

/* One direction per pin, forward only: B high. */
static void drive(uint8_t e, uint8_t on)
{
  if(e == 0) { EAR0_A = 0; EAR0_B = on; }
  else       { EAR1_A = 0; EAR1_B = on; }
}

static void log_ear(uint8_t e, const __code char *what)
{
  log_s("ear "); uart_putc((char)('0' + e)); log_s(what);
}

void ears_init(void)
{
  uint8_t moving, e;
  TRISAbits.TRISA4 = 1;
  TRISCbits.TRISC0 = 1;
  T0CON = 0xA8;         /* on, 16 bits, T0CKI rising, no prescaler */
  T3CON = 0x87;         /* RD16, T13CKI, no prescaler, on */
  TMR0H = 0; TMR0L = 0; TMR3H = 0; TMR3L = 0;
  drive(0, 0); drive(1, 0);
  TRISF &= 0xF0;
  want[0] = want[1] = 0xFF;
  /* An ear being driven when the rabbit restarted is the one that
   * restarted it: left alone for this start. Not for good any more
   * (EE_EAR_DEAD from 2026-11-24, three strikes from 2026-12-16): a
   * blocked ear can be freed (Lazare's gears put back, 2026-12-20). */
  moving = ee_get(EE_EAR_MOVING);
  if(moving == 0xFF) moving = 0;
  for(e = 0; e < 2; e++)
    if(moving & (e + 1)) {
      ear_blocked |= e + 1; home[e] = H_DEAD; home_news = 1;
      log_ear(e, " driven at the restart: left alone\n");
    }
  if(moving) ee_put(EE_EAR_MOVING, 0);
  if(ee_get(EE_EAR_DEAD) != 0xFF) ee_put(EE_EAR_DEAD, 0xFF);
#ifdef NO_EAR_HOME
  /* The places counted from the start, taken as the top, as before
   * 2026-12-16 (a build option). */
  if(!home[0]) home[0] = H_DONE;
  if(!home[1]) home[1] = H_DONE;
#endif
}

uint8_t ears_busy(void) { return mv != 0xFF; }

/* No motor before the Terrier has answered a poll, or 20 s (main.c): the
 * first poll of a start says why it started (rc=), so a rabbit an ear
 * restarts shows each of those restarts, and their cause, in the Terrier's
 * events instead of restarting unseen. */
void ears_go(void) { go = 1; }

static void ear_start(uint8_t e, uint8_t holes)
{
  ee_put(EE_EAR_MOVING, e + 1);
  mv = e; left = holes;
  last_count[e] = count(e);
  started = start_tick = push_at = ticks();
  pushing = 1; pushed = 0; level = sensor(e);
  log_ear(e, home[e] == H_SEEK ? " home\n" : " fwd\n");
  drive(e, 1);
}

static void ear_stop(void)
{
  uint8_t e = mv;
  mv = 0xFF; pushing = 0;
  drive(e, 0);
  ee_put(EE_EAR_MOVING, 0);
}

/* Before a restart of our own (update.c): the motors off and nothing
 * marked as moving; the next start looks for the homes again. */
void ears_halt(void)
{
  if(mv != 0xFF) ear_stop();
}

/* Holes forward from one place to another, both 0-16. */
static uint8_t forward(uint8_t to, uint8_t from)
{
  to += EAR_HOLES - from;
  if(to >= EAR_HOLES) to -= EAR_HOLES;
  return to;
}

/* Frame 11 (DESIGN.md section 8): each ear to a place, 0-16 holes from the
 * top, forward only, one ear after the other as Violet's program moves
 * them. The Terrier sends the place it keeps with every answer; an ear
 * already there does not move. 0xFE for an ear: forget that it restarted
 * the rabbit or stalled and look for its home again (for an ear marked by
 * mistake; the Terrier does not send it yet). */
void ears_ask(uint8_t e, uint8_t place)
{
  if(place < EAR_HOLES) want[e] = place;
#ifdef LINK_ESP
  /* 17-31, a choreography's (chor.c): forward by 1-15 holes from here */
  else if(place < 32) {
    place += pos[e] - 16;
    if(place >= EAR_HOLES) place -= EAR_HOLES;
    want[e] = place;
  }
#endif
  else if(place == 0xFE && home[e] >= H_STALLED) {
    ear_blocked &= (uint8_t)~(e + 1);
    home[e] = H_NONE;
  }
}

void ears_goto(uint8_t left_place, uint8_t right_place)
{
  ears_ask(EAR_LEFT, left_place);
  ears_ask(EAR_RIGHT, right_place);
}

static void next_move(void)
{
  uint8_t e, h, w;
  /* Never under a sound: oki_play() holds the loop for the whole sound and
   * a motor started before it would turn on, uncounted (sound.c waits for
   * the ears, the ears for the sound). */
#ifdef LINK_ESP
  /* but under a choreography's sound, whose moves they are: oki_play()
   * polls the ears now (chor.c) */
  if(!go || (sound_ready() && !chor_on)) return;
#else
  if(!go || sound_ready()) return;
#endif
  for(e = 0; e < 2; e++) {
    h = home[e]; w = want[e];
    if(h == H_NONE) {
      home[e] = H_SEEK; seen[e] = 0;
      ear_start(e, 1);
      return;
    }
    want[e] = 0xFF;
    if(h != H_DONE || w == 0xFF || w == pos[e]) continue;
    ear_start(e, forward(w, pos[e]));
    return;                         /* the other one when this one is done */
  }
}

/* eh= (net.c), after the ears looked for their homes, until a poll that
 * carried it is answered: for each ear, 0 then 1, its state (H_*), the
 * ticks of 10.92 ms from the last hole to the one after the gap (FF: 2.8 s
 * or more) and the holes counted before it; six bytes. A rabbit with no
 * serial line says so what its wheels are (Lazare's were never measured). */
uint8_t ears_home_report(__data uint8_t *six)
{
  uint8_t e;
  if(!home_news || mv != 0xFF || home[0] < H_DONE || home[1] < H_DONE) return 0;
  for(e = 0; e < 2; e++) { *six++ = home[e]; *six++ = gap[e]; *six++ = seen[e]; }
  return 1;
}

void ears_home_sent(void) { home_news = 0; }

/* A hole of the ear being driven. */
static void hole(void)
{
  uint8_t e = mv, p;
  uint16_t dt = ticks() - started;
  started = ticks();
  if(home[e] == H_SEEK) {
    if(dt <= GAP_TICKS) { seen[e]++; return; }          /* an ordinary hole: on */
    /* The hole after the gap: the place is known, and the ear goes on to
     * where it was asked, or upright. */
    gap[e] = dt > 0xFF ? 0xFF : (uint8_t)dt;
    home[e] = H_DONE; home_news = 1;
    pos[e] = EAR_HOME;
    p = want[e];
    if(p >= EAR_HOLES) p = 0;
    want[e] = 0xFF;
    left = forward(p, EAR_HOME);
    log_ear(e, " home after "); log_dec(seen[e]); log_s(" holes, gap "); log_dec(dt); log_line(" ticks");
  } else {
    left--;
    p = pos[e] + 1;
    if(p == EAR_HOLES) p = 0;
    pos[e] = p;
  }
  if(left) return;
  ear_stop();
  log_ear(e, " done at "); log_dec(pos[e]); log_s(" in ");
  log_dec(ticks() - start_tick); log_line(" ticks");
}

void ears_poll(void)
{
  uint8_t e, p;
  uint16_t c;
  if(mv == 0xFF) next_move();
  for(e = 0; e < 2; e++) {
    c = count(e);
    if(c == last_count[e]) continue;
    last_count[e] = c;
    if(e == mv) {
      if(pushing) { pushing = 0; drive(e, 1); }   /* a hole: it turns */
      hole();
      continue;
    }
    /* Turned by hand: holes counted with no motor on, forward as far as
     * the sensor can tell; once both have been still for a second, sd=
     * says where they are, as Violet's v1 did (the Terrier's lovers'
     * ears). */
    p = pos[e] + 1;
    if(p == EAR_HOLES) p = 0;
    pos[e] = p;
    by_hand = 1; hand_at = ticks();
  }
  if(mv == 0xFF) {
    if(by_hand && (uint16_t)(ticks() - hand_at) > TICKS_PER_S) {
      by_hand = 0;
      input_ears(pos[EAR_RIGHT], pos[EAR_LEFT]);
    }
  } else if(pushing) {
    e = mv;
    if(sensor(e) != level || count(e) != last_count[e]) {
      pushing = 0;                  /* it turns: on for good, the hole timeout from now */
      started = ticks();
      drive(e, 1);
    } else {
      c = ticks() - push_at;
      if(pushing == 1 && c >= PUSH_ON) {
        drive(e, 0);
        pushing = 2; push_at = ticks();
        pushed += c;
        if(pushed >= PUSH_BUDGET) {
          ear_blocked |= e + 1; home[e] = H_STALLED; home_news = 1;
          ear_stop();
          log_ear(e, " blocked\n");
        }
      } else if(pushing == 2 && c >= PUSH_OFF) {
        pushing = 1; push_at = ticks();
        drive(e, 1);
      }
    }
  } else if((uint16_t)(ticks() - started) > HOLE_TIMEOUT_TICKS) {
    /* Looking for its home: left alone until the next start, as Violet's
     * v2 gives up a broken ear. On an order: its place is lost, it looks
     * for its home again (and is left alone if that stalls too). */
    e = mv;
    home[e] = home[e] == H_SEEK ? H_STALLED : H_NONE;
    home_news = 1;
    ear_stop();
    log_ear(e, " stalled, stopped\n");
  }
}
