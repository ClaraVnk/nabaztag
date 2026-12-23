/*
 * link.h -- the serial protocol between the v1's PIC and its Wi-Fi bridge,
 * the bridge's side (the PIC's is v1-native/src/app/esp.c, where the frame
 * is described). Portable C: the ESP32 firmware and the v1 emulator's model
 * of the bridge (emulator/v1/esp.c) compile this same file, so what the
 * emulator proves of the protocol is proven of the code the ESP32 runs.
 */
#ifndef LINK_H
#define LINK_H

#include <stdint.h>

#define LINK_PAYLOAD        240             /* a payload's bytes */
/* 2: the 'S' answer's ninth byte, the Terrier's ring (push.c). A PIC of
 * version 1 reads the first eight and polls as before.
 * 3: three more, the adoption key (kx.c, ../REBORN.md): its state, then
 * the 15 bits of its colours, high byte first. A PIC of version 2 reads
 * the first nine.
 * 4: twelve more, what the bridge says of itself (LINK_TEL, below), which
 * the PIC does not read: it sends them to the Terrier with its poll (bt=),
 * after the signal. A PIC of version 3 reads the first twelve.
 * 5: the command 'K', the PIC's image key handed to the bridge (upd.c);
 * 'S' is version 4's. An older bridge answers 0xFF to 'K', as to any
 * command it does not know. */
#define LINK_VERSION    5
/* The twelve bytes: 0 their format (1); 1-3 the bridge's version; 4 the
 * Wi-Fi channel; 5 the times the Wi-Fi was lost since the start; 6-7 the
 * minutes since the start, high byte first; 8 why it started
 * (esp_reset_reason); 9 the line's frames with a wrong CRC; 10 its
 * commands repeated; 11 the connections that failed. Counters stop at 255
 * (65,535 for the minutes). */
#define LINK_TEL        12
#define LINK_TEL_FORMAT 1
#define LINK_RUNG       1               /* the Terrier rang since the last 'S': poll now */
#define LINK_LIVE       2               /* the session is up: polls may be rarer */

/* 'R' answers with one of these (board.h ESP_*). */
enum { LINK_OPEN, LINK_CONNECTING, LINK_EOF, LINK_FAILED, LINK_RESET, LINK_NO_WIFI };
/* 'S' answers with one of these. */
enum { WIFI_UP, WIFI_JOINING, WIFI_SETUP };
/* The adoption key's state, the 'S' answer's tenth byte. While it is
 * LINK_KEY_PENDING the PIC shows the colours on its five LEDs, for the
 * owner to compare with the rabbit's page. */
enum { LINK_KEY_NONE, LINK_KEY_PENDING, LINK_KEY_CONFIRMED, LINK_KEY_REFUSED };

/* What the protocol needs of the world. */
struct link_host {
  int  (*wifi)(void);                                   /* WIFI_* */
  void (*serial)(uint8_t sn[6]);                        /* the rabbit's serial number */
  int  (*rssi)(void);                                   /* dBm, 0 unknown */
  void (*open)(int tls, uint16_t port, const char *host);
  int  (*write)(const uint8_t *p, unsigned n);          /* 0, or LINK_RESET.. */
  int  (*read)(uint8_t *p, unsigned max, unsigned *n);  /* LINK_* */
  void (*close)(void);
  void (*setup)(void);                                  /* open the set-up access point */
  void (*tx)(const uint8_t *p, unsigned n);             /* to the PIC */
  void (*log)(uint8_t c);                               /* a byte of the PIC's log */
  int  (*ring)(void);                                   /* LINK_RUNG | LINK_LIVE; NULL: none */
  int  (*key)(uint8_t colors[5]);                       /* LINK_KEY_*, the colours 0-7 each; NULL: none */
  void (*tel)(uint8_t out[LINK_TEL]);                   /* the bridge's own state; NULL: zeros */
  unsigned (*server)(char *name, unsigned max);         /* 'N': the server set on the bridge's page, its length (no NUL); 0 or NULL: none */
  void (*pickey)(uint8_t board, const uint8_t key[32]); /* 'K': the PIC's board and its image key; NULL: not kept */
};

struct link {
  const struct link_host *h;
  uint8_t  state;                       /* 0 outside a frame, else the field awaited */
  uint8_t  seq, cmd, len, got;
  uint8_t  payload[LINK_PAYLOAD];
  uint16_t crc;
  uint32_t last_ms;                     /* when the last byte came */
  /* the last answer, for a command repeated because its answer was lost */
  int      have_last;
  uint8_t  last_seq, last_cmd;
  uint8_t  answer[5 + LINK_PAYLOAD + 2];
  unsigned answer_len;
  /* counters, for the status page */
  unsigned frames, bad_crc, repeats, aborted;
};

void link_init(struct link *l, const struct link_host *h);
/* Bytes from the PIC, and the time: a frame whose bytes stop for 50 ms is
 * abandoned. */
void link_rx(struct link *l, const uint8_t *p, unsigned n, uint32_t now_ms);
uint16_t link_crc(uint16_t crc, uint8_t b);

#endif
