/*
 * wpa.c -- WPA2-PSK for the v1: the keys, and the supplicant's side of the
 * 4-way and group-key handshakes (IEEE 802.11-2016 12.7.6 and 12.7.7).
 *
 * The card (Prism 2.5, station firmware 1.7.0 or later) authenticates and
 * associates by itself with the RSN element prism_join() gives it; from
 * there everything is the host's: the access point sends EAPOL-Key message
 * 1 in clear, we answer 2 (our nonce, the MIC that proves the PMK), it
 * sends 3 (the group key wrapped), we answer 4 and install the keys;
 * prism.c then encrypts and decrypts every frame with CCMP (wpa_aes.asm).
 *
 * Read for the facts, nothing copied: the standard; wpa_supplicant's
 * wpa.c (BSD) for what real access points expect in messages 2 and 4 (key
 * length 0, the Secure bit echoed, the RSN element of the association in
 * message 2) and for the two repairs of 2017 (a message 1 may not replace
 * the keys in use before its message 3 is authenticated; a retransmitted
 * message 3 may not reset the packet number of a key already installed).
 *
 * The frame is handled in net.c's one transmit buffer: read into it at
 * offset 22 (behind the 802.3 header and the LLC/SNAP of the answer), and
 * the answer is the same bytes edited in place. The PRF's 100 bytes of
 * input sit at its end (offset 240), so message 1 is taken up to 218 bytes
 * and message 3 up to 318.
 *
 * Not done, on purpose (48 KB): TKIP, WPA1, a PMKID cache, 802.11w, the
 * RSN element of message 3 compared with the beacon's (the card keeps the
 * beacon; with CCMP and PSK as the only suites we ever offer, there is
 * nothing to downgrade to).
 */
#include "board.h"

#ifdef WPA2

/* Fixed places in the buffer, not pointers: SDCC's pic16 code for a byte
 * at a constant address is a third of that for one behind a pointer. */
#define e        (net_tx + 22)           /* the EAPOL frame */
#define m        (net_tx + 240)          /* the PRF's input */
#define d        (net_tx + 22 + 99)      /* the key data */
#define E_INFO_H 5
#define E_INFO_L 6
#define E_REPLAY 9
#define E_NONCE  17
#define E_RSC    65
#define E_MIC    81
#define E_DLEN   97
#define E_DATA   99

uint8_t wpa_on, wpa_keys, wpa_gtk_id;
uint8_t wpa_stage, wpa_eapols, wpa_mic_bad, wpa_dropped;
__data uint8_t wpa_bssid[6];
uint8_t wpa_rk_tk[176], wpa_rk_gtk[176];
uint8_t wpa_tx_pn[6], wpa_rx_pn[12];

static uint8_t pmk[32];
static uint8_t ptk[32];                  /* KCK, KEK: the ones in use */
static uint8_t tptk[60];                 /* KCK, KEK, TK of the handshake under way (PRF-384 gives 60) */
static uint8_t anonce[32];
static uint8_t replay[8], have_replay;
static uint8_t have_tptk;              /* a message 1 was answered on this association */
static uint8_t out[20];

static const __code uint8_t rsn_ie[22] = {
  0x30, 20, 1, 0, 0x00, 0x0F, 0xAC, 4,   /* RSN, version 1, group cipher CCMP */
  1, 0, 0x00, 0x0F, 0xAC, 4,             /* one pairwise cipher: CCMP */
  1, 0, 0x00, 0x0F, 0xAC, 2,             /* one key management: PSK */
  0, 0                                   /* no capabilities */
};
static const __code char label[] = "Pairwise key expansion";

static void copy(__data uint8_t *to, __data const uint8_t *from, uint8_t n) { while(n--) *to++ = *from++; }
static void zero(__data uint8_t *p, uint8_t n) { while(n--) *p++ = 0; }

/* 1 when the n bytes at a, big-endian, are below those at b; 2 when equal. */
static uint8_t below(__data const uint8_t *a, __data const uint8_t *b, uint8_t n)
{
  while(n--) {
    if(*a != *b) return *a < *b;
    a++; b++;
  }
  return 2;
}

