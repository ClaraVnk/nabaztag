/*
 * aes_one_schedule (apply-mods.py, 2026-12-15): aes128.c and cmac.c after
 * the step, against the same two files before it (prefixed old_ by the
 * Makefile). FIPS-197 appendix C.1 both ways, then random keys and blocks:
 * the two builds agree, and decryption undoes encryption.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "net/aes128.h"
#include "net/cmac.h"

void old_aes128_dec_init(struct aes128_dec *ctx, const uint8_t key[16]);
void old_aes128_dec_block(const struct aes128_dec *ctx, uint8_t out[16], const uint8_t in[16]);
void old_aes128_encrypt_block(const uint8_t key[16], uint8_t out[16], const uint8_t in[16]);
int32_t old_aes_key_unwrap(const uint8_t kek[16], const uint8_t *wrapped, uint32_t wlen, uint8_t *out);
void old_aes_cmac(uint8_t tag[CMAC_TAG], const uint8_t key[16], const uint8_t *msg, uint32_t len);

#ifndef AES_ONE_N
#define AES_ONE_N 20000
#endif

static uint32_t seed = 0x1218;
static uint8_t rnd(void) { seed = seed * 1664525u + 1013904223u; return (uint8_t)(seed >> 24); }

int main(void)
{
  static const uint8_t key[16] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15};
  static const uint8_t pt[16] = {0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff};
  static const uint8_t ct[16] = {0x69,0xc4,0xe0,0xd8,0x6a,0x7b,0x04,0x30,0xd8,0xcd,0xb7,0x80,0x70,0xb4,0xc5,0x5a};
  struct aes128_dec n, o;
  uint8_t a[16], b[16], k[16], x[16];
  uint8_t w[40], ua[32], ub[32], msg[64], ta[CMAC_TAG], tb[CMAC_TAG];
  unsigned i, j, bad = 0;

  aes128_encrypt_block(key, a, pt);
  if (memcmp(a, ct, 16)) { printf("  FAIL  FIPS-197 C.1, cipher\n"); bad++; }
  aes128_dec_init(&n, key);
  aes128_dec_block(&n, a, ct);
  if (memcmp(a, pt, 16)) { printf("  FAIL  FIPS-197 C.1, inverse cipher\n"); bad++; }
  if (!bad) printf("  ok    FIPS-197 C.1: cipher and inverse cipher\n");

  for (i = 0; i < AES_ONE_N; i++) {
    for (j = 0; j < 16; j++) { k[j] = rnd(); x[j] = rnd(); }
    aes128_dec_init(&n, k); old_aes128_dec_init(&o, k);
    if (memcmp(n.rk, o.rk, sizeof n.rk)) bad++;
    aes128_encrypt_block(k, a, x); old_aes128_encrypt_block(k, b, x);
    if (memcmp(a, b, 16)) bad++;
    aes128_dec_block(&n, b, a);
    if (memcmp(b, x, 16)) bad++;                 /* decryption undoes encryption */
    aes128_dec_block(&n, a, x); old_aes128_dec_block(&o, b, x);
    if (memcmp(a, b, 16)) bad++;
    if (i < 2000) {
      for (j = 0; j < sizeof w; j++) w[j] = rnd();
      for (j = 0; j < sizeof msg; j++) msg[j] = rnd();
      memset(ua, 0, sizeof ua); memset(ub, 0, sizeof ub);
      if (aes_key_unwrap(k, w, sizeof w, ua) != old_aes_key_unwrap(k, w, sizeof w, ub) ||
          memcmp(ua, ub, sizeof ua)) bad++;
      aes_cmac(ta, k, msg, i % 65); old_aes_cmac(tb, k, msg, i % 65);
      if (memcmp(ta, tb, CMAC_TAG)) bad++;
    }
  }
  if (bad) { printf("  FAIL  %u differences\n", bad); return 1; }
  printf("  ok    %d random keys and blocks: key schedule, cipher, inverse cipher; 2000 unwraps and CMACs: old and new alike\n", AES_ONE_N);
  return 0;
}
