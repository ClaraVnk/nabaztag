/*
 * sound.c -- frame 13 (DESIGN.md section 8): a sound the Terrier holds for
 * this rabbit, fetched into the serial flash, then played through the OKI.
 *
 * The answer to a poll says index and length; at the next closed
 * connection net.c asks GET /vl/v1/snd?sn=<mac>&i=<index> and hands each
 * byte of the body here. The body is an Audi file (Violet's: a 16-byte
 * header, then the ADPCM data, nabv1.audi on the Terrier), written from
 * page PG_SND_DL on, a page at a time; when it is all in, oki_play() plays
 * it from there, as sound_boot() plays sound 0 of the directory. A body
 * cut short is not played. Lazare could not be made to speak from his
 * page on our firmware (2026-11-25): this is that.
 *
 * Since 2026-12-16: the sound is played from the main loop, once the ears
 * are still and no connection is open (oki_play() holds the loop for the
 * whole sound: an ear started before it turned on, uncounted, and the boot
 * now starts with the ears looking for their homes); a sound offered while
 * the rabbit is asleep (frame 14 in the same answer) is not fetched, so the
 * Terrier keeps it for the morning; and the poll after a sound goes at
 * once, so a queue of several comes out one after the other instead of
 * one every ten seconds.
 */
#include "board.h"

#define PG_SND_DL   (PG_SOUNDS + 24)            /* page 1000: the fetched sound */
#ifdef LINK_ESP
/* Behind the bridge a sound comes at the line's pace (about 10 kB a
 * second), not at the card's, and what is said to a rabbit is longer than
 * 7.5 s: a minute (2026-12-22; 1,819 pages of the 3,096 from PG_SND_DL on
 * the smaller chip). The poll says so (cp=, net.c): the Terrier cuts at
 * 60,000 for a rabbit that does not. It is fetched whole, then played: the
 * PIC cannot hear the line while it feeds the OKI. */
#define SND_MAX     480000UL
#else
#define SND_MAX     60000UL                     /* 7.5 s of ADPCM; the region holds far more */
#endif

static uint8_t  want = 0xFF;                    /* the index offered, 0xFF none */
static uint8_t  fetching, ready;
static uint32_t length, got;
static uint16_t fill, pg;
uint16_t snd_crc_net, snd_crc_oki, snd_crc_52;

/* The fetched sound's data read again from the serial flash with one read
 * opcode, into the CRC of sc=. After the sound, never under it: the CRC
 * in the burst loop (05fe4ae) took its time between two refills. */
#ifdef LINK_ESP
/* Played as it arrives (oki.c, 2026-12-22). The chip is started once what
 * is still to come will be in before the chip wants it: at the pace
 * measured since the fetch began (got bytes in e ticks), the rest of the
 * download must take no longer than the rest of the sound lasts (the chip
 * plays 8,000 B a second, 87.36 a tick), with a tenth more for what
 * feeding the chip takes from the line (3 % in the emulator):
 *     (length - got) * e / got * 1.1  <=  (length - fed) / 87.36
 * in units of 256 B and of 8 ticks: (n - g) * e * 3 <= (n - f) * g. And never before
 * LEAD_MIN is ahead: a second, what one answer lost on the line (300 ms,
 * esp.c) and the pages not yet readable cost. SOUND_WHOLE is a proof's
 * build: every sound fetched whole first, as before. */
#define LEAD_MIN    8192UL
static uint16_t t_begin;        /* the fetch's start */
static uint8_t  cut, no_stream;

static uint8_t lead_ok(void)
{
  uint16_t e = ((uint16_t)(ticks() - t_begin) >> 3) + 1;
  uint16_t n = (uint16_t)(length >> 8), g = (uint16_t)(got >> 8), f = (uint16_t)(oki_fed >> 8);
  if(got < LEAD_MIN + 16 + oki_fed) return 0;
  return (uint32_t)(n - g) * e * 3UL <= (uint32_t)(n - f) * g;
}

