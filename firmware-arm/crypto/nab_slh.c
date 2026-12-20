/* nab_slh.c -- SLH-DSA-SHAKE-128s verification (FIPS 205), verify only.
 *
 * The second signature of a Naboot image beside Ed25519 (Clara, 2026-12-10:
 * « que naboot utilise les 2 clés »). Hash-based, stateless: its security
 * rests on SHAKE256 alone, and the only primitive it needs is the
 * Keccak-f[1600] permutation already in flash for ML-KEM
 * (nab_keccakf1600), so the cost is this file. Parameters of the 128s set:
 * n=16, h=63, d=7, h'=9, a=12, k=14, w=16 (len=35), m=30; public key 32
 * bytes, signature 7,856.
 *
 * Pure SLH-DSA with an empty context, as OpenSSL 3.5 signs by default:
 * M' = 0x00 || 0x00 || M (FIPS 205, algorithm 22). The image is absorbed
 * as it lies in memory, never copied; the 35 chain ends of a WOTS+ key and
 * the 14 FORS roots are absorbed one by one into the hash that compresses
 * them, so the whole check needs about 500 bytes of stack. The watchdog is
 * fed by nab_keccakf1600 itself, once per permutation.
 */
#include <stdint.h>
#include <string.h>
#include "nab_slh.h"

void nab_keccakf1600(uint64_t *st);

#define N 16
#define HP 9          /* h' = h / d */
#define D 7
#define A 12
#define K 14
#define LEN 35
#define RATE 136

typedef struct { uint64_t st[25]; unsigned pos; } shake_t;

/* ADRS as eight words, written big-endian only as it is absorbed: layer,
 * 0, tree high, tree low, type, key pair, chain or height, hash or index.
 * Plain word stores instead of byte shuffles: Thumb code is the cost here,
 * the flash has about a thousand bytes to give. */
enum { LAYER, TREE_HI = 2, TREE_LO, TYPE, PAIR, CHAIN, INDEX };

static void sh_byte(shake_t *s, unsigned v)
{
  ((uint8_t *)s->st)[s->pos++] ^= (uint8_t)v;  /* little-endian lanes: the ARM7's order */
  if (s->pos == RATE) { nab_keccakf1600(s->st); s->pos = 0; }
}

static void sh_absorb(shake_t *s, const uint8_t *in, size_t len)
{
  while (len--) sh_byte(s, *in++);
}

/* SHAKE256's padding, then out_len (at most RATE) bytes. */
static void sh_out(shake_t *s, uint8_t *out, unsigned out_len)
{
  uint8_t *b = (uint8_t *)s->st;
  b[s->pos] ^= 0x1f;
  b[RATE - 1] ^= 0x80;
  nab_keccakf1600(s->st);
  memcpy(out, b, out_len);
}

/* F, H and T_l: SHAKE256(PK.seed || ADRS || M), 16 bytes out; started
 * here, M absorbed by the caller, so T_l can be fed piecewise. */
static void th_start(shake_t *s, const uint8_t *seed, const uint32_t *adrs)
{
  unsigned i;
  memset(s, 0, sizeof *s);
  sh_absorb(s, seed, N);
  for (i = 0; i < 32; i++) sh_byte(s, adrs[i >> 2] >> (24 - 8 * (i & 3)));
}
static void th(uint8_t *out, const uint8_t *seed, const uint32_t *adrs,
               const uint8_t *m1, const uint8_t *m2)
{
  shake_t s;
  th_start(&s, seed, adrs);
  sh_absorb(&s, m1, N);
  if (m2) sh_absorb(&s, m2, N);
  sh_out(&s, out, N);
}

/* base_2b (algorithm 4), the bits of x read b at a time. */
static unsigned base_b(const uint8_t *x, unsigned b, unsigned i)
{
  unsigned bit = i * b, v = 0, k;
  for (k = 0; k < b; k++, bit++)
    v = (v << 1) | ((x[bit >> 3] >> (7 - (bit & 7))) & 1);
  return v;
}

/* Climb an authentication path of `height` levels from leaf `idx`
 * (algorithms 11 and 17 share it); adrs[INDEX] is the leaf's index. */