void wpa_rsn(__data uint8_t *to)
{
  uint8_t i;
  for(i = 0; i < 22; i++) to[i] = rsn_ie[i];
}

void wpa_init(void)
{
  uint8_t i, any = 0xFF;
  for(i = 0; i < 32; i++) { pmk[i] = ee_get(EE_PMK + i); any &= pmk[i]; }
  wpa_on = any != 0xFF;
  if(wpa_on) log_line("wpa: a PMK, WPA2");
}

void wpa_link(void)
{
  wpa_keys = 0; wpa_gtk_id = 0; have_replay = 0; have_tptk = 0; wpa_stage = 0;
}

static void hmac(__data const uint8_t *key, uint8_t klen, __data const uint8_t *p, uint16_t n)
{
  hmac1_init(key, klen);
  hmac1_update(p, n);
  hmac1_final(out);
}

/* The answer in place: the key information, no nonce but ours (message 2),
 * no key data but our RSN element (message 2), the MIC under the KCK. */
static void answer(uint8_t info_h, uint8_t info_l, __data const uint8_t *kck, uint8_t with_rsn)
{
  uint8_t i, n = with_rsn ? 22 : 0;
  copy(net_tx, wpa_bssid, 6); copy(net_tx + 6, our_mac, 6);
  net_tx[12] = 0; net_tx[13] = 8 + 99 + n;
  net_tx[14] = 0xAA; net_tx[15] = 0xAA; net_tx[16] = 0x03; zero(net_tx + 17, 3);
  net_tx[20] = 0x88; net_tx[21] = 0x8E;
  e[2] = 0; e[3] = 95 + n;
  e[E_INFO_H] = info_h; e[E_INFO_L] = info_l;
  e[7] = 0; e[8] = 0;
  if(!with_rsn) zero(e + E_NONCE, 32);
  zero(e + 49, 48);                       /* IV, RSC, ID, MIC */
  e[E_DLEN] = 0; e[E_DLEN + 1] = n;
  if(with_rsn) wpa_rsn(e + E_DATA);
  hmac(kck, 16, e, 99 + n);
  for(i = 0; i < 16; i++) e[E_MIC + i] = out[i];
  prism_tx(net_tx, 22 + 99 + n);
}

static void install(__data uint8_t *rk, __data const uint8_t *key)
{
  copy(aes_s, key, 16);
  aes_rk = rk;
  aes_expand();
}

