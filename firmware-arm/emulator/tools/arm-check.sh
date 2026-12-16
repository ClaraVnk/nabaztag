#!/bin/sh
# What the ARM build of the emulator is for, read off the binary and not
# off the flags (Containerfile.arm, 2026-12-15):
#
#   tools/arm-check.sh rabbit-vm
#
# the file is an ARMv4T program; memcpy, memmove, memset, memcmp and strchr
# are nab_mem.s's (280 bytes together, ARM state: even addresses); and
# poly_block is in ARM state. Exit 1 on the first that is not so.
# EXPECT_MEM=libc and EXPECT_POLY=Thumb describe a mode without small_mem
# or poly_arm (naboot-1.2.1.8-psk, the witness): the five are then the C
# library's and poly_block is Thumb, and the script says so instead.
f=${1:?usage: arm-check.sh <rabbit-vm>}
bad=0
arm-none-eabi-readelf -A "$f" | grep -q 'Tag_CPU_arch: v4T' \
  && echo "  ok    $f: ARMv4T" || { echo "  FAIL  $f is not ARMv4T"; bad=1; }
n=0; sum=0; odd=0
for s in memcpy memmove memset memcmp strchr; do
  set -- $(arm-none-eabi-nm -S "$f" | awk -v s=$s '$4 == s {print $1, $2}')
  [ -n "$2" ] || continue
  n=$((n+1)); sum=$((sum + 0x$2)); [ $((0x$1 % 2)) -eq 0 ] || odd=1
done
if [ "${EXPECT_MEM:-asm}" = asm ]; then
  if [ $n -eq 5 ] && [ $sum -eq 280 ] && [ $odd -eq 0 ]; then
    echo "  ok    memcpy, memmove, memset, memcmp, strchr: nab_mem.s (280 bytes, ARM state)"
  else
    echo "  FAIL  the five are not nab_mem.s ($n found, $sum bytes)"; bad=1
  fi
else
  if [ $sum -ne 280 ]; then echo "  ok    the five are the C library's ($n sized, $sum bytes), as expected here"
  else echo "  FAIL  the five are nab_mem.s where the C library's were expected"; bad=1; fi
fi
set -- $(arm-none-eabi-readelf -s "$f" | awk '$NF == "poly_block" {print $2, $3}')
if [ -z "$1" ]; then echo "  FAIL  no poly_block"; bad=1
else
  case "$1" in *[13579bdf]) st=Thumb ;; *) st=ARM ;; esac
  if [ "$st" = "${EXPECT_POLY:-ARM}" ]; then echo "  ok    poly_block: $2 bytes, $st state"
  else echo "  FAIL  poly_block: $2 bytes, $st state, expected ${EXPECT_POLY:-ARM}"; bad=1; fi
fi
exit $bad