static void climb(uint8_t *node, unsigned idx, const uint8_t *auth, unsigned height,
                  const uint8_t *seed, uint32_t *adrs)
{
  unsigned j;
  for (j = 0; j < height; j++, auth += N) {
    unsigned right = (idx >> j) & 1;
    adrs[CHAIN] = j + 1;
    adrs[INDEX] = (adrs[INDEX] - right) >> 1;
    th(node, seed, adrs, right ? auth : node, right ? node : auth);
  }
}

int nab_slh_verify(const uint8_t *msg, size_t msg_len, const uint8_t *sig,
                   const uint8_t *pk)
{
  const uint8_t *seed = pk;
  uint8_t dig[30], node[N], digits[LEN], tmp[N];
  uint32_t adrs[8], hi, lo;
  unsigned leaf, i, j, csum;
  shake_t s, t;

  /* H_msg(R, PK.seed, PK.root, M') with M' = 0 || 0 || M. */
  memset(&s, 0, sizeof s);
  sh_absorb(&s, sig, N);
  sh_absorb(&s, pk, 2 * N);
  sh_byte(&s, 0);
  sh_byte(&s, 0);
  sh_absorb(&s, msg, msg_len);       /* nab_keccakf1600 feeds the watchdog */
  sh_out(&s, dig, sizeof dig);
  sig += N;
  hi = base_b(dig + 21, 24, 0) & 0x3fffff;  /* the tree: 54 bits, 22 + 32 */
  lo = base_b(dig + 24, 32, 0);
  leaf = base_b(dig + 28, 16, 0) & ((1u << HP) - 1);

  /* FORS (algorithm 17): k trees of height a, their roots into T_k. */
  memset(adrs, 0, sizeof adrs);
  adrs[TREE_HI] = hi;
  adrs[TREE_LO] = lo;
  adrs[TYPE] = 4;                           /* FORS_ROOTS */
  adrs[PAIR] = leaf;
  th_start(&t, seed, adrs);
  adrs[TYPE] = 3;                           /* FORS_TREE */
  for (i = 0; i < K; i++, sig += (A + 1) * N) {
    unsigned idx = base_b(dig, A, i);
    adrs[CHAIN] = 0;
    adrs[INDEX] = (i << A) + idx;
    th(node, seed, adrs, sig, 0);
    climb(node, idx, sig + N, A, seed, adrs);
    sh_absorb(&t, node, N);
  }
  sh_out(&t, node, N);

  /* The hypertree (algorithm 13): d XMSS trees, each signing the root
   * below it with a WOTS+ key (algorithms 8 and 11). */
  for (i = 0; i < D; i++) {
    for (j = 0, csum = 0; j < LEN; j++) {   /* 32 message digits, 3 checksum */
      digits[j] = j < 32 ? base_b(node, 4, j) : (csum >> (4 * (34 - j))) & 15;
      if (j < 32) csum += 15 - digits[j];
    }
    memset(adrs, 0, sizeof adrs);
    adrs[LAYER] = i;
    adrs[TREE_HI] = hi;
    adrs[TREE_LO] = lo;
    adrs[TYPE] = 1;                         /* WOTS_PK */
    adrs[PAIR] = leaf;
    th_start(&t, seed, adrs);
    adrs[TYPE] = 0;                         /* WOTS_HASH */
    for (j = 0; j < LEN; j++, sig += N) {
      memcpy(tmp, sig, N);
      adrs[CHAIN] = j;
      for (adrs[INDEX] = digits[j]; adrs[INDEX] < 15; adrs[INDEX]++)
        th(tmp, seed, adrs, tmp, 0);
      sh_absorb(&t, tmp, N);
    }
    sh_out(&t, node, N);
    adrs[TYPE] = 2;                         /* TREE: no key pair word */
    adrs[PAIR] = 0;
    adrs[CHAIN] = 0;
    adrs[INDEX] = leaf;
    climb(node, leaf, sig, HP, seed, adrs);
    sig += HP * N;
    leaf = lo & ((1u << HP) - 1);
    lo = (lo >> HP) | (hi << (32 - HP));
    hi >>= HP;
  }
  return memcmp(node, pk + N, N) == 0;     /* both public: no timing to hide */
}
