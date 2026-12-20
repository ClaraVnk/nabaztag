/* crypto/nab_mem.s on an ARM7TDMI model (qemu-arm), against C references.
 *
 * The emulator and the host suites compile C for the host: they never run
 * a line of hand-written ARM. This does. Built Thumb with interworking, as
 * the firmware's callers are, freestanding (no libc: the only memcpy in the
 * link is the one under test), run by tests/arm-mem.sh.
 *
 * Checked, every combination:
 *   memcpy   dst and src at 8 alignments each, 0..80 bytes, the bytes on
 *            both sides untouched, the pointer returned;
 *   memmove  the same buffer, src and dst 0..48 apart both ways, 0..80
 *            bytes, against a copy through a third buffer;
 *   memset   8 alignments, 0..80 bytes, c with high bits set;
 *   memcmp   a difference at every place of 0..40 bytes, both signs,
 *            bytes over 0x7f compared unsigned, nothing read past n;
 *   strchr   every place, absent, c == 0, c with high bits set.
 * With -DCOUNT=n it runs one workload instead, for tools/cost/count.py:
 * the same workload linked against newlib is the reference (arm-mem.sh).
 */
#include <stddef.h>
#include <stdint.h>

void *memcpy(void *, const void *, size_t);
void *memmove(void *, const void *, size_t);
void *memset(void *, int, size_t);
int memcmp(const void *, const void *, size_t);
char *strchr(const char *, int);

static void sys_exit(int code)
{
    register int r0 __asm__("r0") = code;
    register int r7 __asm__("r7") = 1;
    __asm__ volatile ("svc 0" : : "r"(r0), "r"(r7) : "memory");
    for (;;) ;
}
static void sys_write(const char *p)
{
    unsigned n = 0;
    while (p[n]) n++;
    register int r0 __asm__("r0") = 1;
    register const void *r1 __asm__("r1") = p;
    register unsigned r2 __asm__("r2") = n;
    register int r7 __asm__("r7") = 4;
    __asm__ volatile ("svc 0" : : "r"(r0), "r"(r1), "r"(r2), "r"(r7) : "memory");
}
static void put_u(unsigned v)
{
    char b[12]; int i = 11;
    b[i] = 0;
    do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v);
    sys_write(b + i);
}

static uint8_t A[256] __attribute__((aligned(8)));
static uint8_t B[256] __attribute__((aligned(8)));
static uint8_t C[256] __attribute__((aligned(8)));
static unsigned checks, fails;

static void fill(uint8_t *p, unsigned seed)
{
    for (unsigned i = 0; i < 256; i++) p[i] = (uint8_t)(i * 37u + seed * 101u + 13u);
}
static int same(const uint8_t *p, const uint8_t *q)
{
    for (unsigned i = 0; i < 256; i++) if (p[i] != q[i]) return 0;
    return 1;
}
static void check(const char *what, int ok, unsigned a, unsigned b, unsigned n)
{
    checks++;
    if (ok) return;
    if (fails++ < 10) {
        sys_write("  FAIL  "); sys_write(what); sys_write(" a="); put_u(a);
        sys_write(" b="); put_u(b); sys_write(" n="); put_u(n); sys_write("\n");
    }
}

#ifndef COUNT
static void t_memcpy(void)
{
    for (unsigned da = 0; da < 8; da++)
        for (unsigned sa = 0; sa < 8; sa++)
            for (unsigned n = 0; n <= 80; n++) {
                fill(A, n); fill(B, n + 7); fill(C, n + 7);
                for (unsigned i = 0; i < n; i++) C[64 + da + i] = A[64 + sa + i];
                void *r = memcpy(B + 64 + da, A + 64 + sa, n);
                check("memcpy", r == B + 64 + da && same(B, C), da, sa, n);
            }
}

static void t_memmove(void)
{
    for (unsigned d = 0; d <= 96; d++)          /* dst at 80 + (d - 48) */
        for (unsigned sa = 0; sa < 4; sa++)
            for (unsigned n = 0; n <= 80; n++) {
                unsigned src = 80 + sa, dst = 80 + sa + d - 48;
                fill(A, n + d); fill(C, n + d);
                for (unsigned i = 0; i < n; i++) B[i] = A[src + i];
                for (unsigned i = 0; i < n; i++) C[dst + i] = B[i];
                void *r = memmove(A + dst, A + src, n);
                check("memmove", r == A + dst && same(A, C), d, sa, n);
            }
}

