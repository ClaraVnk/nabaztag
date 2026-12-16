#!/bin/sh
# Where could the flash still come from? Three measurements on a built
# image, inside its own build container (the patched tree, the release gcc),
# with each file's own flags as its Makefile gives them:
#
#   1. what the link took from newlib and libgcc (the image's Nab.elf);
#   2. every function of the crypto files that is smaller in ARM state than
#      in Thumb (a 32 x 32 -> 64 product is a call in Thumb, one UMULL in
#      ARM): candidates for __attribute__((target("arm"))), as poly_arm;
#   3. what -Os would save file by file on what is still at -O1 (object
#      text, before --gc-sections). A measurement, not a recommendation:
#      -Os outside the crypto failed on hardware (docs/FLASH-MAP.md).
#
#   ssh <dev-vm> 'podman run --rm -i localhost/nab-firmware-build:naboot-1.2.1.8-psk sh -s' < firmware-arm/tools/size-levers.sh
set -e
cd /build/nabgcc
arm-none-eabi-gcc --version | head -1
cc_of() {   # the Makefile's own command for obj/$1.o, less its listing and output
  make -n -W $1.c obj/$1.o 2>/dev/null | grep -m1 "gcc -c" | sed "s/-Wa,-adhln=[^ ]*//; s/-MMD//; s/ -o [^ ]*//"
}

echo "== 1. from newlib and libgcc, bytes (Nab.elf)"
arm-none-eabi-nm -S bin/Nab.elf | python3 -c '
import re, sys
want = re.compile(r"^(mem\w+|str\w+|__aeabi_\w+|__\w+di3|__\w+si3|_+\w+_from_thumb|_+\w+_from_arm|\w+_veneer)$")
seen, tot = set(), 0
for l in sys.stdin:
    f = l.split()
    if len(f) == 4 and f[2] in "tTwW" and want.match(f[3]) and (f[0], f[1]) not in seen:
        seen.add((f[0], f[1])); tot += int(f[1], 16)
        print("  %5d %s" % (int(f[1], 16), f[3]))
print("  %5d in all" % tot)'

echo "== 2. crypto functions smaller in ARM state: thumb, arm, saved (less 8 for a veneer)"
for f in src/net/p256 src/net/sae src/net/sha256 src/net/cmac src/net/aes128 src/net/nab_kx src/net/nab_tls \
         src/net/nab_rng src/net/nab_bn src/net/nab_ecdsa src/net/nab_x509 src/net/nab_sha384 src/net/chachapoly \
         src/net/nab_mlkem src/net/hash src/crypto/tweetnacl src/crypto/nab_sig src/crypto/nab_slh; do
  [ -f $f.c ] || continue
  cmd=$(cc_of $f)
  $cmd -w -mthumb -o /tmp/t.o && $cmd -w -marm -o /tmp/a.o
  arm-none-eabi-nm -S /tmp/t.o | awk '$3 ~ /[tT]/ {print $4, $2}' | sort > /tmp/t.txt
  arm-none-eabi-nm -S /tmp/a.o | awk '$3 ~ /[tT]/ {print $4, $2}' | sort > /tmp/a.txt
  join /tmp/t.txt /tmp/a.txt | F=$f python3 -c '
import os, sys
for l in sys.stdin:
    n, t, a = l.split(); t = int(t, 16); a = int(a, 16)
    if a < t: print("  %-18s %-26s %5d %5d %5d" % (os.environ["F"], n, t, a, t - a))'
done

echo "== 3. -Os file by file, where the Makefile says -O1: O1, Os, saved (object text)"
for c in src/*.c src/*/*.c sys/src/*.c; do
  f=${c%.c}; cmd=$(cc_of $f)
  [ -n "$cmd" ] || continue
  case "$cmd" in *" -Os"*) continue ;; esac
  $cmd -w -o /tmp/1.o 2>/dev/null && $cmd -w -Os -o /tmp/s.o 2>/dev/null || continue
  a=$(arm-none-eabi-size /tmp/1.o | awk 'NR==2{print $1}'); b=$(arm-none-eabi-size /tmp/s.o | awk 'NR==2{print $1}')
  [ $a -gt $b ] && printf "  %6d %6d %6d %s\n" $a $b $((a - b)) $f
done | sort -k3 -rn
