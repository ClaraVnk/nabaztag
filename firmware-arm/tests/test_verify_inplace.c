/* verify_inplace: nab_sign_verify_inplace against crypto_sign_open.
 *
 * The step hashes R || A || M with the message where it lies instead of
 * copying sig || image into a scratch string; SHA-512's blocks and padding
 * are where it can go wrong, so every length from 0 to 300 (each block and
 * padding boundary) and the image's, each with a good signature and three
 * bad ones, through both functions. Built against the tweetnacl.c the step
 * leaves (`make verify-inplace` stages it).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tweetnacl.h"

int nab_sign_verify_inplace(const unsigned char *sig, const unsigned char *m,
                            unsigned long long n, const unsigned char *pk);

static unsigned long long rng = 0x2612201234ULL;

void randombytes(unsigned char *p, unsigned long long n)
{
    for (unsigned long long i = 0; i < n; i++) {
        rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
        p[i] = (unsigned char)(rng >> 33);
    }
}

static int open_ok(const unsigned char *sig, const unsigned char *m, size_t n,
                   const unsigned char *pk)
{
    unsigned char *a = malloc(n + 64), *b = malloc(n + 64);
    unsigned long long ml = 0;
    int r;
    memcpy(a, sig, 64);
    memcpy(a + 64, m, n);
    r = crypto_sign_open(b, &ml, a, n + 64, pk) == 0;
    free(a); free(b);
    return r;
}

static int fails, runs;

static void both(const char *what, size_t n, const unsigned char *sig,
                 const unsigned char *m, const unsigned char *pk, int want)
{
    int a = open_ok(sig, m, n, pk);
    int b = nab_sign_verify_inplace(sig, m, n, pk) == 0;
    runs++;
    if (a != want || b != want) {
        printf("  FAIL %s, %zu bytes: sign_open %d, in place %d, wanted %d\n", what, n, a, b, want);
        fails++;
    }
}

static void one(size_t n, const unsigned char *pk, const unsigned char *sk,
                const unsigned char *pk2)
{
    unsigned char *m = malloc(n + 1), *sm = malloc(n + 64), sig[64];
    unsigned long long sl = 0;
    randombytes(m, n);
    crypto_sign(sm, &sl, m, n, sk);
    memcpy(sig, sm, 64);
    both("good", n, sig, m, pk, 1);
    sig[3] ^= 1;  both("flipped R", n, sig, m, pk, 0);  sig[3] ^= 1;
    sig[40] ^= 1; both("flipped S", n, sig, m, pk, 0);  sig[40] ^= 1;
    if (n) { m[n - 1] ^= 1; both("flipped image", n, sig, m, pk, 0); m[n - 1] ^= 1; }
    both("other key", n, sig, m, pk2, 0);
    free(m); free(sm);
}

int main(void)
{
    unsigned char pk[32], sk[64], pk2[32], sk2[64];
    crypto_sign_keypair(pk, sk);
    crypto_sign_keypair(pk2, sk2);
    for (size_t n = 0; n <= 300; n++) one(n, pk, sk, pk2);
    one(123244, pk, sk, pk2);   /* naboot-1.2.1.8's image */
    printf("%d checks, %s\n", runs, fails ? "FAILED" : "all good");
    return fails ? 1 : 0;
}