static void t_memset(void)
{
    static const int cs[] = { 0, 0x5a, 0xff, 0x1234, -1 };
    for (unsigned k = 0; k < 5; k++)
        for (unsigned da = 0; da < 8; da++)
            for (unsigned n = 0; n <= 80; n++) {
                fill(A, n); fill(C, n);
                for (unsigned i = 0; i < n; i++) C[64 + da + i] = (uint8_t)cs[k];
                void *r = memset(A + 64 + da, cs[k], n);
                check("memset", r == A + 64 + da && same(A, C), k, da, n);
            }
}

static void t_memcmp(void)
{
    for (unsigned aa = 0; aa < 4; aa++)
        for (unsigned ba = 0; ba < 4; ba++)
            for (unsigned n = 0; n <= 40; n++) {
                fill(A, n);
                for (unsigned i = 0; i < 64; i++) B[64 + ba + i] = A[64 + aa + i];
                B[64 + ba + n] ^= 0xff;         /* just past n: must not be read */
                check("memcmp equal", memcmp(A + 64 + aa, B + 64 + ba, n) == 0, aa, ba, n);
                B[64 + ba + n] ^= 0xff;
                for (unsigned at = 0; at < n; at++) {
                    uint8_t keep = B[64 + ba + at];
                    B[64 + ba + at] = 0x00; A[64 + aa + at] = 0x80;   /* unsigned: a > b */
                    check("memcmp greater", memcmp(A + 64 + aa, B + 64 + ba, n) > 0, aa, at, n);
                    check("memcmp less", memcmp(B + 64 + ba, A + 64 + aa, n) < 0, aa, at, n);
                    B[64 + ba + at] = keep; A[64 + aa + at] = keep;
                }
            }
}

static void t_strchr(void)
{
    for (unsigned sa = 0; sa < 4; sa++)
        for (unsigned len = 0; len <= 40; len++) {
            char *s = (char *)A + 64 + sa;
            for (unsigned i = 0; i < len; i++) s[i] = (char)('a' + i % 20);
            s[len] = 0; s[len + 1] = 'Z';       /* past the end: never found */
            check("strchr absent", strchr(s, 'Z') == NULL, sa, 0, len);
            check("strchr nul", strchr(s, 0) == s + len, sa, 0, len);
            check("strchr nul, high bits", strchr(s, 0x4100) == s + len, sa, 0, len);
            for (unsigned at = 0; at < len; at++) {
                char keep = s[at];
                s[at] = (char)0xe9;             /* first of two: the first is returned */
                if (at + 1 < len) s[len - 1] = (char)0xe9;
                check("strchr found", strchr(s, 0xe9) == s + at, sa, at, len);
                check("strchr found, high bits", strchr(s, 0x7e9) == s + at, sa, at, len);
                s[at] = keep; s[len - 1] = (char)('a' + (len - 1) % 20);
            }
        }
}

#else
/* Workloads as the firmware has them: a received frame copied on words,
   the same off a word, a 16-byte block, an address compared, a frame
   buffer cleared. Each alone, so count.py's total is that workload. */
static void workload(void)
{
    volatile unsigned sink = 0;
    fill(A, 1); fill(B, 2);
    for (unsigned i = 0; i < 100; i++) {
#if COUNT == 1
        memcpy(B, A, 240);
#elif COUNT == 2
        memcpy(B + 1, A + 2, 240);
#elif COUNT == 3
        memcpy(B + 4, A + 8, 16);
#elif COUNT == 4
        sink += (unsigned)memcmp(A + 6, A + 6, 6);
#elif COUNT == 5
        memset(B, 0, 240);
#elif COUNT == 6
        memmove(A + 8, A, 200);
#elif COUNT == 7
        memcpy(B + 3, A + 5, 6);
#endif
    }
    (void)sink;
}
#endif

void _start(void)
{
#ifdef COUNT
    workload();
    sys_exit(0);
#else
    t_memcpy(); t_memmove(); t_memset(); t_memcmp(); t_strchr();
    sys_write(fails ? "  FAIL  " : "  ok    ");
    put_u(checks); sys_write(" checks, "); put_u(fails); sys_write(" failed\n");
    sys_exit(fails != 0);
#endif
}
