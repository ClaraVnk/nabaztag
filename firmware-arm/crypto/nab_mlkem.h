/**
 * @file nab_mlkem.h
 * @brief ML-KEM-768 encapsulation, its buffers in caller-given scratch.
 */
#ifndef _NAB_MLKEM_H_
#define _NAB_MLKEM_H_

#include <stdint.h>

#define NAB_MLKEM_EK      1184
#define NAB_MLKEM_CT      1088
#define NAB_MLKEM_SCRATCH 14336   /* 13,408 used at peak, tools/cost 2026-12-04 */

/**
 * @brief ct and ss for the warren's key ek, with 32 random bytes `coins`.
 *        `scratch` is wiped before return.
 * @return 1, or 0 if ek is not a valid key (FIPS 203 7.2) or scratch is short.
 */
int nab_mlkem_encaps(uint8_t ct[NAB_MLKEM_CT], uint8_t ss[32],
                     const uint8_t ek[NAB_MLKEM_EK], const uint8_t coins[32],
                     uint8_t *scratch, uint32_t len);

/* mlkem-native's FIPS 202 backend (MLK_CONFIG_FIPS202_BACKEND_FILE, set by
   nab_mlkem.c): the compact permutation, always taken. */
#if defined(NAB_MLKEM_KECCAK_BACKEND) && !defined(__ASSEMBLER__)
#ifndef MLK_NATIVE_FUNC_SUCCESS
#define MLK_NATIVE_FUNC_SUCCESS (0)
#define MLK_NATIVE_FUNC_FALLBACK (-1)
#endif
#define MLK_USE_NATIVE_FIPS202_X1
void nab_keccakf1600(uint64_t *st);
static inline int mlk_keccak_f1600_x1_native(uint64_t *state)
{
  nab_keccakf1600(state);
  return MLK_NATIVE_FUNC_SUCCESS;
}
#endif

#endif
