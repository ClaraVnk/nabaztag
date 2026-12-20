/* memcpy, memmove, memset, memcmp, strchr for the ARM7TDMI, by hand.
 *
 * The image linked newlib's (ARM state, written for speed): 1,372 bytes for
 * the five in naboot-1.2.1.8-psk (2026-12-15: memcpy 276, memmove 340, memset
 * 252, memcmp 188, strchr 316). These are 280. Same contracts, C99 7.21.
 *
 * ARM state, ARMv4T instructions only, leaf functions that return with
 * `bx lr`: callers are Thumb and reach them through the linker's veneers,
 * as they reached newlib's. No literal pool, no data.
 *
 * Not slower where it counts (tests/arm-mem.sh counts instructions against
 * newlib's): newlib's memcpy moves bytes when either pointer is off a word
 * or the length is under 16, and so does this one, at the same four
 * instructions a byte; on words it moved 16 bytes in 11 instructions, this
 * moves 8 in 4. memset stores 8 bytes in 3. memmove towards higher
 * addresses goes by words when both ends are on one, as newlib's did.
 *
 * apply-mods.py, step small_mem, copies this file to sys/asm/. Objects
 * named on the link line are resolved before libc.a is searched, so
 * newlib's members are never pulled in.
 */
        .arm
        .syntax divided

/* void *memcpy(void *dst, const void *src, size_t n) */
        .section .text.memcpy, "ax", %progbits
        .global memcpy
        .type   memcpy, %function
memcpy:
        stmfd   sp!, {r0, lr}           /* r0 is the answer; lr a second data register */
        orr     r3, r0, r1
        tst     r3, #3
        bne     2f                      /* one of them off a word: bytes */
1:      subs    r2, r2, #8
        ldmhsia r1!, {r3, lr}
        stmhsia r0!, {r3, lr}
        bhs     1b
        add     r2, r2, #8              /* 0..7 left */
2:      subs    r2, r2, #1
        ldrhsb  r3, [r1], #1
        strhsb  r3, [r0], #1
        bhs     2b
        ldmfd   sp!, {r0, lr}
        bx      lr
        .size   memcpy, . - memcpy

/* void *memmove(void *dst, const void *src, size_t n) */
        .section .text.memmove, "ax", %progbits
        .global memmove
        .type   memmove, %function
memmove:
        sub     r3, r0, r1              /* dst - src, unsigned */
        cmp     r3, r2
        bhs     memcpy                  /* dst below src, or n or more above: forward */
        add     r1, r1, r2              /* from the end */
        add     r3, r0, r2
        orr     ip, r1, r3
        tst     ip, #3
        bne     2f
1:      subs    r2, r2, #4              /* both ends on a word, so 4 or more apart */
        ldrhs   ip, [r1, #-4]!
        strhs   ip, [r3, #-4]!
        bhs     1b
        add     r2, r2, #4              /* 0..3 left */
2:      subs    r2, r2, #1
        ldrhsb  ip, [r1, #-1]!
        strhsb  ip, [r3, #-1]!
        bhs     2b
        bx      lr
        .size   memmove, . - memmove

/* void *memset(void *dst, int c, size_t n) */
        .section .text.memset, "ax", %progbits
        .global memset
        .type   memset, %function
memset:
        mov     r3, r0
        and     r1, r1, #255
        orr     r1, r1, r1, lsl #8
        orr     r1, r1, r1, lsl #16
        mov     ip, r1
1:      tst     r3, #3                  /* bytes up to a word boundary */
        beq     2f
        subs    r2, r2, #1
        strhsb  r1, [r3], #1
        bhs     1b
        bx      lr
2:      subs    r2, r2, #8
        stmhsia r3!, {r1, ip}
        bhs     2b
        add     r2, r2, #8              /* 0..7 left */
3:      subs    r2, r2, #1
        strhsb  r1, [r3], #1
        bhs     3b
        bx      lr
        .size   memset, . - memset

/* int memcmp(const void *a, const void *b, size_t n) */
        .section .text.memcmp, "ax", %progbits
        .global memcmp
        .type   memcmp, %function
memcmp:
        mov     ip, r0
1:      subs    r2, r2, #1
        movlo   r0, #0
        bxlo    lr
        ldrb    r0, [ip], #1
        ldrb    r3, [r1], #1
        subs    r0, r0, r3
        beq     1b
        bx      lr
        .size   memcmp, . - memcmp

/* char *strchr(const char *s, int c): the terminator counts when c is 0 */
        .section .text.strchr, "ax", %progbits
        .global strchr
        .type   strchr, %function
strchr:
        and     r1, r1, #255
1:      ldrb    r3, [r0], #1
        cmp     r3, r1
        subeq   r0, r0, #1
        bxeq    lr
        cmp     r3, #0
        bne     1b
        mov     r0, #0
        bx      lr
        .size   strchr, . - strchr
