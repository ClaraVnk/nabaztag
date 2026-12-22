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
uint8_t sound_ready(void) { return ready; }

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
}

void sound_byte(uint8_t c)
{
  if(got >= length) return;
  if(got >= 16) { crc_v = snd_crc_net; crc_add(c); snd_crc_net = crc_v; }   /* the data, as it came */
  xfer_page[fill++] = c; got++;
  if(fill == flash_page_size || got == length) { flash_write(pg++, xfer_page, fill); fill = 0; }
}

void sound_end(uint8_t complete)
{
  fetching = 0;
  want = 0xFF;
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
  if(!ready || ears_busy() || !net_idle()) return 0;
  log_line("sound: playing");
  /* ready stays set while it plays: oki_play() calls ears_poll() between
   * bursts, and next_move() keeps the ears still only while sound_ready()
   * (an ear started under the sound, v1-everyday-proof s5, 2026-12-21). */
#ifdef LINK_ESP
  chor_sound(1);                /* the choreography that came with it starts with it */
#endif
  oki_play(PG_SND_DL, length - 16);
  ready = 0;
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
