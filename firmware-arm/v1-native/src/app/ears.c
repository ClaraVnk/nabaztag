/*
 * ears.c -- the two ear motors and their hole sensors.
 *
 * A DC motor behind an L293D each, one direction per pin; a photo-sensor on
 * the gear gives 17 holes a turn (low ~190 ms, high ~240 ms, a 1.4 s gap
 * at the start of the turn: Newbaztag, measured on a scope). TMR0 counts
 * ear 0's rising edges on T0CKI, TMR3 ear 1's on T13CKI, as Violet's
 * firmware does. Non-blocking: ear_move() starts, ears_poll() stops when the
 * count is reached, or after a timeout -- Lazare's right ear draws current
 * and never turns (2026-11-24): a stalled motor is stopped and said so,
 * not waited for.
 *
 * A blocked ear restarts the rabbit before any timeout: on a 1.4b (brown-out
 * reset on) the stall current pulls the supply under 2.7 V in about 200 ms
 * (Lazare, 2026-12-20: its right ear's gears out of place, a restart at
 * every move). A hole takes ~430 ms and the gap at the start of a turn
 * 1.4 s, so a sensor edge cannot be waited for under 200 ms. Each move
 * therefore starts in short pushes, PUSH_ON on and PUSH_OFF off for the
 * supply to recover, until the sensor changes level (the ear turns: driven
 * on from there) or until the pushes add up to more than the longest still
 * stretch of a turn (the ear is blocked: stopped, and left alone until the
 * next start). tools/v1-native-blocked-ear-proof.sh.
 */
#include "board.h"

#define HOLE_TIMEOUT_TICKS  (3 * TICKS_PER_S)   /* one hole takes ~430 ms */
#define PUSH_ON     MS_TO_TICKS(100)    /* well under the ~200 ms to a brown-out */
#define PUSH_OFF    MS_TO_TICKS(150)
#define PUSH_BUDGET MS_TO_TICKS(1900)   /* the 1.4 s gap and a low (190 ms) and slack, turning */

struct ear_s {
  int8_t   left;        /* holes still to go, signed by direction */
  uint8_t  pos;         /* holes from the top, 0-16, counted forward from the start */
  uint8_t  want;        /* where frame 11 asked it to be, 0xFF: nowhere */
  uint16_t last_count;
  uint16_t started;     /* ticks at the last hole */
  uint8_t  pushing;     /* 1 a push on, 2 between two pushes, 0 driven on */
  uint8_t  level;       /* the sensor at the push's start */
  uint16_t push_at;     /* ticks at this push's start or end */
  uint16_t pushed;      /* ticks of pushing so far */
};
static __data struct ear_s ear[2];
/* ear_blocked: a bit per ear left alone until the next start (no move made it
 * turn, or a move restarted the rabbit: EE_EAR_MOVING set at the start). */
uint8_t ear_blocked;
static uint8_t moving;
static uint8_t  by_hand;           /* an ear turned with no motor on: report it */
static uint16_t hand_at;

static void mark_moving(uint8_t m)
{
  if(m != moving) { moving = m; ee_put(EE_EAR_MOVING, m); }
}

static uint16_t count(uint8_t e)
{
  uint8_t lo, hi;
  if(e == 0) { lo = TMR0L; hi = TMR0H; }      /* reading L latches H */
  else       { lo = TMR3L; hi = TMR3H; }
  return ((uint16_t)hi << 8) | lo;
}

static uint8_t sensor(uint8_t e) { return e == 0 ? PORTAbits.RA4 : PORTCbits.RC0; }

static void drive(uint8_t e, int8_t dir)
{
  uint8_t a = dir > 0 ? 0 : (dir < 0 ? 1 : 0);
  uint8_t b = dir > 0 ? 1 : 0;
  if(e == 0) { EAR0_A = a; EAR0_B = b; }
  else       { EAR1_A = a; EAR1_B = b; }
}

void ears_init(void)
{
  TRISAbits.TRISA4 = 1;
  TRISCbits.TRISC0 = 1;
  T0CON = 0xA8;         /* on, 16 bits, T0CKI rising, no prescaler */
  T3CON = 0x87;         /* RD16, T13CKI, no prescaler, on */
  TMR0H = 0; TMR0L = 0; TMR3H = 0; TMR3L = 0;
  drive(0, 0); drive(1, 0);
  TRISF &= 0xF0;
  ear[0].want = ear[1].want = 0xFF;
  /* An ear being driven when the rabbit restarted is the one that
   * restarted it: left alone for this start. Not for good any more
   * (EE_EAR_DEAD, 2026-11-24, kept every later start from moving it): a
   * blocked ear can be freed (Lazare's gears put back, 2026-12-20). */
  moving = ee_get(EE_EAR_MOVING);
  if(moving != 0xFF && moving) {
    ear_blocked = moving & 3;
    log_s("ears: restarted while driving "); log_dec(moving); log_line(": left alone");
  }
  /* and 0 in RAM too: left at an erased EEPROM's 0xFF, mark_moving() found
   * every bit already set and never wrote the mark, so the first restart a
   * blocked ear caused went unrecorded and the next start drove it again
   * (the emulator, 2026-12-20: two brown-outs where one was the design). */
  if(moving != 0) { moving = 0; ee_put(EE_EAR_MOVING, 0); }
  if(ee_get(EE_EAR_DEAD) != 0xFF) ee_put(EE_EAR_DEAD, 0xFF);
}

