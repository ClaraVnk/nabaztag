/*
 * link.c -- see link.h. The PIC asks, the bridge answers, and never speaks
 * otherwise: the PIC reads its serial port only while it waits for an
 * answer.
 */
#include <string.h>
#include "link.h"

enum { S_IDLE, S_SEQ, S_CMD, S_LEN, S_PAYLOAD, S_CRC1, S_CRC2 };

/* CRC-16/CCITT-FALSE, as the PIC's crc_add (v1-native/src/app/oki.c). */
uint16_t link_crc(uint16_t crc, uint8_t b)
{
  crc = (uint16_t)((crc >> 8) | (crc << 8));
  crc ^= b;
  crc ^= (uint8_t)crc >> 4;
  crc ^= (uint16_t)(crc << 12);
  crc ^= (uint16_t)((crc & 0xFF) << 5);
  return crc;
}

void link_init(struct link *l, const struct link_host *h)
{
  memset(l, 0, sizeof(*l));
  l->h = h;
}

static void answer(struct link *l, uint8_t status, const uint8_t *p, unsigned n)
{
  uint8_t *a = l->answer;
  uint16_t crc = 0xFFFF;
  unsigned i;
  a[0] = 0x02; a[1] = l->seq; a[2] = status; a[3] = (uint8_t)n;
  if(n) memmove(a + 4, p, n);
  for(i = 1; i < 4 + n; i++) crc = link_crc(crc, a[i]);
  a[4 + n] = (uint8_t)(crc >> 8); a[5 + n] = (uint8_t)crc;
  l->answer_len = 6 + n;
  l->have_last = 1; l->last_seq = l->seq; l->last_cmd = l->cmd;
  l->h->tx(a, l->answer_len);
}

static void execute(struct link *l)
{
  const struct link_host *h = l->h;
  uint8_t out[LINK_PAYLOAD];
  unsigned n = 0;
  int st;
  l->frames++;
  /* The same command again: its answer was lost on the wire. 'S' is always
   * done afresh: it is the first thing a PIC that has just restarted says,
   * with a seq that starts again from 0. */
  if(l->have_last && l->cmd != 'S' && l->seq == l->last_seq && l->cmd == l->last_cmd) {
    l->repeats++;
    h->tx(l->answer, l->answer_len);
    return;
  }
  switch(l->cmd) {
    case 'S':
      h->serial(out);
      out[6] = LINK_VERSION;
      out[7] = (uint8_t)h->rssi();
      out[8] = (uint8_t)(h->ring ? h->ring() : 0);
      {
        /* the key's state, then its five colours in 15 bits, the first
         * LED's highest: the bits the exchange derived them from */
        uint8_t five[5] = { 0, 0, 0, 0, 0 };
        unsigned bits;
        out[9] = (uint8_t)(h->key ? h->key(five) : LINK_KEY_NONE);
        bits = (five[0] & 7u) << 12 | (five[1] & 7u) << 9 | (five[2] & 7u) << 6 | (five[3] & 7u) << 3 | (five[4] & 7u);
        out[10] = (uint8_t)(bits >> 8); out[11] = (uint8_t)bits;
      }
      memset(out + 12, 0, LINK_TEL);
      if(h->tel) h->tel(out + 12);
      answer(l, (uint8_t)h->wifi(), out, 12 + LINK_TEL);
      break;
    case 'O':
      if(l->len < 4) { answer(l, LINK_FAILED, NULL, 0); break; }
      memcpy(out, l->payload + 3, l->len - 3u);
      out[l->len - 3] = 0;
      h->open(l->payload[0] & 1, (uint16_t)(l->payload[1] << 8 | l->payload[2]), (const char *)out);
      answer(l, 0, NULL, 0);
      break;
    case 'W':
      answer(l, (uint8_t)h->write(l->payload, l->len), NULL, 0);
      break;
    case 'R': {
      unsigned max = l->len ? l->payload[0] : LINK_PAYLOAD;
      if(max > LINK_PAYLOAD) max = LINK_PAYLOAD;
      st = h->wifi() == WIFI_UP ? h->read(out, max, &n) : LINK_NO_WIFI;
      answer(l, (uint8_t)st, out, n);
      break;
    }
    case 'C':
      h->close();
      answer(l, 0, NULL, 0);
      break;
    case 'P':
      h->setup();
      answer(l, 0, NULL, 0);
      break;
    case 'N':
      /* The server's name set on the bridge's page, for the PIC to open
       * and to put in its Host: header; empty: the PIC keeps its own. An
       * older bridge answers 0xFF to this, with no payload either. */
      n = h->server ? h->server((char *)out, 47) : 0;
      answer(l, 0, out, n);
      break;
    case 'K':
      /* The PIC's board and the key its loader checks its images with
       * (its EEPROM): the bridge hands it to the Terrier, wrapped under
       * the adoption key, when the Terrier asks (upd.c). Before 2026-12-22
       * that key reached the Terrier by a command typed on its host. */
      if(l->len != 33) { answer(l, LINK_FAILED, NULL, 0); break; }
      if(h->pickey) h->pickey(l->payload[0], l->payload + 1);
      answer(l, 0, NULL, 0);
      break;
    default:
      answer(l, 0xFF, NULL, 0);
      break;
  }
}

void link_rx(struct link *l, const uint8_t *p, unsigned n, uint32_t now_ms)
{
  while(n--) {
    uint8_t c = *p++;
    if(l->state != S_IDLE && now_ms - l->last_ms > 50) { l->state = S_IDLE; l->aborted++; }
    l->last_ms = now_ms;
    switch(l->state) {
      case S_IDLE:
        if(c == 0x01) { l->state = S_SEQ; l->crc = 0xFFFF; }
        else l->h->log(c);
        continue;
      case S_SEQ: l->seq = c; l->state = S_CMD; break;
      case S_CMD: l->cmd = c; l->state = S_LEN; break;
      case S_LEN:
        if(c > LINK_PAYLOAD) { l->state = S_IDLE; l->aborted++; continue; }
        l->len = c; l->got = 0;
        l->state = c ? S_PAYLOAD : S_CRC1;
        break;
      case S_PAYLOAD:
        l->payload[l->got++] = c;
        if(l->got == l->len) l->state = S_CRC1;
        break;
      case S_CRC1: l->state = S_CRC2; break;
      case S_CRC2:
        l->state = S_IDLE;
        if(link_crc(l->crc, c) == 0) execute(l);
        else l->bad_crc++;
        continue;
    }
    l->crc = link_crc(l->crc, c);
  }
}
