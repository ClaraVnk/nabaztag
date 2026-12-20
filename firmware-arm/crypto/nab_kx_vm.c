/**
 * @file nab_kx_vm.c
 * @brief What the bootloader's adoption opcodes call; see ADOPTION-KEY.md.
 *
 * The private key never reaches Metal: kxBegin keeps it here and returns
 * only the public key; kxFinish wipes it. Once the bootloader has handed
 * over to a runtime bytecode (OPbytecode), nab_kx_latched is set and every
 * entry point refuses: the runtime is the warren's code, not ours.
 */
#include <string.h>

#include "net/nab_kx.h"
#ifdef NAB_KX_PQ
#include "net/nab_mlkem.h"
#include "net/sha256.h"
#endif

/* The entropy pool (nab_rng.h), through the driver's gate: 0 until the pool
   has accrued its minimum credit, and the bootloader then asks again on its
   next pass rather than drawing a key from a timer. A long-lived key is the
   one thing here that must never come from a state an observer can search. */
extern int ieee80211_rng_key_bytes(uint8_t *out, uint32_t len);

uint8_t nab_kx_latched;
uint8_t nab_kx_key[NAB_KX_KEY];
uint8_t nab_kx_key_set;

static uint8_t kx_priv[32], kx_pub[NAB_KX_PUB], kx_have;
#ifdef NAB_KX_COMMIT
static uint8_t kx_cs;   /* kx_commit, below */
#endif

int nab_kx_vm_begin(uint8_t pub[NAB_KX_PUB])
{
  if(nab_kx_latched) return 0;
  if(!ieee80211_rng_key_bytes(kx_priv, sizeof kx_priv)) return 0;
  nab_kx_keypair(kx_pub, kx_priv);
  memcpy(pub, kx_pub, NAB_KX_PUB);
  kx_have = 1;
#ifdef NAB_KX_COMMIT
  kx_cs = 0;
#endif
  return 1;
}

#ifdef NAB_KX_PQ
/* adoption_pq: the ML-KEM secret, then SHA-256 of the warren's key and of
   the ciphertext, for kxFinish; kx_pq is 1 when they are there, 2 when
   the encapsulation failed: kxFinish then refuses rather than fall back to
   X25519 alone. */
static uint8_t kx_pqin[96], kx_pq;

int nab_kx_vm_encap(const uint8_t ek[NAB_MLKEM_EK], uint8_t ct[NAB_MLKEM_CT],
                    uint8_t *scratch, uint32_t len)
{
  uint8_t coins[32];
  int ok;
  if(nab_kx_latched || !kx_have) return 0;
  if(!ieee80211_rng_key_bytes(coins, sizeof coins)) return 0;
  ok = nab_mlkem_encaps(ct, kx_pqin, ek, coins, scratch, len);
  memset(coins, 0, sizeof coins);
  if(ok) {
    sha256(kx_pqin + 32, ek, NAB_MLKEM_EK);
    sha256(kx_pqin + 64, ct, NAB_MLKEM_CT);
  }
  kx_pq = ok ? 1 : 2;
  return ok;
}

#ifdef NAB_KX_COMMIT
/* kx_commit (2026-12-20), adoption v3: commit-then-reveal on the colours.
   Fifteen bits of colour are no check against a party in the middle who
   can pick its last value after seeing everything else: in v2 it answers
   the rabbit, sees its ciphertext, then grinds the ciphertext it sends the
   warren until both sides show the same five colours (32,768 tries on
   average, seconds on a laptop). Here the warren commits to a nonce before
   it sees the rabbit's, the rabbit sends its nonce with the ciphertext,
   the warren reveals, and the colours hash both nonces: whoever is in the
   middle has made its last choice on each side before it can know the
   other side's colours, and is left with one try in 32,768.

     kxEncap ek || C (1216)  -> ct || Nr (1120); C kept, Nr drawn here
     kxFinish w || Nw (64)   -> key and colours, once SHA-256("nabkx3 commit"
                                || Nw) is C; anything else, nothing

   kx_cs: 0 no commitment, 1 committed, 2 revealed, 3 refused. Once a
   commitment is taken, kxFinish without its reveal derives nothing. */
static uint8_t kx_cw[32], kx_nn[64];
static const char kx_clabel[] = "nabkx3 commit";

int nab_kx_vm_commit(const uint8_t cw[32], uint8_t nr[32])
{
  if(nab_kx_latched || kx_pq != 1) return 0;
  if(!ieee80211_rng_key_bytes(kx_nn, 32)) return 0;
  memcpy(kx_cw, cw, 32);
  memcpy(nr, kx_nn, 32);
  kx_cs = 1;
  return 1;
}

int nab_kx_vm_reveal(const uint8_t nw[32])
{
  uint8_t m[sizeof kx_clabel - 1 + 32], h[32], d = 0;
  uint32_t i;
  if(nab_kx_latched || kx_cs != 1) return 0;
  memcpy(m, kx_clabel, sizeof kx_clabel - 1);
  memcpy(m + sizeof kx_clabel - 1, nw, 32);
  sha256(h, m, sizeof m);
  for(i = 0; i < 32; i++) d |= h[i] ^ kx_cw[i];
  if(d) { kx_cs = 3; return 0; }
  memcpy(kx_nn + 32, nw, 32);
  kx_cs = 2;
  return 1;
}
#endif

