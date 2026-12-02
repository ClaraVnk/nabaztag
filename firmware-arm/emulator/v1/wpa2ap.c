/**
 * @file wpa2ap.c
 * @brief An access point in WPA2-PSK (CCMP) for the v1's card model.
 *
 * A Prism 2.5 with station firmware 1.7.0 or later leaves WPA to its host:
 * the host gives it the RSN element for the association request (RID FC48)
 * and sets "host encrypt" and "host decrypt" (RID FC28), sends its frames
 * with their 802.11 header (TX control bit 3) already encrypted, and gets
 * the protected frames as they came off the air. That contract is Linux's
 * hostap driver's (hostap_main.c hostap_set_encryption, hostap_hw.c
 * prism2_tx_80211 and hostap_rx_skb; read, nothing copied).
 *
 * This file is the other end of the air: the authenticator of the 4-way
 * and group-key handshakes (IEEE 802.11-2016 12.7), CCMP both ways
 * (12.5.3), PBKDF2 for the passphrase. It is the access point's own code,
 * in portable C, written from the standard and from RFC 3174, 2104, 3394
 * and 3610 -- not from the firmware's assembly, so that the two only agree
 * where both are right. Two third parties check it besides: every frame
 * that crosses the air goes to a pcap file (--pcap), which Wireshark's
 * tshark decrypts from the passphrase alone and aircrack-ng tests the
 * passphrase against (tools/v1-wpa2-proof.sh).
 */
#include <stdio.h>
#include <string.h>

#include "board.h"
#include "prism.h"
#include "wpa2ap.h"

struct wpa2ap_stats wpa2ap_stats;

/* --- SHA-1, HMAC, PBKDF2, the PRF ---------------------------------------- */

struct sha1 { uint32_t h[5]; uint8_t buf[64]; uint64_t len; };