/* A page of the sound is in the flash (still programming): n bytes of it. */
static void sound_page(uint16_t n)
{
  if(oki_streaming) {
    oki_stream_more(n);
    if(oki_held && lead_ok()) { oki_held = 0; log_line("oki: goes on"); }
    return;
  }
  if(no_stream || got == length || ears_busy() || !lead_ok()) return;
  if(oki_silent()) { no_stream = 1; return; }     /* the switch on silent: sound_poll says so */
  /* The choreography that came with it starts with it, and before the
   * chip as in sound_poll: started after, a dance played again and again
   * under a tune of 18 s lost its step of the 18th second, the sound over
   * 10 ms before it (v1-reborn-scenes-proof.sh, 2026-12-22). */
  chor_sound(1);
  oki_stream_begin(PG_SND_DL);
  oki_first = ticks() - t_begin;
  oki_lead = (uint16_t)(got >> 8);
  oki_stream_more(got - 16);
  log_s("sound: playing, "); log_dec(oki_lead); log_line(" x256 B in");
}
#endif

static uint16_t sound_crc(uint8_t op)
{
  uint16_t p = PG_SND_DL, off = 16, k, n;
  uint32_t left = length - 16;
  flash_read_op = op;
  crc_v = 0xFFFF;
  while(left) {
    n = flash_page_size - off;
    if(left < n) n = (uint16_t)left;
    flash_read(p++, off, xfer_page, n);
    for(k = 0; k < n; k++) crc_add(xfer_page[k]);
    left -= n; off = 0;
    clrwdt();
  }
  flash_read_op = 0xE8;
  return crc_v;
}

void sound_offer(uint8_t index, uint32_t len)
{
  if(len < 32 || len > SND_MAX) { oki_last = 4; oki_bursts = 0; oki_stalls = 0; log_s("sound: refused, "); log_dec((uint16_t)(len >> 8)); log_line("00 B"); return; }
  if(fetching || ready) return;
  want = index; length = len;
  log_s("sound: "); log_dec(index); log_s(" offered, "); log_dec((uint16_t)len); log_line(" B");
}

uint8_t sound_wanted(void) { return want != 0xFF && !fetching && !ready; }
#ifdef LINK_ESP
uint8_t sound_ready(void) { return ready || oki_streaming; }
#else
uint8_t sound_ready(void) { return ready; }
#endif

void sound_hold(void)
{
  if(want == 0xFF || fetching || ready) return;
  want = 0xFF;
  log_line("sound: held, asleep");
}
uint8_t sound_index(void) { return want; }

void sound_begin(void)
{
  fetching = 1; got = 0; fill = 0; pg = PG_SND_DL;
  snd_crc_net = 0xFFFF; snd_crc_52 = 0; snd_crc_oki = 0;
#ifdef LINK_ESP
  t_begin = ticks(); cut = 0;
#ifdef SOUND_WHOLE
  no_stream = 1;
#else
  no_stream = 0;
#endif
#endif
}

void sound_byte(uint8_t c)
{
  if(got >= length) return;
  if(got >= 16) { crc_v = snd_crc_net; crc_add(c); snd_crc_net = crc_v; }   /* the data, as it came */
  xfer_page[fill++] = c; got++;
  if(fill == flash_page_size || got == length) {
#ifdef LINK_ESP
    /* The page programs by itself while the line goes on (flash.c); the
     * chip full and the ring too before the flash cannot be read, and for
     * that the page before must be done: two pages written one after the
     * other at the end of a sound left the chip dry for 31 ms. */
    while(!flash_idle()) { oki_pump(2); clrwdt(); timer_poll(); }
    oki_pump(0);
    flash_no_wait = 1;
    flash_write(pg++, xfer_page, fill);
    flash_no_wait = 0;
    sound_page(pg == PG_SND_DL + 1 ? fill - 16 : fill);
#else
    flash_write(pg++, xfer_page, fill);
#endif
    fill = 0;
  }
}