/* adoption_pq, the renewal of a key agreed with X25519 alone (kxRenew):

     ek (1184)  -> ct || HMAC(old key, ct)  (1120): the warren knows it is
                   this rabbit; the renewed key waits here
     tag (32)   -> the renewed key, once tag is HMAC(renewed, "nabrekey ok"):
                   the warren holds the same one. It becomes the key the TLS
                   and HMAC opcodes use, and the TLS identity gets ".pq"
     ""         -> a rabbit renewed on an earlier boot: ".pq" only
     "?"        -> 0 once the entropy pool can give key bytes

   The old key stays until the warren's tag proves the new one; a lost
   answer leaves the rabbit on its old key, which the warren also keeps
   (next_key) until a ".pq" handshake. */
uint8_t nab_kx_pq;
static uint8_t kx_next[NAB_KX_KEY], kx_next_have;
static const char kx_ok[] = "nabrekey ok";

int nab_kx_vm_renew(const uint8_t *in, uint32_t len, uint8_t *out,
                    uint8_t *scratch, uint32_t slen)
{
  uint8_t coins[32], tag[32], diff = 0;
  uint32_t i;
  int ok;

  if(nab_kx_latched || !nab_kx_key_set) return -1;
  if(len == 0) {
    nab_kx_pq = 1;
    return 0;
  }
  /* "?": can the pool give key bytes yet? Right after association it may
     not (entropy_pool), and an ML-KEM key asked for then was thrown away
     (emulator, 2026-12-05): the bootloader asks this first, and again on
     its next pass, as kxBegin does for the adoption. */
  if(len == 1) {
    ok = ieee80211_rng_key_bytes(coins, sizeof coins);
    memset(coins, 0, sizeof coins);
    return ok ? 0 : -1;
  }
  if(len == NAB_MLKEM_EK && scratch) {
    if(!ieee80211_rng_key_bytes(coins, sizeof coins)) return -1;
    ok = nab_mlkem_encaps(out, kx_pqin, in, coins, scratch, slen);
    memset(coins, 0, sizeof coins);
    if(!ok) return -1;
    sha256(kx_pqin + 32, in, NAB_MLKEM_EK);
    sha256(kx_pqin + 64, out, NAB_MLKEM_CT);
    nab_kx_derive_rekey(kx_next, nab_kx_key, kx_pqin);
    memset(kx_pqin, 0, sizeof kx_pqin);
    hmac_sha256(out + NAB_MLKEM_CT, nab_kx_key, NAB_KX_KEY, out, NAB_MLKEM_CT);
    kx_next_have = 1;
    return NAB_MLKEM_CT + 32;
  }
  if(len == 32 && kx_next_have) {
    hmac_sha256(tag, kx_next, NAB_KX_KEY, (const uint8_t *)kx_ok, sizeof kx_ok - 1);
    for(i = 0; i < 32; i++) diff |= tag[i] ^ in[i];
    kx_next_have = 0;
    if(diff) { memset(kx_next, 0, sizeof kx_next); return -1; }
    memcpy(nab_kx_key, kx_next, NAB_KX_KEY);
    memcpy(out, kx_next, NAB_KX_KEY);
    memset(kx_next, 0, sizeof kx_next);
    nab_kx_pq = 1;
    return 32;
  }
  return -1;
}
#else
#define kx_pq 0
#define kx_pqin NULL
#define nab_kx_derive_hybrid(k, c, p, w, r, w2, q) 0
#endif

int nab_kx_vm_finish(const uint8_t warren_pub[NAB_KX_PUB],
                     uint8_t key[NAB_KX_KEY], uint8_t check[NAB_KX_LEDS])
{
  int ok;
  if(nab_kx_latched || !kx_have) return 0;
#ifdef NAB_KX_COMMIT
  if(kx_cs == 2)
    ok = nab_kx_derive_commit(key, check, kx_priv, warren_pub, kx_pub, warren_pub, kx_pqin, kx_nn);
  else if(kx_cs)
    ok = 0;
  else
#endif
  if(kx_pq == 2)
    ok = 0;
  else if(kx_pq)
    ok = nab_kx_derive_hybrid(key, check, kx_priv, warren_pub, kx_pub, warren_pub, kx_pqin);
  else
    ok = nab_kx_derive(key, check, kx_priv, warren_pub, kx_pub, warren_pub);
  memset(kx_priv, 0, sizeof kx_priv);
  kx_have = 0;
#ifdef NAB_KX_PQ
  memset(kx_pqin, 0, sizeof kx_pqin);
  kx_pq = 0;
#endif
#ifdef NAB_KX_COMMIT
  memset(kx_nn, 0, sizeof kx_nn);
  kx_cs = 0;
#endif
  return ok;
}

int nab_kx_vm_use(const uint8_t key[NAB_KX_KEY])
{
  if(nab_kx_latched) return 0;
  memcpy(nab_kx_key, key, NAB_KX_KEY);
  nab_kx_key_set = 1;
  return 1;
}

/* The bytecode's HMAC, with the key kxUse handed over. Usable after the
   hand-over too: it says yes or no and never gives the key out. */
extern void nab_verify_tick(void);

int nab_kx_vm_check(const uint8_t *data, uint32_t len, const uint8_t mac[32])
{
  if(!nab_kx_key_set) return 0;
  return nab_hmac_check(nab_kx_key, data, len, mac, nab_verify_tick);
}