uint8_t ears_busy(void) { return ear[0].left || ear[1].left; }

void ear_move(uint8_t e, int8_t holes)
{
  __data struct ear_s *x = &ear[e];
  if(!holes) return;
  log_s("ear "); log_dec(e);
  if(ear_blocked & (1 << e)) { log_line(" blocked"); return; }
  mark_moving(moving | (uint8_t)(1 << e));
  x->left = holes;
  x->last_count = count(e);
  x->started = x->push_at = ticks();
  x->pushing = 1; x->pushed = 0;
  x->level = sensor(e);
  log_line(holes > 0 ? " fwd" : " back");
  drive(e, holes);
}

/* Frame 11 (DESIGN.md section 8): each ear to a place, 0-16 holes from the
 * top, forward only, one ear after the other as Violet's program moves
 * them. The places are counted from the start, taken as the top: the gap
 * at the start of a turn is not looked for yet (a later step). The Terrier
 * sends the place it keeps with every answer; an ear already there does
 * not move. */
void ears_goto(uint8_t left, uint8_t right)
{
  if(left < EAR_HOLES) ear[EAR_LEFT].want = left;
  if(right < EAR_HOLES) ear[EAR_RIGHT].want = right;
}

static void next_move(void)
{
  uint8_t e;
  if(ears_busy()) return;
  for(e = 0; e < 2; e++) {
    __data struct ear_s *x = &ear[e];
    uint8_t w = x->want;
    if(w == 0xFF) continue;
    x->want = 0xFF;
    if(w != x->pos && !(ear_blocked & (1 << e))) {
      ear_move(e, (int8_t)((w + EAR_HOLES - x->pos) % EAR_HOLES));
      return;                       /* the other one when this one is done */
    }
  }
}

void ears_poll(void)
{
  uint8_t e;
  next_move();
  /* Turned by hand: holes counted with no motor on, forward as far as the
   * sensor can tell; once both have been still for a second, sd= says
   * where they are, as Violet's v1 did (the Terrier's lovers' ears). */
  for(e = 0; e < 2; e++) {
    __data struct ear_s *x = &ear[e];
    uint16_t c;
    if(x->left) continue;
    c = count(e);
    if(c != x->last_count) {
      x->last_count = c;
      if(++x->pos == EAR_HOLES) x->pos = 0;
      by_hand = 1; hand_at = ticks();
    }
  }
  if(by_hand && !ears_busy() && (uint16_t)(ticks() - hand_at) > TICKS_PER_S) {
    by_hand = 0;
    input_ears(ear[EAR_RIGHT].pos, ear[EAR_LEFT].pos);
  }
  for(e = 0; e < 2; e++) {
    __data struct ear_s *x = &ear[e];
    uint16_t c, now, d;
    const __code char *why;
    if(!x->left) continue;
    now = ticks();
    c = count(e);
    if(x->pushing) {
      d = now - x->push_at;
      if(sensor(e) != x->level || c != x->last_count) {
        /* it turns: on for good, the hole timeout from now */
        x->pushing = 0;
        x->started = now;
        drive(e, x->left);
      } else {
        if(x->pushing == 1 && d >= PUSH_ON) {
          drive(e, 0);
          x->pushing = 2; x->push_at = now;
          x->pushed += d;
          if(x->pushed >= PUSH_BUDGET) { ear_blocked |= (uint8_t)(1 << e); why = " blocked"; goto stop; }
        } else if(x->pushing == 2 && d >= PUSH_OFF) {
          x->pushing = 1; x->push_at = now;
          drive(e, x->left);
        }
        continue;
      }
    }
    if(c != x->last_count) {
      x->last_count = c;
      x->started = now;
      if(x->left > 0) { x->left--; if(++x->pos == EAR_HOLES) x->pos = 0; }
      else { x->left++; x->pos = x->pos ? x->pos - 1 : EAR_HOLES - 1; }
      if(x->left) continue;
      log_s("ear "); log_dec(e); log_s(" done at "); log_dec(x->pos); log_nl();
      why = 0;
    } else if((uint16_t)(now - x->started) > HOLE_TIMEOUT_TICKS) why = " stalled";
    else continue;
stop:
    x->left = 0; x->pushing = 0;
    drive(e, 0);
    mark_moving(moving & (uint8_t)~(1 << e));
    if(why) { log_s("ear "); log_dec(e); log_line(why); }
  }
}
