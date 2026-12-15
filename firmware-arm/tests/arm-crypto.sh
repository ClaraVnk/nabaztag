#!/bin/sh
# The two crypto steps of naboot-1.2.1.8-space, compiled for the ARM7TDMI
# with the firmware's flags (-Os, Thumb, interworking) and run on qemu-arm:
# the host suites prove the C, this proves what the ARM compiler made of it.
#
#   poly_arm                test_chachapoly.c (RFC 8439 and OpenSSL's output
#                           for every length) on a chachapoly.c the step has
#                           patched; poly_block must come out in ARM state;
#   tweetnacl_small_consts  test_tn_consts.c: the step's TweetNaCl against
#                           the one it rewrites, RFC 7748 and RFC 8032.
#
# In the cost harness's image (tools/cost/Containerfile; its own gcc,
# newlib's semihosting for printf), both phases at once:
#
#   podman run --rm -v $PWD/firmware-arm:/fw:Z -w /fw/tests localhost/nab-qemu sh arm-crypto.sh
#
# With the release's compiler and the very files an image was built from:
# PHASE=build in that image's build container (TREE = its patched tree),
# then PHASE=run in the harness's, on the same OUT:
#
#   podman run --rm -v $PWD/firmware-arm:/fw:Z -w /fw/tests -e PHASE=build -e TREE=/build/nabgcc \
#       -e OUT=/fw/bin/arm-crypto localhost/nab-firmware-build:naboot-1.2.1.8-space sh arm-crypto.sh
#   podman run --rm -v $PWD/firmware-arm:/fw:Z -w /fw/tests -e PHASE=run \
#       -e OUT=/fw/bin/arm-crypto localhost/nab-qemu sh arm-crypto.sh
set -e
OUT=${OUT:-/tmp/arm-crypto}
PHASE=${PHASE:-both}
F="-Os -mthumb -mthumb-interwork -mcpu=arm7tdmi --specs=rdimon.specs"
mkdir -p $OUT
stage() {   # stage <dir> <file under the tree> <source> <steps>
  mkdir -p $OUT/$1/$(dirname $2) && touch $OUT/$1/Makefile && cp $3 $OUT/$1/$2
  [ -z "$4" ] || python3 ../apply-mods.py --steps $4 $OUT/$1 > /dev/null
}

if [ $PHASE != run ]; then
  arm-none-eabi-gcc --version | head -1 > $OUT/compiler.txt
  mkdir -p $OUT/inc/net && cp ../crypto/chachapoly.h $OUT/inc/net/
  stage poly-ref src/net/chachapoly.c ../crypto/chachapoly.c ""
  stage tn-ref src/crypto/tweetnacl.c ../upstream/tweetnacl/tweetnacl.c sign_open_alias,verify_wdt,x25519_wdt
  if [ -n "$TREE" ]; then
    # The image's own files, as its mode left them.
    grep -q '/\* poly_arm \*/' $TREE/src/net/chachapoly.c || { echo "FAIL  $TREE has no poly_arm"; exit 1; }
    grep -q '/\* tweetnacl_small_consts \*/' $TREE/src/crypto/tweetnacl.c || { echo "FAIL  $TREE has no tweetnacl_small_consts"; exit 1; }
    stage poly src/net/chachapoly.c $TREE/src/net/chachapoly.c ""
    # strip_tweetnacl took the signing half test_tn_consts.c signs with: the
    # tree's file is checked to be the step's work on the stripped one, and
    # the unstripped one, same step, is what runs.
    stage tn-tree src/crypto/tweetnacl.c ../upstream/tweetnacl/tweetnacl.c x25519_wdt,strip_tweetnacl,sign_open_alias,verify_wdt,tweetnacl_small_consts
    cmp $OUT/tn-tree/src/crypto/tweetnacl.c $TREE/src/crypto/tweetnacl.c || { echo "FAIL  the tree's tweetnacl.c is not this checkout's"; exit 1; }
    echo "tree $TREE" >> $OUT/compiler.txt
  else
    stage poly src/net/chachapoly.c ../crypto/chachapoly.c poly_arm
  fi
  stage tn-small src/crypto/tweetnacl.c ../upstream/tweetnacl/tweetnacl.c sign_open_alias,verify_wdt,x25519_wdt,tweetnacl_small_consts
  : > $OUT/sizes.txt
  for d in poly-ref poly; do
    arm-none-eabi-gcc $F -ffunction-sections -I$OUT/inc -c $OUT/$d/src/net/chachapoly.c -o $OUT/$d.o
    # A Thumb function's symbol value is odd, an ARM one's even.
    state=$(arm-none-eabi-readelf -s $OUT/$d.o | awk '$NF == "poly_block" {v = substr($2, length($2)); print (v ~ /[13579bdf]/) ? "Thumb" : "ARM"}')
    size=$(arm-none-eabi-nm -S $OUT/$d.o | awk '$4 == "poly_block" {print $2}')
    echo "  $d: poly_block $((0x$size)) bytes, state $state" >> $OUT/sizes.txt
    [ $d = poly ] && [ "$state" != ARM ] && { echo "  FAIL  poly_block is not in ARM state"; exit 1; }
  done
  arm-none-eabi-gcc $F -I$OUT/inc -I. -o $OUT/poly.elf test_chachapoly.c $OUT/poly.o
  for d in tn-ref tn-small; do
    arm-none-eabi-gcc $F -w -I../upstream/tweetnacl -c $OUT/$d/src/crypto/tweetnacl.c -o $OUT/$d.o
    echo "  $d: $(arm-none-eabi-size $OUT/$d.o | awk 'NR == 2 {print $1}') bytes of text (the whole of TweetNaCl, signing included)" >> $OUT/sizes.txt
  done
  arm-none-eabi-objcopy $(arm-none-eabi-nm $OUT/tn-small.o | awk '$2 == "T" {printf "--redefine-sym %s=small_%s ", $3, $3}') $OUT/tn-small.o
  # A signature check is 170 M instructions here: fewer random keys than on the host.
  arm-none-eabi-gcc $F -DTN_KEYS=8 -DTN_X=16 -I../upstream/tweetnacl -o $OUT/tn.elf test_tn_consts.c $OUT/tn-ref.o $OUT/tn-small.o
fi

if [ $PHASE != build ]; then
  echo "== compiled by: $(tr '\n' ' ' < $OUT/compiler.txt)"
  echo "== poly_arm on qemu-arm (arm7tdmi, -Os)"
  grep poly $OUT/sizes.txt
  qemu-arm $OUT/poly.elf
  echo "== tweetnacl_small_consts on qemu-arm (arm7tdmi, -Os)"
  grep tn- $OUT/sizes.txt
  qemu-arm $OUT/tn.elf
fi
