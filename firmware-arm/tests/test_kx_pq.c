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

/* nab_kx_vm.c's entropy: the vectors' coins, so the renewal is repeatable. */
int ieee80211_rng_key_bytes(uint8_t *out, uint32_t len);
int ieee80211_rng_key_bytes(uint8_t *out, uint32_t len)
{
  uint32_t i;
  for(i = 0; i < len; i++) out[i] = (uint8_t)(100 + i);
  return 1;
}
int nab_kx_vm_use(const uint8_t *key);
int nab_kx_vm_renew(const uint8_t *in, uint32_t len, uint8_t *out, uint8_t *scratch, uint32_t slen);
extern uint8_t nab_kx_pq, nab_kx_key[32];

#ifdef NAB_KX_COMMIT
int nab_kx_vm_begin(uint8_t *pub);
int nab_kx_vm_encap(const uint8_t *ek, uint8_t *ct, uint8_t *scratch, uint32_t len);
int nab_kx_vm_commit(const uint8_t *cw, uint8_t *nr);
int nab_kx_vm_reveal(const uint8_t *nw);
int nab_kx_vm_finish(const uint8_t *w, uint8_t *key, uint8_t *check);
static uint8_t pq3[96], nn3[64];
static const uint8_t *pq_ss_pq(const uint8_t *ek, const uint8_t *ct)
{
  memcpy(pq3, pq_ss, 32);
  sha256(pq3 + 32, ek, NAB_MLKEM_EK);
  sha256(pq3 + 64, ct, NAB_MLKEM_CT);
  return pq3;
}
static const uint8_t *cm_nn(void)
{
  memcpy(nn3, cm_nr, 32);
  memcpy(nn3 + 32, cm_nw, 32);
  return nn3;
}
#endif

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

  /* The renewal (kxRenew), against the Terrier's derive_rekey. */
  {
    static uint8_t out[NAB_MLKEM_CT + 32];
    uint8_t kz[96], next[32], bad[32];
    for(i = 0; i < 32; i++) kz[i] = (uint8_t)(32 + i);
    memset(ek, 1, sizeof ek); sha256(kz + 32, ek, sizeof ek);
    memset(ct, 2, sizeof ct); sha256(kz + 64, ct, sizeof ct);
    nab_kx_derive_rekey(next, rk_old, kz);
    check("the Karotz's renewal vector (karotz/test/unit.c RKEY)", next, kz_next, 32);
    load(VEC "/ek.bin", ek, sizeof ek);

    nab_kx_vm_use(rk_old);
    if(nab_kx_vm_renew(ek, sizeof ek, out, scratch, NAB_MLKEM_SCRATCH) == (int)sizeof out)
      printf("  ok    kxRenew ek gives the ciphertext and its HMAC\n");
    else { printf("  FAIL  kxRenew ek\n"); fails++; }
    check("the ciphertext", out, want_ct, NAB_MLKEM_CT);
    check("its HMAC under the old key", out + NAB_MLKEM_CT, rk_tag, 32);
    check("the old key still in use until the warren confirms", nab_kx_key, rk_old, 32);
    memcpy(bad, rk_ok, 32); bad[0] ^= 1;
    if(nab_kx_vm_renew(bad, 32, next, NULL, 0) < 0 && !memcmp(nab_kx_key, rk_old, 32) && !nab_kx_pq)
      printf("  ok    a wrong confirmation keeps the old key\n");
    else { printf("  FAIL  a wrong confirmation was taken\n"); fails++; }
    nab_kx_vm_renew(ek, sizeof ek, out, scratch, NAB_MLKEM_SCRATCH);
    if(nab_kx_vm_renew(rk_ok, 32, next, NULL, 0) == 32 && nab_kx_pq)
      printf("  ok    the warren's confirmation installs the renewed key\n");
    else { printf("  FAIL  the confirmation was refused\n"); fails++; }
    check("the renewed key, returned", next, rk_next, 32);
    check("the renewed key, in use", nab_kx_key, rk_next, 32);
  }

#ifdef NAB_KX_COMMIT
  /* Adoption v3 (kx_commit): the warren's commitment, the rabbit's nonce,
     the reveal, through nab_kx_vm.c as the opcodes call it. */
  {
    static uint8_t ct3[NAB_MLKEM_CT + 32];
    uint8_t pub[32], nr[32], bad[32], k3[37], w3[32], c3[5];
    int run;
    memcpy(priv, pq_wpriv, 32);
    if(!nab_kx_derive_commit(w3, c3, priv, cm_rpub, cm_rpub, pq_wpub, pq_ss_pq(ek, want_ct), cm_nn())) {
      printf("  FAIL  derive_commit refused\n"); fails++;
    }
    check("the warren's v3 key (derive_commit)", w3, cm_key, 32);
    check("the warren's v3 colours", c3, cm_check, 5);
    for(run = 0; run < 3; run++) {
      nab_kx_vm_begin(pub);
      if(run == 0) check("kxBegin's key is the vector's", pub, cm_rpub, 32);
      if(!nab_kx_vm_encap(ek, ct3, scratch, NAB_MLKEM_SCRATCH)) { printf("  FAIL  encap\n"); fails++; }
      if(!nab_kx_vm_commit(cm_commit, nr)) { printf("  FAIL  commit\n"); fails++; }
      if(run == 0) check("the rabbit's nonce", nr, cm_nr, 32);
      if(run == 0) {
        memcpy(bad, cm_nw, 32); bad[5] ^= 1;
        if(!nab_kx_vm_reveal(bad) && !nab_kx_vm_finish(pq_wpub, k3, k3 + 32))
          printf("  ok    a nonce that is not the committed one: no key\n");
        else { printf("  FAIL  a wrong reveal gave a key\n"); fails++; }
      } else if(run == 1) {
        if(!nab_kx_vm_finish(pq_wpub, k3, k3 + 32))
          printf("  ok    committed, never revealed: no key (no v2 fallback)\n");
        else { printf("  FAIL  a commitment without its reveal gave a key\n"); fails++; }
      } else {
        if(nab_kx_vm_reveal(cm_nw) && nab_kx_vm_finish(pq_wpub, k3, k3 + 32)) {
          check("the rabbit's v3 key", k3, cm_key, 32);
          check("the rabbit's v3 colours", k3 + 32, cm_check, 5);
        } else { printf("  FAIL  the right reveal was refused\n"); fails++; }
      }
    }
  }
#endif

  printf(fails ? "== %d FAILED\n" : "== all passed\n", fails);
  return fails != 0;
}
