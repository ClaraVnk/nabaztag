/* tweetnacl_small_consts against the TweetNaCl it rewrites.
 *
 * The step (apply-mods.py) stores the field constants as 16-bit limbs and L
 * as bytes, and feeds them to the same M/A/Z. Same values in, same bytes
 * out: this links both builds, the small one under the prefix small_
 * (objcopy, `make tn-consts`), and compares them on
 *   - RFC 7748's X25519 vector and RFC 8032's first Ed25519 vector, so the
 *     small build is anchored on its own;
 *   - X25519 on random scalars and points, byte for byte;
 *   - signatures by random keys, opened by both: accepted, and refused
 *     alike once a bit of the signature, the message or the key is flipped.
 * Random keys matter: unpackneg takes its sqrt(-1) branch and its negation
 * for about half of them each, the two places I and 0 are read.
 * TN_KEYS and TN_X size the random part: qemu-arm runs it with fewer
 * (tests/arm-crypto.sh), a signature check being 170 M instructions there.
 */
#include <stdio.h>
#include <string.h>
#include "tweetnacl.h"

int small_crypto_scalarmult_curve25519_tweet(unsigned char *, const unsigned char *, const unsigned char *);
int small_crypto_sign_ed25519_tweet_open(unsigned char *, unsigned long long *, const unsigned char *,
                                         unsigned long long, const unsigned char *);

#ifndef TN_KEYS
#define TN_KEYS 120
#endif
#ifndef TN_X
#define TN_X 300
#endif

static unsigned long long rng = 0x2612150001ULL;
void randombytes(unsigned char *p, unsigned long long n)
{
    for (unsigned long long i = 0; i < n; i++) {
        rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
        p[i] = (unsigned char)(rng >> 33);
    }
}
static int ticks;
void nab_verify_tick(void) { ticks++; }

static int fails;
static void check(const char *what, int ok)
{
    if (!ok) { printf("  FAIL  %s\n", what); fails++; }
}

static void unhex(unsigned char *o, const char *h)
{
    for (; h[0] && h[1]; h += 2) { unsigned v; sscanf(h, "%2x", &v); *o++ = (unsigned char)v; }
}

int main(void)
{
    unsigned char k[32], u[32], a[32], b[32], want[32];
    int i, j;

    /* RFC 7748, 5.2, first vector. */
    unhex(k, "a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4");
    unhex(u, "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c");
    unhex(want, "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552");
    small_crypto_scalarmult_curve25519_tweet(a, k, u);
    check("X25519, RFC 7748", !memcmp(a, want, 32));

    /* RFC 8032, 7.1, TEST 1: the empty message. */
    {
        unsigned char pk[32], sm[64], m[64];
        unsigned long long mlen = 0;
        unhex(pk, "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a");
        unhex(sm, "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
                  "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b");
        check("Ed25519, RFC 8032 TEST 1",
              small_crypto_sign_ed25519_tweet_open(m, &mlen, sm, 64, pk) == 0 && mlen == 0);
        sm[63] ^= 1;
        check("Ed25519, RFC 8032 TEST 1 with a bit flipped",
              small_crypto_sign_ed25519_tweet_open(m, &mlen, sm, 64, pk) != 0);
    }

    for (i = 0; i < TN_X; i++) {
        randombytes(k, 32); randombytes(u, 32);
        crypto_scalarmult(a, k, u);
        small_crypto_scalarmult_curve25519_tweet(b, k, u);
        if (memcmp(a, b, 32)) { check("X25519 on random inputs", 0); break; }
    }

    int opened = 0, refused = 0;
    for (i = 0; i < TN_KEYS; i++) {
        unsigned char pk[32], sk[64], msg[200], sm[264], m1[264], m2[264];
        unsigned long long smlen, l1, l2;
        unsigned len = (unsigned)i * 7 % 200;
        crypto_sign_keypair(pk, sk);
        randombytes(msg, len);
        crypto_sign(sm, &smlen, msg, len, sk);
        for (j = 0; j < 4; j++) {
            unsigned char pk2[32];
            memcpy(pk2, pk, 32);
            if (j == 1) sm[i % 64] ^= (unsigned char)(1 << (i % 8));
            if (j == 2 && len) sm[64 + i % len] ^= 1;
            if (j == 3) pk2[i % 32] ^= (unsigned char)(1 << (i % 8));
            int r1 = crypto_sign_open(m1, &l1, sm, smlen, pk2);
            int r2 = small_crypto_sign_ed25519_tweet_open(m2, &l2, sm, smlen, pk2);
            if (r1 != r2 || l1 != l2 || (r1 == 0 && memcmp(m1, m2, (size_t)l1))) {
                check("Ed25519: the two builds disagree", 0); i = 1000; break;
            }
            if (j == 0 && r2 != 0) { check("Ed25519: a good signature refused", 0); i = 1000; break; }
            if (r2 == 0) opened++; else refused++;
            /* undo, so the next variant starts from the good signature */
            if (j == 1) sm[i % 64] ^= (unsigned char)(1 << (i % 8));
            if (j == 2 && len) sm[64 + i % len] ^= 1;
        }
    }
    printf("  %s    X25519: RFC 7748 + %d random; Ed25519: RFC 8032 + %d opened, %d refused, both builds alike\n",
           fails ? "FAIL" : "ok", TN_X, opened, refused);
    return fails != 0;
}
