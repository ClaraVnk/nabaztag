/* nab_slh.h -- SLH-DSA-SHAKE-128s verification (FIPS 205), nab_slh.c. */
#ifndef NAB_SLH_H
#define NAB_SLH_H
#include <stdint.h>
#include <stddef.h>

#define NAB_SLH_PK_LEN 32
#define NAB_SLH_SIG_LEN 7856

/* 1 when sig (NAB_SLH_SIG_LEN bytes) is a valid pure SLH-DSA-SHAKE-128s
 * signature, empty context, of msg under pk (NAB_SLH_PK_LEN bytes), else 0. */
int nab_slh_verify(const uint8_t *msg, size_t msg_len, const uint8_t *sig,
                   const uint8_t *pk);

#endif
