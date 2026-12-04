/* The hybrid adoption exchange (adoption_pq): nab_mlkem.c's encapsulation
 * and nab_kx_derive_hybrid, against OpenSSL's values (vectors_kx_pq.py). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "net/nab_kx.h"
#include "net/nab_mlkem.h"
#include "net/sha256.h"
#include "vectors_kx_pq.h"

static int fails;

/* What TweetNaCl, patched as the firmware builds it, calls. */
void randombytes(unsigned char *x, unsigned long long n);
void randombytes(unsigned char *x, unsigned long long n) { (void)x; (void)n; }
void nab_verify_tick(void);
void nab_verify_tick(void) { }

static void check(const char *what, const uint8_t *got, const uint8_t *want, size_t n)
{
  if(memcmp(got, want, n) == 0) printf("  ok    %s\n", what);
  else { printf("  FAIL  %s\n", what); fails++; }
}

static void load(const char *path, uint8_t *buf, size_t n)
{
  FILE *f = fopen(path, "rb");
  if(!f || fread(buf, 1, n, f) != n) { printf("  FAIL  cannot read %s\n", path); exit(1); }
  fclose(f);
}

int main(void)
{
  static uint8_t ek[NAB_MLKEM_EK], want_ct[NAB_MLKEM_CT], ct[NAB_MLKEM_CT];
  static uint8_t scratch[NAB_MLKEM_SCRATCH + 3];
  uint8_t ss[32], pq[96], key[32], chk[5], wkey[32], wchk[5], priv[32];
  size_t i;

  load(VEC "/ek.bin", ek, sizeof ek);
  load(VEC "/ct.bin", want_ct, sizeof want_ct);

  /* Scratch off by three bytes: the arena aligns itself. */
  if(!nab_mlkem_encaps(ct, ss, ek, pq_coins, scratch + 3, NAB_MLKEM_SCRATCH)) {
    printf("  FAIL  encapsulation refused\n"); fails++;
  }
  check("the ciphertext is OpenSSL's to decapsulate", ct, want_ct, sizeof ct);
  check("the shared secret is OpenSSL's", ss, pq_ss, 32);
  for(i = 0; i < sizeof scratch; i++) if(scratch[i]) break;
  if(i == sizeof scratch) printf("  ok    the scratch is wiped\n");
  else { printf("  FAIL  the scratch holds data at %zu\n", i); fails++; }

  if(!nab_mlkem_encaps(ct, ss, ek, pq_coins, scratch, 8192))
    printf("  ok    too little scratch is a refusal, not an overflow\n");
  else { printf("  FAIL  8 KB of scratch was enough?\n"); fails++; }

  ek[0] = 0xff; ek[1] = 0xff;                /* first coefficient 4095 >= q */
  if(!nab_mlkem_encaps(ct, ss, ek, pq_coins, scratch, NAB_MLKEM_SCRATCH))
    printf("  ok    a key with a coefficient past q is refused (FIPS 203 7.2)\n");
  else { printf("  FAIL  a bad key was accepted\n"); fails++; }
  load(VEC "/ek.bin", ek, sizeof ek);

  /* Both ends of the exchange, the rabbit's and the warren's. */
  memcpy(pq, pq_ss, 32);
  sha256(pq + 32, ek, sizeof ek);
  sha256(pq + 64, want_ct, sizeof want_ct);
  memcpy(priv, pq_rpriv, 32);
  if(!nab_kx_derive_hybrid(key, chk, priv, pq_wpub, pq_rpub, pq_wpub, pq)) { printf("  FAIL  refused\n"); fails++; }
  memcpy(priv, pq_wpriv, 32);
  if(!nab_kx_derive_hybrid(wkey, wchk, priv, pq_rpub, pq_rpub, pq_wpub, pq)) { printf("  FAIL  refused\n"); fails++; }
  check("the rabbit's hybrid key", key, pq_key, 32);
  check("the warren's hybrid key", wkey, pq_key, 32);
  check("the rabbit's colours", chk, pq_check, 5);
  check("the warren's colours", wchk, pq_check, 5);
  pq[0] ^= 1;
  memcpy(priv, pq_rpriv, 32);
  nab_kx_derive_hybrid(key, chk, priv, pq_wpub, pq_rpub, pq_wpub, pq);
  if(memcmp(key, pq_key, 32) != 0) printf("  ok    another ML-KEM secret, another key\n");
  else { printf("  FAIL  the ML-KEM secret does not count\n"); fails++; }

  printf(fails ? "== %d FAILED\n" : "== all passed\n", fails);
  return fails != 0;
}