void wpa_eapol_rx(uint16_t len)
{
  uint8_t ih, il, dlen, i, k;
  uint16_t n;
  wpa_eapols++;
  if(len < 99 || len > sizeof(net_tx) - 22) { wpa_dropped++; return; }
  rx_stream(e, len);
  n = ((uint16_t)e[2] << 8 | e[3]) + 4;
  ih = e[E_INFO_H]; il = e[E_INFO_L]; dlen = e[E_DLEN + 1];
  /* an RSN key frame from an authenticator (ACK), HMAC-SHA1 and AES */
  if(e[1] != 3 || e[4] != 2 || (il & 0x87) != 0x82 || n > len || n < 99 || e[E_DLEN] || (uint16_t)dlen + 99 > n) { wpa_dropped++; return; }

  if(!(ih & 0x01)) {
    /* --- message 1: the access point's nonce; ours, and the PTK ---------- */
    uint8_t t[4];
    if(!(il & 0x08) || n > 218) { wpa_dropped++; return; }
    copy(anonce, e + E_NONCE, 32);
    /* Our nonce: HMAC under the PMK of this very frame (the access point's
     * fresh nonce is in it) and of the timers as they stand, twice for 32
     * bytes. The PIC has no better source; the frame's arrival time is the
     * radio's. */
    t[0] = TMR1L; t[1] = TMR1H; t[2] = TMR0L; t[3] = (uint8_t)ticks();
    hmac1_init(pmk, 32); hmac1_update(e, n); hmac1_update(t, 4); hmac1_final(e + E_NONCE);
    hmac1_init(pmk, 32); hmac1_update(e + E_NONCE, 20); hmac1_final(e + E_NONCE + 12);
    /* PTK = PRF-384(PMK, "Pairwise key expansion", min(AA, SPA) || max ||
     * min(ANonce, SNonce) || max): three HMACs over label, 0, data, i. */
    for(i = 0; i < 22; i++) m[i] = label[i];
    m[22] = 0;
    k = below(wpa_bssid, our_mac, 6);
    copy(m + (k ? 23 : 29), wpa_bssid, 6); copy(m + (k ? 29 : 23), our_mac, 6);
    k = below(anonce, e + E_NONCE, 32);
    copy(m + (k ? 35 : 67), anonce, 32); copy(m + (k ? 67 : 35), e + E_NONCE, 32);
    for(i = 0; i < 3; i++) {
      m[99] = i;
      hmac(pmk, 32, m, 100);
      copy(tptk + 20 * i, out, 20);
    }
    have_tptk = 1;
    wpa_stage |= 1;
    log_line("wpa: 1/4 in, 2/4 out");
    answer(0x01, 0x0A, tptk, 1);
    return;
  }

  /* --- with a MIC: message 3, or the group key's message 1 --------------- */
  {
    __data uint8_t *kck = (il & 0x08) ? tptk : ptk;
    uint8_t mic[16];
    /* No key to check it with yet: a message 3 before any message 1, a
     * group message before the pairwise key. Without this the MIC would be
     * checked under a key of zeros, which anyone can compute. */
    if((il & 0x08) ? !have_tptk : !wpa_keys) { wpa_dropped++; return; }
    if(have_replay && below(replay, e + E_REPLAY, 8) != 1) { wpa_dropped++; return; }
    copy(mic, e + E_MIC, 16);
    zero(e + E_MIC, 16);
    hmac(kck, 16, e, n);
    if(below(mic, out, 16) != 2) { wpa_mic_bad++; log_line("wpa: MIC wrong"); return; }
    if((il & 0x08) && below(anonce, e + E_NONCE, 32) != 2) { wpa_dropped++; return; }
    copy(replay, e + E_REPLAY, 8); have_replay = 1;
    if(il & 0x08) copy(ptk, tptk, 32);
#ifndef WPA_NO_GTK
    /* The key data, wrapped under the KEK (RFC 3394): the GTK is in a KDE,
     * DD 16 00-0F-AC 01, index, 0, the key. */
    if((ih & 0x10) && dlen >= 24 && !(dlen & 7)) {
      install(wpa_rk_gtk, ptk + 16);
      wpa_gtk_id = 0;
      aes_ptr = d;
      if(aes_unwrap((dlen >> 3) - 1) == 0) {
        for(k = 8; k < 190 && (uint8_t)(k + 24) <= dlen && d[k + 1] < 64; k += d[k + 1] + 2) {
          if(d[k] == 0xDD && d[k + 1] == 22 && d[k + 4] == 0xAC && d[k + 5] == 1) {
            i = d[k + 6] & 3;
            install(wpa_rk_gtk, d + k + 8);
            for(k = 0; k < 6; k++) wpa_rx_pn[6 + k] = e[E_RSC + 5 - k];
            wpa_gtk_id = i;
            break;
          }
        }
      }
      if(!wpa_gtk_id) log_line("wpa: no group key");
    }
#endif
    if(il & 0x08) {
      log_line("wpa: 3/4 in, 4/4 out");
      answer((ih & 0x02) | 0x01, 0x0A, ptk, 0);
      /* The pairwise key, after message 4 went under the old one or in
       * clear; the same key again (message 3 retransmitted) keeps its
       * packet numbers. */
      if(!wpa_keys || below(wpa_rk_tk, tptk + 32, 16) != 2) {
        install(wpa_rk_tk, tptk + 32);
        zero(wpa_tx_pn, 6); zero(wpa_rx_pn, 6);
        wpa_keys = 1;
      }
      wpa_stage |= 2;
    } else {
      log_line("wpa: group key");
      answer((ih & 0x02) | 0x01, 0x02, ptk, 0);
      wpa_stage |= 4;
    }
  }
}
#endif