static uint32_t rol(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

static void sha1_block(struct sha1 *s, const uint8_t *p)
{
  uint32_t w[80], a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4], f, k, t;
  for(int i = 0; i < 16; i++) w[i] = (uint32_t)p[4*i] << 24 | (uint32_t)p[4*i+1] << 16 | (uint32_t)p[4*i+2] << 8 | p[4*i+3];
  for(int i = 16; i < 80; i++) w[i] = rol(w[i-3] ^ w[i-8] ^ w[i-14] ^ w[i-16], 1);
  for(int i = 0; i < 80; i++) {
    if(i < 20)      { f = (b & c) | (~b & d);          k = 0x5A827999; }
    else if(i < 40) { f = b ^ c ^ d;                   k = 0x6ED9EBA1; }
    else if(i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
    else            { f = b ^ c ^ d;                   k = 0xCA62C1D6; }
    t = rol(a, 5) + f + e + k + w[i];
    e = d; d = c; c = rol(b, 30); b = a; a = t;
  }
  s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e;
}

static void sha1_init(struct sha1 *s)
{
  s->h[0] = 0x67452301; s->h[1] = 0xEFCDAB89; s->h[2] = 0x98BADCFE; s->h[3] = 0x10325476; s->h[4] = 0xC3D2E1F0;
  s->len = 0;
}

static void sha1_update(struct sha1 *s, const void *data, size_t n)
{
  const uint8_t *p = data;
  while(n--) {
    s->buf[s->len++ & 63] = *p++;
    if(!(s->len & 63)) sha1_block(s, s->buf);
  }
}

static void sha1_final(struct sha1 *s, uint8_t out[20])
{
  uint64_t bits = s->len * 8;
  uint8_t pad = 0x80, z = 0, l[8];
  sha1_update(s, &pad, 1);
  while((s->len & 63) != 56) sha1_update(s, &z, 1);
  for(int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
  sha1_update(s, l, 8);
  for(int i = 0; i < 5; i++) { out[4*i] = (uint8_t)(s->h[i] >> 24); out[4*i+1] = (uint8_t)(s->h[i] >> 16); out[4*i+2] = (uint8_t)(s->h[i] >> 8); out[4*i+3] = (uint8_t)s->h[i]; }
}

/* HMAC-SHA-1 over up to three pieces. */
static void hmac_sha1(const uint8_t *key, size_t klen, const void *a, size_t an, const void *b, size_t bn,
                      const void *c, size_t cn, uint8_t out[20])
{
  struct sha1 s;
  uint8_t k[64] = { 0 }, pad[64], inner[20];
  if(klen > 64) { sha1_init(&s); sha1_update(&s, key, klen); sha1_final(&s, k); }
  else memcpy(k, key, klen);
  for(int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x36;
  sha1_init(&s); sha1_update(&s, pad, 64);
  sha1_update(&s, a, an); sha1_update(&s, b, bn); sha1_update(&s, c, cn);
  sha1_final(&s, inner);
  for(int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x5C;
  sha1_init(&s); sha1_update(&s, pad, 64); sha1_update(&s, inner, 20);
  sha1_final(&s, out);
}

void wpa2_pbkdf2(const char *pass, const char *ssid, uint8_t pmk[32])
{
  size_t pl = strlen(pass), sl = strlen(ssid);
  for(uint8_t blk = 1; blk <= 2; blk++) {
    uint8_t be[4] = { 0, 0, 0, blk }, u[20], t[20];
    hmac_sha1((const uint8_t *)pass, pl, ssid, sl, be, 4, NULL, 0, u);
    memcpy(t, u, 20);
    for(int i = 1; i < 4096; i++) {
      hmac_sha1((const uint8_t *)pass, pl, u, 20, NULL, 0, NULL, 0, u);
      for(int k = 0; k < 20; k++) t[k] ^= u[k];
    }
    memcpy(pmk + 20 * (blk - 1), t, blk == 1 ? 20 : 12);
  }
}

/* IEEE 802.11 12.7.1.2: PRF(K, A, B) = HMAC-SHA-1(K, A || 0 || B || i), i = 0, 1... */
static void prf(const uint8_t *key, size_t klen, const char *label, const uint8_t *data, size_t dlen,
                uint8_t *out, size_t n)
{
  uint8_t d[20], tail[1];
  for(uint8_t i = 0; n; i++) {
    size_t take = n < 20 ? n : 20;
    tail[0] = i;
    hmac_sha1(key, klen, label, strlen(label) + 1, data, dlen, tail, 1, d);
    memcpy(out, d, take);
    out += take; n -= take;
  }
}

/* --- AES-128 encryption, RFC 3394 key wrap, CCMP ------------------------- */

static const uint8_t sbox[256] = {
  0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
  0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
  0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
  0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
  0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
  0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
  0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
  0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
  0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
  0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
  0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
  0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
  0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
  0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
  0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
  0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static uint8_t xt(uint8_t x) { return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }

static void aes_encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
  uint8_t rk[176], s[16], t[16], rcon = 1;
  memcpy(rk, key, 16);
  for(int i = 16; i < 176; i += 4) {
    uint8_t w[4] = { rk[i-4], rk[i-3], rk[i-2], rk[i-1] };
    if(i % 16 == 0) {
      uint8_t x = w[0];
      w[0] = sbox[w[1]] ^ rcon; w[1] = sbox[w[2]]; w[2] = sbox[w[3]]; w[3] = sbox[x];
      rcon = xt(rcon);
    }
    for(int k = 0; k < 4; k++) rk[i+k] = rk[i-16+k] ^ w[k];
  }
  for(int i = 0; i < 16; i++) s[i] = in[i] ^ rk[i];
  for(int r = 1; r <= 10; r++) {
    for(int i = 0; i < 16; i++) t[i] = sbox[s[(i + 4 * (i % 4)) % 16]];
    if(r < 10) for(int c = 0; c < 4; c++) {
      uint8_t *a = t + 4 * c, x = a[0] ^ a[1] ^ a[2] ^ a[3], a0 = a[0];
      a[0] ^= x ^ xt(a[0] ^ a[1]); a[1] ^= x ^ xt(a[1] ^ a[2]);
      a[2] ^= x ^ xt(a[2] ^ a[3]); a[3] ^= x ^ xt(a[3] ^ a0);
    }
    for(int i = 0; i < 16; i++) s[i] = t[i] ^ rk[16 * r + i];
  }
  memcpy(out, s, 16);
}

/* RFC 3394, the default initial value; n 64-bit blocks in, n + 1 out. */
static void key_wrap(const uint8_t kek[16], const uint8_t *in, int n, uint8_t *out)
{
  uint8_t a[8], b[16];
  memset(a, 0xA6, 8);
  memcpy(out + 8, in, (size_t)n * 8);
  for(int j = 0; j < 6; j++) for(int i = 1; i <= n; i++) {
    memcpy(b, a, 8); memcpy(b + 8, out + 8 * i, 8);
    aes_encrypt(kek, b, b);
    memcpy(a, b, 8);
    a[7] ^= (uint8_t)(n * j + i);
    memcpy(out + 8 * i, b + 8, 8);
  }
  memcpy(out, a, 8);
}

/* CCMP (IEEE 802.11 12.5.3, RFC 3610 with M = 8, L = 2) for a three-address
 * frame without QoS: `hdr` is its 24-byte MAC header. Encrypts or decrypts
 * `len` bytes in place; the MIC of the plaintext in `mic`. */
static void ccmp(const uint8_t tk[16], const uint8_t *hdr, uint64_t pn, uint8_t *data, unsigned len,
                 uint8_t mic[8], int decrypt)
{
  uint8_t b0[16], x[16], ctr[16], ks[16], aad[32] = { 0 };
  b0[0] = 0x59; b0[1] = 0;
  memcpy(b0 + 2, hdr + 10, 6);
  for(int i = 0; i < 6; i++) b0[8 + i] = (uint8_t)(pn >> (40 - 8 * i));
  b0[14] = (uint8_t)(len >> 8); b0[15] = (uint8_t)len;
  aad[0] = 0; aad[1] = 22;
  aad[2] = hdr[0] & 0x8F; aad[3] = (hdr[1] & 0xC7) | 0x40;
  memcpy(aad + 4, hdr + 4, 18);
  aad[22] = hdr[22] & 0x0F; aad[23] = 0;
  aes_encrypt(tk, b0, x);
  for(int k = 0; k < 2; k++) { for(int i = 0; i < 16; i++) x[i] ^= aad[16 * k + i]; aes_encrypt(tk, x, x); }
  memcpy(ctr, b0, 16); ctr[0] = 0x01;
  for(unsigned off = 0, n = 1; off < len; off += 16, n++) {
    unsigned take = len - off < 16 ? len - off : 16;
    ctr[14] = (uint8_t)(n >> 8); ctr[15] = (uint8_t)n;
    aes_encrypt(tk, ctr, ks);
    if(decrypt) for(unsigned i = 0; i < take; i++) data[off + i] ^= ks[i];
    for(unsigned i = 0; i < take; i++) x[i] ^= data[off + i];
    aes_encrypt(tk, x, x);
    if(!decrypt) for(unsigned i = 0; i < take; i++) data[off + i] ^= ks[i];
  }
  ctr[14] = ctr[15] = 0;
  aes_encrypt(tk, ctr, ks);
  for(int i = 0; i < 8; i++) mic[i] = x[i] ^ ks[i];
}

/* The vectors of the standards, before any run: a handshake that fails is
 * then never this file's fault without it saying so. */
static int selftest(void)
{
  uint8_t d[32], w[24];
  struct sha1 s;
  static const uint8_t abc[20] = { 0xA9,0x99,0x3E,0x36,0x47,0x06,0x81,0x6A,0xBA,0x3E,0x25,0x71,0x78,0x50,0xC2,0x6C,0x9C,0xD0,0xD8,0x9D };
  /* RFC 2202 case 2 */
  static const uint8_t h2[20] = { 0xef,0xfc,0xdf,0x6a,0xe5,0xeb,0x2f,0xa2,0xd2,0x74,0x16,0xd5,0xf1,0x84,0xdf,0x9c,0x25,0x9a,0x7c,0x79 };
  /* IEEE 802.11 J.4.2 case 1: "password", "IEEE" */
  static const uint8_t pmk1[32] = { 0xf4,0x2c,0x6f,0xc5,0x2d,0xf0,0xeb,0xef,0x9e,0xbb,0x4b,0x90,0xb3,0x8a,0x5f,0x90,
                                    0x2e,0x83,0xfe,0x1b,0x13,0x5a,0x70,0xe2,0x3a,0xed,0x76,0x2e,0x97,0x10,0xa1,0x2e };
  /* FIPS-197 C.1 */
  static const uint8_t fk[16] = { 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15 };
  static const uint8_t fp[16] = { 0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff };
  static const uint8_t fc[16] = { 0x69,0xc4,0xe0,0xd8,0x6a,0x7b,0x04,0x30,0xd8,0xcd,0xb7,0x80,0x70,0xb4,0xc5,0x5a };
  /* RFC 3394 4.1 */
  static const uint8_t kw[24] = { 0x1F,0xA6,0x8B,0x0A,0x81,0x12,0xB4,0x47,0xAE,0xF3,0x4B,0xD8,0xFB,0x5A,0x7B,0x82,
                                  0x9D,0x3E,0x86,0x23,0x71,0xD2,0xCF,0xE5 };
  /* IEEE 802.11-2016 J.6.4, CCMP test vector */
  static const uint8_t ctk[16] = { 0xc9,0x7c,0x1f,0x67,0xce,0x37,0x11,0x85,0x51,0x4a,0x8a,0x19,0xf2,0xbd,0xd5,0x2f };
  static const uint8_t chdr[24] = { 0x08,0x48,0xc3,0x2c,0x0f,0xd2,0xe1,0x28,0xa5,0x7c,0x50,0x30,0xf1,0x84,0x44,0x08,
                                    0xab,0xae,0xa5,0xb8,0xfc,0xba,0x80,0x33 };
  static const uint8_t cpt[20] = { 0xf8,0xba,0x1a,0x55,0xd0,0x2f,0x85,0xae,0x96,0x7b,0xb6,0x2f,0xb6,0xcd,0xa8,0xeb,0x7e,0x78,0xa0,0x50 };
  static const uint8_t cct[28] = { 0xf3,0xd0,0xa2,0xfe,0x9a,0x3d,0xbf,0x23,0x42,0xa6,0x43,0xe4,0x32,0x46,0xe8,0x0c,0x3c,0x04,0xd0,0x19,
                                   0x78,0x45,0xce,0x0b,0x16,0xf9,0x76,0x23 };
  uint8_t cd[20], cm[8];
  sha1_init(&s); sha1_update(&s, "abc", 3); sha1_final(&s, d);
  if(memcmp(d, abc, 20)) return 1;
  hmac_sha1((const uint8_t *)"Jefe", 4, "what do ya want for nothing?", 28, NULL, 0, NULL, 0, d);
  if(memcmp(d, h2, 20)) return 2;
  wpa2_pbkdf2("password", "IEEE", d);
  if(memcmp(d, pmk1, 32)) return 3;
  aes_encrypt(fk, fp, d);
  if(memcmp(d, fc, 16)) return 4;
  key_wrap(fk, fp, 2, w);
  if(memcmp(w, kw, 24)) return 5;
  memcpy(cd, cpt, 20);
  ccmp(ctk, chdr, 0xB5039776E70CULL, cd, 20, cm, 0);
  if(memcmp(cd, cct, 20) || memcmp(cm, cct + 20, 8)) return 6;
  return 0;
}

/* --- the access point ----------------------------------------------------- */

enum { S_OFF, S_ASSOC, S_MSG1, S_MSG3, S_DONE };

const uint8_t wpa2ap_bssid[6] = { 0x02, 0x00, 0x5e, 0x10, 0x00, 0x01 };
/* What the access point announces and what a station must ask for: RSN,
 * version 1, group CCMP, one pairwise suite CCMP, one AKM PSK, no
 * capabilities. */
static const uint8_t ap_rsn[22] = { 0x30, 20, 1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 4,
                                    1, 0, 0x00, 0x0F, 0xAC, 2, 0x00, 0x00 };

static struct {
  int      on, state, tries, wrong_rsn_logged;
  uint8_t  pmk[32], sta[6];
  uint8_t  anonce[32], ptk[48], tk[16];
  int      have_tk;                       /* the station's frames must be protected from now on */
  uint8_t  gtk[16], gtk_next[16];
  int      gtk_id, gtk_pending;           /* a group message 1 awaits its answer */
  uint64_t gtk_pn, tx_pn, rx_pn, replay;
  uint8_t  sta_rsn[64]; unsigned sta_rsn_len;
  uint64_t deadline;                      /* when the pending message is sent again */
  uint8_t  pending[400]; unsigned pending_len; int pending_protected;
  uint64_t rekey_at, reauth_at, bcast_every, bcast_at;
  uint64_t attack_at[4];
  uint8_t  last_air[2400]; unsigned last_air_len;   /* the last unicast protected frame, as sent */
  uint16_t seq;
  uint32_t rng;
  uint8_t  sta_ip[4]; int have_ip;
  FILE    *pcap;
  int      undecr;
  int      forge, forged;                /* --ap-forge: a message 3 under keys of zeros before message 1 */
  unsigned forge_base;
  unsigned lose;                         /* --ap-lose N: the station's Nth EAPOL frame never arrives */
} A;

int wpa2ap_on(void) { return A.on; }

static void rnd(uint8_t *out, unsigned n)
{
  while(n--) { A.rng = A.rng * 1664525u + 1013904223u; *out++ = (uint8_t)(A.rng >> 24); }
}

/* --- the air, into a pcap (LINKTYPE_IEEE802_11, no FCS) ------------------ */

static void pcap_frame(const uint8_t *f, unsigned len)
{
  uint64_t us;
  uint32_t h[4];
  if(!A.pcap) return;
  us = B.pic.cycles * 1000000ull / CYCLES_HZ;
  h[0] = (uint32_t)(us / 1000000); h[1] = (uint32_t)(us % 1000000); h[2] = h[3] = len;
  fwrite(h, 4, 4, A.pcap);
  fwrite(f, 1, len, A.pcap);
  fflush(A.pcap);
}

/* A MAC header: frame control, duration 0, three addresses, the sequence. */
static unsigned hdr(uint8_t *f, uint16_t fc, const uint8_t *a1, const uint8_t *a2, const uint8_t *a3)
{
  f[0] = (uint8_t)fc; f[1] = (uint8_t)(fc >> 8); f[2] = f[3] = 0;
  memcpy(f + 4, a1, 6); memcpy(f + 10, a2, 6); memcpy(f + 16, a3, 6);
  f[22] = (uint8_t)(A.seq << 4); f[23] = (uint8_t)(A.seq >> 4);
  A.seq = (A.seq + 1) & 0x0FFF;
  return 24;
}

static unsigned put_elems(uint8_t *p, int with_rsn_of_sta)
{
  unsigned n = 0, sl = (unsigned)strlen(prism_ssid);
  static const uint8_t rates[6] = { 1, 4, 0x82, 0x84, 0x8b, 0x96 };
  p[n++] = 0; p[n++] = (uint8_t)sl; memcpy(p + n, prism_ssid, sl); n += sl;
  memcpy(p + n, rates, 6); n += 6;
  if(with_rsn_of_sta < 0) return n;
  if(with_rsn_of_sta) { memcpy(p + n, A.sta_rsn, A.sta_rsn_len); n += A.sta_rsn_len; }
  else { p[n++] = 3; p[n++] = 1; p[n++] = 6; memcpy(p + n, ap_rsn, sizeof(ap_rsn)); n += sizeof(ap_rsn); }
  return n;
}

/* The management frames a capture of a real association would hold: a
 * beacon (the network's name and its RSN element), the open
 * authentication, the association with the station's own RSN element. */
static void pcap_association(void)
{
  static const uint8_t all[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
  uint8_t f[256];
  unsigned n;
  if(!A.pcap) return;
  n = hdr(f, 0x0080, all, wpa2ap_bssid, wpa2ap_bssid);
  memset(f + n, 0, 8); n += 8;
  f[n++] = 100; f[n++] = 0; f[n++] = 0x11; f[n++] = 0x00;       /* interval; ESS, privacy */
  n += put_elems(f + n, 0);
  pcap_frame(f, n);
  n = hdr(f, 0x00B0, wpa2ap_bssid, A.sta, wpa2ap_bssid);
  f[n++] = 0; f[n++] = 0; f[n++] = 1; f[n++] = 0; f[n++] = 0; f[n++] = 0;
  pcap_frame(f, n);
  n = hdr(f, 0x00B0, A.sta, wpa2ap_bssid, wpa2ap_bssid);
  f[n++] = 0; f[n++] = 0; f[n++] = 2; f[n++] = 0; f[n++] = 0; f[n++] = 0;
  pcap_frame(f, n);
  n = hdr(f, 0x0000, wpa2ap_bssid, A.sta, wpa2ap_bssid);
  f[n++] = 0x11; f[n++] = 0; f[n++] = 10; f[n++] = 0;
  n += put_elems(f + n, 1);
  pcap_frame(f, n);
  n = hdr(f, 0x0010, A.sta, wpa2ap_bssid, wpa2ap_bssid);
  f[n++] = 0x11; f[n++] = 0; f[n++] = 0; f[n++] = 0; f[n++] = 1; f[n++] = 0xC0;
  n += put_elems(f + n, -1);
  pcap_frame(f, n);
}

/* --- frames to the station ------------------------------------------------ */

/* One data frame from `src` to `dst` through the access point: on the air,
 * then in the card's receive buffer as its firmware hands it to the host. */
static void to_air(const uint8_t *dst, const uint8_t *src, const uint8_t *llc, unsigned len,
                   int protect, const uint8_t *key, int keyid, uint64_t pn, int corrupt)
{
  uint8_t f[2400];
  unsigned n = hdr(f, protect ? 0x4208 : 0x0208, dst, wpa2ap_bssid, src);
  if(len > sizeof(f) - 64) return;
  if(protect) {
    uint8_t *h = f + n;
    h[0] = (uint8_t)pn; h[1] = (uint8_t)(pn >> 8); h[2] = 0; h[3] = (uint8_t)(0x20 | (keyid << 6));
    h[4] = (uint8_t)(pn >> 16); h[5] = (uint8_t)(pn >> 24); h[6] = (uint8_t)(pn >> 32); h[7] = (uint8_t)(pn >> 40);
    memcpy(h + 8, llc, len);
    ccmp(key, f, pn, h + 8, len, h + 8 + len, 0);
    if(corrupt) h[8 + len / 2] ^= 0x04;
    n += 8 + len + 8;
  } else {
    memcpy(f + n, llc, len);
    n += len;
  }
  pcap_frame(f, n);
  if(protect && !(dst[0] & 1)) { memcpy(A.last_air, f, n); A.last_air_len = n; }
  prism_receive_80211(f, n, A.undecr && protect);
  wpa2ap_stats.to_sta++;
}

static void air_again(void)
{
  if(!A.last_air_len) return;
  pcap_frame(A.last_air, A.last_air_len);
  prism_receive_80211(A.last_air, A.last_air_len, 0);
}

/* --- EAPOL-Key ------------------------------------------------------------ */

#define KI_VER2     0x0002
#define KI_PAIRWISE 0x0008
#define KI_INSTALL  0x0040
#define KI_ACK      0x0080
#define KI_MIC      0x0100
#define KI_SECURE   0x0200
#define KI_ENC      0x1000

/* LLC/SNAP 888E, then the EAPOL-Key frame; returns the whole length. The
 * MIC is computed with the KCK when the key information asks for one. */
static unsigned eapol_key(uint8_t *out, uint16_t info, const uint8_t *nonce, const uint8_t *rsc6,
                          const uint8_t *data, unsigned dlen, const uint8_t *kck)
{
  static const uint8_t snap[8] = { 0xAA, 0xAA, 0x03, 0, 0, 0, 0x88, 0x8E };
  uint8_t *e = out + 8, mic[20];
  unsigned body = 95 + dlen;
  memcpy(out, snap, 8);
  memset(e, 0, 99);
  e[0] = 2; e[1] = 3; e[2] = (uint8_t)(body >> 8); e[3] = (uint8_t)body;
  e[4] = 2;                                         /* descriptor: RSN */
  e[5] = (uint8_t)(info >> 8); e[6] = (uint8_t)info;
  e[7] = 0; e[8] = (info & KI_PAIRWISE) ? 16 : 0;   /* key length: CCMP's, pairwise messages */
  A.replay++;
  for(int i = 0; i < 8; i++) e[9 + i] = (uint8_t)(A.replay >> (56 - 8 * i));
  if(nonce) memcpy(e + 17, nonce, 32);
  if(rsc6) memcpy(e + 65, rsc6, 6);
  e[97] = (uint8_t)(dlen >> 8); e[98] = (uint8_t)dlen;
  if(dlen) memcpy(e + 99, data, dlen);
  if(info & KI_MIC) {
    hmac_sha1(kck, 16, e, 4 + body, NULL, 0, NULL, 0, mic);
    memcpy(e + 81, mic, 16);
  }
  return 8 + 4 + body;
}

static void send_pending(void)
{
  if(A.pending_protected) to_air(A.sta, wpa2ap_bssid, A.pending, A.pending_len, 1, A.tk, 0, ++A.tx_pn, 0);
  else to_air(A.sta, wpa2ap_bssid, A.pending, A.pending_len, 0, NULL, 0, 0, 0);
  wpa2ap_stats.eapol_to_sta++;
  A.deadline = board_ms() + 1000;
}

static void send_msg1(void)
{
  uint8_t kde[22] = { 0xDD, 20, 0x00, 0x0F, 0xAC, 4 }, d[20], aa_spa[12];
  rnd(A.anonce, 32);
  /* The PMKID, as hostapd puts it in message 1: HMAC-SHA1-128(PMK, "PMK
   * Name" || AA || SPA). A station has to step over it. */
  memcpy(aa_spa, wpa2ap_bssid, 6); memcpy(aa_spa + 6, A.sta, 6);
  hmac_sha1(A.pmk, 32, "PMK Name", 8, aa_spa, 12, NULL, 0, d);
  memcpy(kde + 6, d, 16);
  A.pending_len = eapol_key(A.pending, KI_VER2 | KI_PAIRWISE | KI_ACK, A.anonce, NULL, kde, sizeof(kde), NULL);
  A.pending_protected = A.have_tk;
  A.state = S_MSG1; A.tries = 1;
  board_log("ap: 4-way message 1 to the station%s", A.have_tk ? " (a new pairwise key, under the old one)" : "");
  send_pending();
}

/* The key data of message 3 and of the group message: our RSN element
 * (message 3 only), the GTK in its KDE, padded and wrapped with the KEK. */
static unsigned wrapped_gtk(uint8_t *out, int with_rsn, const uint8_t *gtk, int keyid)
{
  uint8_t p[96];
  unsigned n = 0;
  if(with_rsn) { memcpy(p, ap_rsn, sizeof(ap_rsn)); n = sizeof(ap_rsn); }
  p[n++] = 0xDD; p[n++] = 22; p[n++] = 0x00; p[n++] = 0x0F; p[n++] = 0xAC; p[n++] = 1;
  p[n++] = (uint8_t)keyid; p[n++] = 0;
  memcpy(p + n, gtk, 16); n += 16;
  if(n % 8) { p[n++] = 0xDD; while(n % 8) p[n++] = 0; }
  key_wrap(A.ptk + 16, p, (int)(n / 8), out);
  return n + 8;
}

static void rsc(uint8_t r[6]) { for(int i = 0; i < 6; i++) r[i] = (uint8_t)(A.gtk_pn >> (8 * i)); }

static void send_msg3(void)
{
  uint8_t kd[128], r[6];
  unsigned n = wrapped_gtk(kd, 1, A.gtk, A.gtk_id);
  rsc(r);
  A.pending_len = eapol_key(A.pending, KI_VER2 | KI_PAIRWISE | KI_INSTALL | KI_ACK | KI_MIC | KI_SECURE | KI_ENC,
                            A.anonce, r, kd, n, A.ptk);
  A.state = S_MSG3; A.tries = 1;
  board_log("ap: 4-way message 3 to the station (the group key wrapped, %u bytes)", n);
  send_pending();
}

/* What an attacker who does not know the passphrase can send to a station
 * that has just associated: a message 3 whose MIC and wrapped key data are
 * made with keys of zeros, the nonce zeros too. A station that checks it
 * against a PTK it has not derived yet (still zeros) answers message 4 and
 * installs a key the attacker knows. Ours must not answer. */
static void send_forged_msg3(void)
{
  static const uint8_t zero[32];
  uint8_t kd[64], p[48], f[8 + 99 + 64];
  unsigned n = 0, len;
  uint64_t keep = A.replay;
  p[n++] = 0xDD; p[n++] = 22; p[n++] = 0x00; p[n++] = 0x0F; p[n++] = 0xAC; p[n++] = 1;
  p[n++] = 1; p[n++] = 0;
  memset(p + n, 0x5A, 16); n += 16;
  key_wrap(zero, p, (int)(n / 8), kd);
  len = eapol_key(f, KI_VER2 | KI_PAIRWISE | KI_INSTALL | KI_ACK | KI_MIC | KI_SECURE | KI_ENC, zero, NULL, kd, n + 8, zero);
  A.replay = keep;
  A.forge_base = wpa2ap_stats.eapol_from_sta;
  board_log("ap: a forged message 3 to the station, its MIC under a key of zeros (--ap-forge)");
  to_air(A.sta, wpa2ap_bssid, f, len, 0, NULL, 0, 0, 0);
}

static void send_group1(void)
{
  uint8_t kd[64], r[6] = { 0 };
  unsigned n;
  rnd(A.gtk_next, 16);
  n = wrapped_gtk(kd, 0, A.gtk_next, A.gtk_id == 1 ? 2 : 1);
  A.pending_len = eapol_key(A.pending, KI_VER2 | KI_ACK | KI_MIC | KI_SECURE | KI_ENC, NULL, r, kd, n, A.ptk);
  A.pending_protected = 1;
  A.gtk_pending = 1; A.tries = 1;
  board_log("ap: group key message 1 to the station (key %d)", A.gtk_id == 1 ? 2 : 1);
  send_pending();
}

static void deauth(const char *why)
{
  board_log("ap: %s: the station is deauthenticated", why);
  wpa2ap_stats.deauths++;
  A.state = S_OFF; A.have_tk = 0; A.gtk_pending = 0;
  prism_ap_lost();
}

static void eapol_from_sta(const uint8_t *e, unsigned len)
{
  uint16_t info;
  uint64_t rc = 0;
  uint8_t mic[20], copy[400];
  unsigned body, dlen;
  wpa2ap_stats.eapol_from_sta++;
  if(A.lose && wpa2ap_stats.eapol_from_sta == A.lose) { board_log("ap: the station's EAPOL frame %u is lost on the air (--ap-lose)", A.lose); return; }
  if(len < 99 || len > sizeof(copy) || e[1] != 3 || e[4] != 2) { board_log("ap: an EAPOL frame that is not an RSN key frame, dropped"); return; }
  body = (unsigned)(e[2] << 8 | e[3]);
  dlen = (unsigned)(e[97] << 8 | e[98]);
  if(body + 4 > len || dlen + 95 > body) { board_log("ap: an EAPOL-Key frame whose lengths do not fit, dropped"); return; }
  info = (uint16_t)(e[5] << 8 | e[6]);
  for(int i = 0; i < 8; i++) rc = rc << 8 | e[9 + i];
  if(rc != A.replay) { board_log("ap: EAPOL-Key with replay counter %llu, expected %llu, dropped", (unsigned long long)rc, (unsigned long long)A.replay); return; }
  if(!(info & KI_MIC) || (info & 7) != KI_VER2) { board_log("ap: EAPOL-Key %04X without a MIC or not HMAC-SHA1/AES, dropped", info); return; }
  if(A.state == S_MSG1 && (info & KI_PAIRWISE)) {
    /* message 2: the station's nonce gives the PTK, the MIC proves its PMK */
    uint8_t b[76], ptk[48];
    const uint8_t *sn = e + 17;
    int aa_first = memcmp(wpa2ap_bssid, A.sta, 6) < 0, an_first = memcmp(A.anonce, sn, 32) < 0;
    memcpy(b, aa_first ? wpa2ap_bssid : A.sta, 6); memcpy(b + 6, aa_first ? A.sta : wpa2ap_bssid, 6);
    memcpy(b + 12, an_first ? A.anonce : sn, 32); memcpy(b + 44, an_first ? sn : A.anonce, 32);
    prf(A.pmk, 32, "Pairwise key expansion", b, 76, ptk, 48);
    memcpy(copy, e, body + 4); memset(copy + 81, 0, 16);
    hmac_sha1(ptk, 16, copy, body + 4, NULL, 0, NULL, 0, mic);
    if(memcmp(mic, e + 81, 16)) {
      wpa2ap_stats.mic_failures++;
      board_log("ap: message 2's MIC is wrong: not our passphrase");
      return;
    }
    if(dlen != A.sta_rsn_len || memcmp(e + 99, A.sta_rsn, dlen)) {
      board_log("ap: message 2's RSN element is not the association's");
      deauth("RSN element mismatch");
      return;
    }
    memcpy(A.ptk, ptk, 48);
    board_log("ap: 4-way message 2 from the station, MIC good");
    send_msg3();
    return;
  }
  memcpy(copy, e, body + 4); memset(copy + 81, 0, 16);
  hmac_sha1(A.ptk, 16, copy, body + 4, NULL, 0, NULL, 0, mic);
  if(memcmp(mic, e + 81, 16)) { wpa2ap_stats.mic_failures++; board_log("ap: EAPOL-Key %04X with a wrong MIC, dropped", info); return; }
  if(A.state == S_MSG3 && (info & KI_PAIRWISE)) {
    memcpy(A.tk, A.ptk + 32, 16);
    A.have_tk = 1; A.tx_pn = 0; A.rx_pn = 0;
    A.state = S_DONE; A.pending_len = 0;
    wpa2ap_stats.handshakes++;
    board_log("ap: 4-way message 4 from the station: keys installed, the port is open");
    return;
  }
  if(A.gtk_pending && !(info & KI_PAIRWISE)) {
    memcpy(A.gtk, A.gtk_next, 16);
    A.gtk_id = A.gtk_id == 1 ? 2 : 1; A.gtk_pn = 0;
    A.gtk_pending = 0; A.pending_len = 0;
    wpa2ap_stats.group_rekeys++;
    board_log("ap: group key message 2 from the station: key %d in use", A.gtk_id);
    return;
  }
  board_log("ap: EAPOL-Key %04X not expected now, dropped", info);
}

/* --- frames from the station ---------------------------------------------- */

static void data_from_sta(const uint8_t *dst, const uint8_t *llc, unsigned len, int was_protected)
{
  static const uint8_t snap_eapol[8] = { 0xAA, 0xAA, 0x03, 0, 0, 0, 0x88, 0x8E };
  (void)dst;
  if(len >= 8 && !memcmp(llc, snap_eapol, 8)) {
    if(A.have_tk && !was_protected) { wpa2ap_stats.plain_dropped++; board_log("ap: an EAPOL frame in clear after the keys, dropped"); return; }
    eapol_from_sta(llc + 8, len - 8);
    return;
  }
  if(!was_protected || A.state < S_DONE) {
    wpa2ap_stats.plain_dropped++;
    board_log("ap: a data frame in clear (%u bytes), dropped: the port is closed to it", len);
    return;
  }
  /* an echo reply to one of our probes, an ARP reply to our broadcast */
  if(len >= 8 + 28 && llc[6] == 0x08 && llc[7] == 0x06 && llc[15] == 2 && !memcmp(llc + 8 + 18, wpa2ap_bssid, 6)) {
    wpa2ap_stats.arp_replies++;
    board_log("ap: the station answered the broadcast ARP request");
    return;
  }
  if(len >= 8 + 28 && llc[6] == 0x08 && llc[7] == 0x00 && llc[8 + 9] == 1 && llc[8 + 20] == 0 && llc[8 + 24] == 0xA9) {
    wpa2ap_stats.echo_replies++;
    board_log("ap: echo reply from the station (probe %u)", llc[8 + 27]);
    return;
  }
  /* what the station's IP is, for the probes */
  if(len >= 8 + 20 && llc[6] == 0x08 && llc[7] == 0x00 && (llc[8 + 12] | llc[8 + 13] | llc[8 + 14] | llc[8 + 15])) {
    memcpy(A.sta_ip, llc + 8 + 12, 4); A.have_ip = 1;
  }
  wpa2ap_stats.from_sta++;
  wpa2ap_to_network(llc, len);
}

void wpa2ap_from_station(const uint8_t *buf, unsigned size)
{
  uint16_t txc = (uint16_t)(buf[12] | buf[13] << 8), fc = (uint16_t)(buf[14] | buf[15] << 8);
  unsigned len = (unsigned)(buf[44] | buf[45] << 8);
  uint8_t f[2400], mic[8];
  if(len > size - 60 || len > sizeof(f) - 24) return;
  if(A.state == S_OFF) return;
  if(!(txc & 0x0008)) {
    /* An 802.3 frame: the card builds the 802.11 header itself and, told
     * that the host encrypts, sends the payload as it is. */
    unsigned n = hdr(f, 0x0108, wpa2ap_bssid, A.sta, buf + 46);
    memcpy(f + n, buf + 60, len);
    pcap_frame(f, n + len);
    data_from_sta(buf + 46, buf + 60, len, 0);
    return;
  }
  if((fc & 0x000C) != 0x0008 || !(fc & 0x0100) || (fc & 0x0200)) {
    board_log("ap: a frame with frame control %04X: not data to the DS, lost", fc);
    return;
  }
  /* The card fills address 2 and the sequence number (hostap_wlan.h); the
   * rest of the header is the host's. */
  hdr(f, fc, buf + 18, A.sta, buf + 30);
  memcpy(f + 24, buf + 60, len);
  pcap_frame(f, 24 + len);
  if(memcmp(buf + 18, wpa2ap_bssid, 6)) { board_log("ap: a frame to another BSSID, not ours"); return; }
  if(!(fc & 0x4000)) { data_from_sta(buf + 30, f + 24, len, 0); return; }
  if(!A.have_tk || len < 16) { wpa2ap_stats.undecryptable++; board_log("ap: a protected frame and no pairwise key, dropped"); return; }
  {
    const uint8_t *h = f + 24;
    uint64_t pn = (uint64_t)h[0] | (uint64_t)h[1] << 8 | (uint64_t)h[4] << 16 | (uint64_t)h[5] << 24 |
                  (uint64_t)h[6] << 32 | (uint64_t)h[7] << 40;
    if(!(h[3] & 0x20) || (h[3] >> 6) != 0) { wpa2ap_stats.undecryptable++; board_log("ap: CCMP header %02X: not key 0 with an extended IV, dropped", h[3]); return; }
    ccmp(A.tk, f, pn, f + 32, len - 16, mic, 1);
    if(memcmp(mic, f + 24 + len - 8, 8)) {
      wpa2ap_stats.undecryptable++;
      board_log("ap: CCMP MIC wrong on a frame from the station (PN %llu), dropped", (unsigned long long)pn);
      return;
    }
    if(pn <= A.rx_pn) { wpa2ap_stats.sta_replays++; board_log("ap: the station's PN %llu is not above %llu, dropped", (unsigned long long)pn, (unsigned long long)A.rx_pn); return; }
    A.rx_pn = pn;
    wpa2ap_stats.decrypted++;
    data_from_sta(buf + 30, f + 32, len - 16, 1);
  }
}

/* --- frames from the network ---------------------------------------------- */

void wpa2ap_to_station(const uint8_t *src, const uint8_t *llc, unsigned len)
{
  if(A.state < S_DONE || !A.have_tk) { wpa2ap_stats.held_back++; return; }   /* the port is closed */
  to_air(A.sta, src, llc, len, 1, A.tk, 0, ++A.tx_pn, 0);
}

/* An ICMP echo request to the station, from the access point's own address
 * (the gateway's in this model), numbered: the station answers what it
 * accepted, and only that. */
static unsigned echo(uint8_t *p, uint8_t number)
{
  static const uint8_t snap[8] = { 0xAA, 0xAA, 0x03, 0, 0, 0, 0x08, 0x00 };
  static const uint8_t gw[4] = { 10, 0, 0, 1 };
  uint8_t *ip = p + 8, *ic = ip + 20;
  uint32_t s = 0;
  memcpy(p, snap, 8);
  memset(ip, 0, 28);
  ip[0] = 0x45; ip[3] = 28; ip[8] = 64; ip[9] = 1;
  memcpy(ip + 12, gw, 4); memcpy(ip + 16, A.sta_ip, 4);
  for(int i = 0; i < 20; i += 2) s += (uint32_t)(ip[i] << 8 | ip[i + 1]);
  while(s >> 16) s = (s & 0xFFFF) + (s >> 16);
  ip[10] = (uint8_t)(~s >> 8); ip[11] = (uint8_t)~s;
  ic[0] = 8; ic[4] = 0xA9; ic[5] = 0x01; ic[6] = 0; ic[7] = number;
  s = (uint32_t)(ic[0] << 8) + (uint32_t)(ic[4] << 8 | ic[5]) + (uint32_t)(ic[6] << 8 | ic[7]);
  while(s >> 16) s = (s & 0xFFFF) + (s >> 16);
  ic[2] = (uint8_t)(~s >> 8); ic[3] = (uint8_t)~s;
  return 8 + 28;
}

static void attack(int kind)
{
  uint8_t p[64];
  unsigned n;
  if(A.state < S_DONE || !A.have_ip) { board_log("ap: probe %d not sent, the station has no address yet", kind); return; }
  n = echo(p, (uint8_t)kind);
  switch(kind) {
    case 0:
      board_log("ap: probe 0, an echo request under the pairwise key (the witness)");
      to_air(A.sta, wpa2ap_bssid, p, n, 1, A.tk, 0, ++A.tx_pn, 0);
      break;
    case 1:
      board_log("ap: probe 1, the witness's frame again, byte for byte (a replay)");
      air_again();
      break;
    case 2:
      board_log("ap: probe 2, an echo request with one bit of its ciphertext flipped");
      to_air(A.sta, wpa2ap_bssid, p, n, 1, A.tk, 0, ++A.tx_pn, 1);
      break;
    case 3:
      board_log("ap: probe 3, an echo request in clear");
      to_air(A.sta, wpa2ap_bssid, p, n, 0, NULL, 0, 0, 0);
      break;
  }
}

/* A broadcast ARP request for the station's address, under the group key. */
static void bcast_arp(void)
{
  static const uint8_t all[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
  static const uint8_t head[16] = { 0xAA, 0xAA, 0x03, 0, 0, 0, 0x08, 0x06, 0, 1, 0x08, 0x00, 6, 4, 0, 1 };
  static const uint8_t gw[4] = { 10, 0, 0, 1 };
  uint8_t p[8 + 28];
  if(A.state < S_DONE || !A.have_ip) return;
  memcpy(p, head, 16);
  memcpy(p + 16, wpa2ap_bssid, 6); memcpy(p + 22, gw, 4);
  memset(p + 26, 0, 6); memcpy(p + 32, A.sta_ip, 4);
  wpa2ap_stats.bcast_sent++;
  to_air(all, wpa2ap_bssid, p, sizeof(p), 1, A.gtk, A.gtk_id, ++A.gtk_pn, 0);
}

/* --- association, time ----------------------------------------------------- */

/* The station asks to associate: `rsn` is what its host put in FC48 (NULL:
 * nothing), `flags` its FC28. Returns 0 when the access point takes it. */
int wpa2ap_associate(const uint8_t *sta, const uint8_t *rsn, unsigned rsn_len, uint16_t flags)
{
  const char *why = NULL;
  if(!rsn || rsn_len < 22) why = "no RSN element in the association request";
  else if(rsn[0] != 0x30 || rsn[1] + 2u != rsn_len || rsn[2] != 1 || rsn[3] != 0) why = "an RSN element that is not version 1";
  else if(memcmp(rsn + 4, ap_rsn + 4, 4)) why = "a group cipher that is not CCMP";
  else if(rsn[8] != 1 || rsn[9] != 0 || memcmp(rsn + 10, ap_rsn + 10, 4)) why = "a pairwise cipher that is not CCMP alone";
  else if(rsn[14] != 1 || rsn[15] != 0 || memcmp(rsn + 16, ap_rsn + 16, 4)) why = "a key management that is not PSK alone";
  else if(!(flags & 0x0001)) why = "privacy not invoked (FC28 bit 0)";
  if(why) {
    if(!A.wrong_rsn_logged) board_log("ap: association refused: %s", why);
    A.wrong_rsn_logged = 1;
    wpa2ap_stats.assoc_refused++;
    A.state = S_OFF;
    return 1;
  }
  memcpy(A.sta, sta, 6);
  memcpy(A.sta_rsn, rsn, rsn_len); A.sta_rsn_len = rsn_len;
  A.state = S_ASSOC; A.have_tk = 0; A.gtk_pending = 0; A.pending_len = 0;
  A.deadline = board_ms() + 100;
  wpa2ap_stats.assocs++;
  pcap_association();
  board_log("ap: the station is associated (RSN: CCMP, PSK); the 4-way handshake starts");
  return 0;
}

void wpa2ap_gone(void) { A.state = S_OFF; A.have_tk = 0; }

void wpa2ap_tick(void)
{
  uint64_t now;
  if(!A.on || A.state == S_OFF) return;
  now = board_ms();
  if(A.state == S_ASSOC) {
    if(now < A.deadline) return;
    if(A.forge && !A.forged) { A.forged = 1; A.deadline = now + 600; send_forged_msg3(); return; }
    if(A.forged == 1) {
      A.forged = 2;
      board_log("ap: the forged message 3 was %s", wpa2ap_stats.eapol_from_sta == A.forge_base ? "not answered" : "ANSWERED");
    }
    send_msg1();
    return;
  }
  if((A.state == S_MSG1 || A.state == S_MSG3 || A.gtk_pending) && now >= A.deadline) {
    /* as hostapd: a second apart, four times, then the station is out */
    if(++A.tries > 4) { deauth(A.gtk_pending ? "group key handshake timeout" : "4-way handshake timeout"); return; }
    board_log("ap: no answer, the message again (%d of 4)", A.tries);
    wpa2ap_stats.retries++;
    send_pending();
    return;
  }
  if(A.state != S_DONE || A.gtk_pending) return;
  if(A.rekey_at && now >= A.rekey_at) { A.rekey_at = 0; send_group1(); return; }
  if(A.reauth_at && now >= A.reauth_at) { A.reauth_at = 0; send_msg1(); return; }
  if(A.bcast_every && now >= A.bcast_at) { A.bcast_at = now + A.bcast_every; bcast_arp(); }
  for(int k = 0; k < 4; k++) if(A.attack_at[k] && now >= A.attack_at[k]) { A.attack_at[k] = 0; attack(k); }
}

int wpa2ap_start(const char *passphrase, const char *pcap_path)
{
  int r = selftest();
  if(r) { fprintf(stderr, "wpa2ap: self-test %d failed\n", r); return 1; }
  A.on = 1;
  A.rng = 0x1905BEEF;
  wpa2_pbkdf2(passphrase, prism_ssid, A.pmk);
  rnd(A.gtk, 16); A.gtk_id = 1;
  if(pcap_path) {
    static const uint32_t gh[6] = { 0xa1b2c3d4, 0x00040002, 0, 0, 65535, 105 };
    A.pcap = fopen(pcap_path, "wb");
    if(!A.pcap) { perror(pcap_path); return 1; }
    fwrite(gh, 4, 6, A.pcap);
  }
  board_log("ap: WPA2-PSK, CCMP, network \"%s\" (crypto self-test passed)", prism_ssid);
  return 0;
}

void wpa2ap_schedule(int what, double at_seconds)
{
  uint64_t ms = (uint64_t)(at_seconds * 1000);
  switch(what) {
    case WPA2AP_REKEY:  A.rekey_at = ms; break;
    case WPA2AP_REAUTH: A.reauth_at = ms; break;
    case WPA2AP_BCAST:  A.bcast_every = ms; A.bcast_at = ms; break;
    case WPA2AP_PROBES: for(int k = 0; k < 4; k++) A.attack_at[k] = ms + 1500u * (unsigned)k; break;
    case WPA2AP_UNDECR: A.undecr = 1; break;
    case WPA2AP_FORGE:  A.forge = 1; break;
    case WPA2AP_LOSE:   A.lose = (unsigned)at_seconds; break;
  }
}

void wpa2ap_report(void)
{
  const struct wpa2ap_stats *s = &wpa2ap_stats;
  if(!A.on) return;
  board_log("ap: %u association(s), %u refused, %u handshake(s), %u group rekey(s), %u retransmission(s), %u deauthentication(s)",
            s->assocs, s->assoc_refused, s->handshakes, s->group_rekeys, s->retries, s->deauths);
  board_log("ap: from the station %u frames decrypted, %u to the network, %u undecryptable, %u replayed, %u in clear dropped, %u wrong EAPOL MIC",
            s->decrypted, s->from_sta, s->undecryptable, s->sta_replays, s->plain_dropped, s->mic_failures);
  board_log("ap: to the station %u frames, %u held back before the keys; %u broadcast ARP, %u answered; echo replies %u",
            s->to_sta, s->held_back, s->bcast_sent, s->arp_replies, s->echo_replies);
  if(A.pcap) fclose(A.pcap);
}