#ifdef LINK_ESP
/* An answer's worth of the body at once (net.c): the bytes that neither
 * end a page nor the sound, nor are its header, in one loop with the CRC
 * on two bytes of RAM; the others one by one as before. A byte through
 * http_byte() and sound_byte() took 62 microseconds (2026-12-22). */
void sound_bytes(__data const uint8_t *p, uint8_t n)
{
  uint8_t k, c, x, hi, lo;
  uint16_t room;
  __data uint8_t *q;
  while(n) {
    room = flash_page_size - fill;
    if(got < 16 || length - got <= n || room < 2) { sound_byte(*p++); n--; continue; }
    k = n;
    if(room - 1 < k) k = (uint8_t)(room - 1);
    q = xfer_page + fill;
    fill += k; got += k; n -= k;
    hi = (uint8_t)(snd_crc_net >> 8); lo = (uint8_t)snd_crc_net;
    do {
      c = *p++; *q++ = c;
      x = hi ^ c; x ^= x >> 4;
      hi = lo ^ (uint8_t)(x << 4) ^ (uint8_t)(x >> 3);
      lo = x ^ (uint8_t)(x << 5);
    } while(--k);
    snd_crc_net = ((uint16_t)hi << 8) | lo;
    timer_poll();
    oki_pump(0);
  }
}
#endif

void sound_end(uint8_t complete)
{
  fetching = 0;
  want = 0xFF;
#ifdef LINK_ESP
  if(oki_streaming) {
    /* Already playing: what is in is played out, whatever the end (a
     * page not filled when the connection broke is dropped). */
    cut = !complete || got != length;
    ready = 1;
    log_line(cut ? "sound: cut short, playing" : "sound: in");
    return;
  }
#endif
  if(!complete || got != length) {
    log_s("sound: incomplete at "); log_dec((uint16_t)got); log_nl();
    oki_last = 3; oki_bursts = (uint16_t)(got >> 8); oki_stalls = 0;
#ifdef LINK_ESP
    chor_sound(0);
#endif
    return;
  }
  ready = 1;
  log_line("sound: in");
}

uint8_t sound_poll(void)
{
#ifdef LINK_ESP
  if(oki_streaming) {
    if(!ready) { oki_pump(0); return 0; }       /* still arriving: fed from here too */
    oki_stream_end();                           /* all in: the rest, without a pause */
    ready = 0;
    if(cut) {
      oki_last = 3; oki_bursts = (uint16_t)(got >> 8); oki_stalls = 0;
      return 1;
    }
  } else
#endif
  {
  if(!ready || ears_busy() || !net_idle()) return 0;
  log_line("sound: playing");
  /* ready stays set while it plays: oki_play() calls ears_poll() between
   * bursts, and next_move() keeps the ears still only while sound_ready()
   * (an ear started under the sound, v1-everyday-proof s5, 2026-12-21). */
#ifdef LINK_ESP
  chor_sound(1);                /* the choreography that came with it starts with it */
  oki_first = ticks() - t_begin; oki_lead = 0; oki_dry = 0;
#endif
  oki_play(PG_SND_DL, length - 16);
  ready = 0;
  }
  /* The same pages once more with E8, the opcode they were played with,
   * and with the loader's 52 (which misread on Lazare, 2026-11-30:
   * sc=B8BFB8BF0A69 for a file of B8BF). */
#ifdef LINK_ESP
  /* Not after a long one: two reads of a minute of sound are 30 s more
   * of a rabbit that hears nothing (what came in keeps its CRC). */
  if(length <= 60000UL)
#endif
  {
    snd_crc_oki = sound_crc(0xE8);
    snd_crc_52 = sound_crc(0x52);
  }
  log_s("sound: crc net "); log_hex8((uint8_t)(snd_crc_net >> 8)); log_hex8((uint8_t)snd_crc_net);
  log_s(" oki "); log_hex8((uint8_t)(snd_crc_oki >> 8)); log_hex8((uint8_t)snd_crc_oki);
  log_s(" 52 "); log_hex8((uint8_t)(snd_crc_52 >> 8)); log_hex8((uint8_t)snd_crc_52); log_nl();
  return oki_last == 1;
}
