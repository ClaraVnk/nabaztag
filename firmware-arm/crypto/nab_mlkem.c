/**
 * @file nab_mlkem.c
 * @brief ML-KEM-768 encapsulation for the adoption exchange (adoption_pq).
 *
 * Clara, 2026-12-04: the hybrid X25519 + ML-KEM-768 exchange the Karotz
 * runs since client 0.1.25, on a Nabaztag:tag. Flash leaves 8 KB: only the
 * encapsulation fits, so the warren makes the ML-KEM key pair and the
 * rabbit encapsulates to it (docs/ADOPTION-KEY.md, measured with
 * tools/cost). mlkem-native v2.1.0 (vendor/mlkem-native), one translation
 * unit, encapsulation only, Keccak one state at a time.
 *
 * Its 15 KB of stack would not fit the 4 KB user stack in a 16 KB internal
 * RAM, so its buffers come from `scratch`, which the opcode takes from the
 * VM heap in external RAM for the call (13.4 KB measured, peak; 1.8 KB of
 * stack left, tools/cost STACKPROBE).
 */
#define MLK_CONFIG_NO_KEYPAIR_API
#define MLK_CONFIG_NO_DECAPS_API
#define MLK_CONFIG_SERIAL_FIPS202_ONLY
#define NAB_MLKEM_ARENA
/* Keccak-f[1600] as a loop (nab_keccakf1600 below) in place of
   mlkem-native's unrolled one: 3,596 bytes of Thumb in the first
   naboot-1.2.1.4-pq image, 532 bytes over the flash (2026-12-04). Through
   the library's backend hook, so its own permutation is never called and
   the linker drops it. */
#define MLK_CONFIG_USE_NATIVE_BACKEND_FIPS202
#define MLK_CONFIG_FIPS202_BACKEND_FILE "net/nab_mlkem.h"
#define NAB_MLKEM_KECCAK_BACKEND
#include <stdint.h>
#include <string.h>

#include "net/nab_mlkem.h"

/* FIPS 202 3.2: theta, rho and pi, chi, iota, 24 rounds; the round
   constants from the rc() LFSR (Algorithm 5) rather than a 192-byte table.
   Lanes as mlkem-native keeps them, A[x + 5y]. No modulo in the loops: a
   variable `% 5` is a division call on this processor. */
static const uint8_t kx_m5[10] = { 0, 1, 2, 3, 4, 0, 1, 2, 3, 4 };
static const uint8_t kx_rho[24] = { 1, 3, 6, 10, 15, 21, 28, 36, 45, 55, 2, 14,
                                    27, 41, 56, 8, 25, 43, 62, 18, 39, 61, 20, 44 };
static const uint8_t kx_pi[24] = { 10, 7, 11, 17, 18, 3, 5, 16, 8, 21, 24, 4,
                                   15, 23, 19, 13, 12, 2, 20, 14, 22, 9, 6, 1 };

static uint64_t kx_rol(uint64_t x, unsigned n)
{
  return (x << n) | (x >> (64 - n));
}

/* The watchdog (verify_wdt's tick, as X25519's ladder takes it): the
   encapsulation is 4.2 M instructions in one opcode, about a second and a
   half on the rabbit against a 2.09 s watchdog; a tick per permutation
   (about 80 of them) keeps every stretch short. */
extern void nab_verify_tick(void);

void nab_keccakf1600(uint64_t *st)
{
  uint64_t bc[5], t;
  unsigned i, j, r;
  uint8_t lfsr = 1;

  nab_verify_tick();

  for(r = 0; r < 24; r++) {
    for(i = 0; i < 5; i++)
      bc[i] = st[i] ^ st[i + 5] ^ st[i + 10] ^ st[i + 15] ^ st[i + 20];
    for(i = 0; i < 5; i++) {
      t = bc[kx_m5[i + 4]] ^ kx_rol(bc[kx_m5[i + 1]], 1);
      for(j = 0; j < 25; j += 5) st[j + i] ^= t;
    }
    t = st[1];
    for(i = 0; i < 24; i++) {
      j = kx_pi[i];
      bc[0] = st[j];
      st[j] = kx_rol(t, kx_rho[i]);
      t = bc[0];
    }
    for(j = 0; j < 25; j += 5) {
      for(i = 0; i < 5; i++) bc[i] = st[j + i];
      for(i = 0; i < 5; i++) st[j + i] ^= ~bc[kx_m5[i + 1]] & bc[kx_m5[i + 2]];
    }
    for(i = 0; i < 7; i++) {
      if(lfsr & 1) st[0] ^= (uint64_t)1 << ((1u << i) - 1);
      lfsr = (uint8_t)((lfsr & 0x80) ? (lfsr << 1) ^ 0x71 : lfsr << 1);
    }
  }
}

static uint8_t *arena;
static uint32_t arena_len, arena_top;

/* LIFO, 8-byte aligned; a header word says where the block began. NULL
   when full, which mlkem-native reports as a failure. */
void *nab_mlkem_alloc(size_t n)
{
  uint32_t at = arena_top, need = (uint32_t)((n + 7) & ~(size_t)7) + 8;
  if(arena == NULL || need > arena_len - at) return NULL;
  arena_top += need;
  *(uint32_t *)(arena + at) = at;
  return arena + at + 8;
}

void nab_mlkem_free(void *p)
{
  if(p) arena_top = *(uint32_t *)((uint8_t *)p - 8);
}

#include "mlkem_native.c"

int nab_mlkem_encaps(uint8_t ct[NAB_MLKEM_CT], uint8_t ss[32],
                     const uint8_t ek[NAB_MLKEM_EK], const uint8_t coins[32],
                     uint8_t *scratch, uint32_t len)
{
  int r;
  arena = (uint8_t *)(((uintptr_t)scratch + 7) & ~(uintptr_t)7);
  arena_len = len - (uint32_t)(arena - scratch);
  arena_top = 0;
  r = mlkem_enc_derand(ct, ss, ek, coins);
  memset(scratch, 0, len);
  arena = NULL;
  return r == 0;
}
