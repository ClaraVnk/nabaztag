#!/bin/sh
# The C steps of naboot-1.2.1.8-space, compiled for the ARM7TDMI
# with the firmware's flags (-Os, Thumb, interworking) and run on qemu-arm:
# the host suites prove the C, this proves what the ARM compiler made of it.
#
#   poly_arm                test_chachapoly.c (RFC 8439 and OpenSSL's output
#                           for every length) on a chachapoly.c the step has
#                           patched; poly_block must come out in ARM state;
#   tweetnacl_small_consts  test_tn_consts.c: the step's TweetNaCl against
#                           the one it rewrites, RFC 7748 and RFC 8032.
#   aes_one_schedule        test_aes_one.c: FIPS-197 both ways, then the
#                           step's aes128.c and cmac.c against the two
#                           it rewrites;
#   rate_tables             test_rate_tables.c at ieee80211.c's -O1: every
#                           mask and every rate, tables against switches.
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
  # aes_one_schedule: the old pair prefixed old_, as `make aes-one` does.
  cp ../crypto/aes128.h ../crypto/cmac.h $OUT/inc/net/
  for f in aes128 cmac; do stage aes-old src/net/$f.c ../crypto/$f.c ""; done
  python3 ../apply-mods.py --steps share_sbox $OUT/aes-old > /dev/null
  if [ -n "$TREE" ]; then
    grep -q '/\* aes_one_schedule \*/' $TREE/src/net/cmac.c || { echo "FAIL  $TREE has no aes_one_schedule"; exit 1; }
    for f in aes128 cmac; do stage aes-new src/net/$f.c $TREE/src/net/$f.c ""; done
  else
    for f in aes128 cmac; do stage aes-new src/net/$f.c ../crypto/$f.c ""; done
    python3 ../apply-mods.py --steps share_sbox,aes_one_schedule $OUT/aes-new > /dev/null
  fi
  for d in aes-old aes-new; do
    for f in aes128 cmac; do arm-none-eabi-gcc $F -I$OUT/inc -c $OUT/$d/src/net/$f.c -o $OUT/$d-$f.o; done
    echo "  $d: $(arm-none-eabi-size -t $OUT/$d-aes128.o $OUT/$d-cmac.o | awk 'END {print $1}') bytes of text (aes128.c and cmac.c)" >> $OUT/sizes.txt
  done
  for f in aes128 cmac; do
    arm-none-eabi-objcopy $(arm-none-eabi-nm $OUT/aes-old-$f.o | awk '$NF ~ /^(aes|rsn|bip)/ {printf "--redefine-sym %s=old_%s ", $NF, $NF}') $OUT/aes-old-$f.o
  done
  arm-none-eabi-gcc $F -DAES_ONE_N=2000 -I$OUT/inc -o $OUT/aes.elf test_aes_one.c \
    $OUT/aes-old-aes128.o $OUT/aes-old-cmac.o $OUT/aes-new-aes128.o $OUT/aes-new-cmac.o
  # rate_tables: the functions cut out of ieee80211.c, as `make rate-tables` does.
  cut_rates() { tr -d '\r' < $1 | sed -n "/^$2/,/^static uint8_t ieee80211_crypt_to_rt2501cipher/p" | sed '$d' > $3; test -s $3; }
  stage rate src/net/ieee80211.c ../vendor/nabgcc/src/net/ieee80211.c ""
  mkdir -p $OUT/rate/inc/usb && cp ../vendor/nabgcc/inc/usb/rt2501usb.h $OUT/rate/inc/usb/
  cut_rates $OUT/rate/src/net/ieee80211.c 'static uint16_t ieee80211_rate_to_mask' $OUT/rate/old.inc
  if [ -n "$TREE" ]; then
    cut_rates $TREE/src/net/ieee80211.c '\/\* rate_tables (apply-mods.py' $OUT/rate/new.inc || { echo "FAIL  $TREE has no rate_tables"; exit 1; }
  else
    python3 ../apply-mods.py --steps rate_tables $OUT/rate > /dev/null
    cut_rates $OUT/rate/src/net/ieee80211.c '\/\* rate_tables (apply-mods.py' $OUT/rate/new.inc
  fi
  cat ../vendor/nabgcc/inc/usb/rt2501usb.h ../vendor/nabgcc/inc/usb/rt2501usb_hw.h | tr -d '\r' \
    | grep -E '^#define[[:space:]]+(IEEE80211_RATEMASK|RT2501_RATEMASK|RT2501_RATE)_[0-9_]+[[:space:]]' > $OUT/rate/defs.h
  arm-none-eabi-gcc -O1 -mthumb -mthumb-interwork -mcpu=arm7tdmi --specs=rdimon.specs -I$OUT/rate -o $OUT/rate.elf test_rate_tables.c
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
  echo "== aes_one_schedule on qemu-arm (arm7tdmi, -Os)"
  grep aes- $OUT/sizes.txt
  qemu-arm $OUT/aes.elf
  echo "== rate_tables on qemu-arm (arm7tdmi, Thumb, -O1)"
  qemu-arm $OUT/rate.elf
fi
