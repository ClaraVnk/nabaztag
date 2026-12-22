#!/bin/sh
# The v1 relay on each of its boards (../../v1-relay/main/board.h): the
# ESP32-C3 SuperMini, the witness, and Seeed's XIAO ESP32C3. The images
# that are flashed (v1-relay/build.sh, BOARD=...), in Espressif's QEMU for
# the ESP32-C3, their light and their button watched from outside with gdb
# (v1_relay_board_gdb.py, which says what it has to step over and why).
#
#   tools/v1-relay-board-proof.sh [OUT]    from firmware-arm/emulator, with
#                                          podman; ~10 min with the two builds
#   tools/v1-relay-board-proof.sh --no-build [OUT]   the images already in
#                                          v1-relay/out and v1-relay/out-xiao
#
# Shown, for each board:
#   boot          its image starts on the C3 model and reaches app_main
#   status        the `status` line: the SuperMini's ends as it always did;
#                 the XIAO's, which has no light, says the state in words
#   blinks        the five states blink as the SuperMini's did before there
#                 were two boards (the same patterns, checked tick by tick)
#   pins          the light's pin is the board's (GPIO8, or the XIAO's D10,
#                 GPIO10) and no other pin is ever driven; BOOT on GPIO9
#   boot-button   a short press, another, a long one: what each asks for
# and that the two images differ where expected: each says its own board,
# neither the other's.
#
# Not shown, because this QEMU has none: the radio (so nothing about the
# XIAO's external antenna, its range, the rabbit's cell or the set-up
# cell), the USB-Serial-JTAG console, the real pins (QEMU's GPIO keeps no
# output: "the light is GPIO10" is the firmware's call seen at the
# driver's door, not a level on a pad), the BOOT button's contact. For a
# real XIAO: ../../v1-relay/README.md, "What only a XIAO will tell".
set -eu
BUILD=1
[ "${1:-}" = --no-build ] && { BUILD=0; shift; }
cd "$(dirname "$0")/../../v1-relay"
TOOLS=$(cd ../emulator/tools && pwd)
if [ -n "${1:-}" ]; then mkdir -p "$1"; OUT=$(cd "$1" && pwd); else OUT=$(mktemp -d); fi
chmod 755 "$OUT"
fail() { echo "FAIL: $*"; exit 1; }

if [ $BUILD = 1 ]; then
  sh build.sh > "$OUT/build-supermini.log" 2>&1 || { tail -30 "$OUT/build-supermini.log"; fail "build (supermini)"; }
  BOARD=xiao sh build.sh > "$OUT/build-xiao.log" 2>&1 || { tail -30 "$OUT/build-xiao.log"; fail "build (xiao)"; }
fi
[ -f out/v1-relay.elf ] && [ -f out-xiao/v1-relay-xiao.elf ] || fail "no images: run without --no-build"
# QEMU and gdb are in the bridge's toolchain image (../v1-esp32/Containerfile).
podman image exists v1-esp32-idf || podman build -q -t v1-esp32-idf ../v1-esp32 >/dev/null

# watch BOARD AS: BOARD's image under gdb, held to what the board AS should
# do; leaves gdb-AS.log (the control is the SuperMini's image held to the
# XIAO's pins and words).
watch() {
  if [ "$1" = xiao ]; then d=out-xiao n=v1-relay-xiao; else d=out n=v1-relay; fi
  podman run --rm --network none -v "$PWD/$d":/b:z,ro -v "$TOOLS":/t:z,ro -v "$OUT":/o:z -w /o \
    -e IMAGE="$1" -e BOARD="$2" -e N=$n v1-esp32-idf sh -c '
    esptool.py --chip esp32c3 merge_bin --fill-flash-size 4MB -o /o/flash-$IMAGE.bin 0x0 /b/$N-full.bin >/dev/null
    python3 -c "import sys; sys.path.insert(0, \"$IDF_PATH/tools\"); from idf_py_actions.qemu_ext import QEMU_TARGETS; open(\"/o/efuse.bin\", \"wb\").write(QEMU_TARGETS[\"esp32c3\"].default_efuse)"
    # -icount as the bridge proofs (v1_reborn_pic.py): this QEMU loses a yield without it.
    qemu-system-riscv32 -machine esp32c3 -display none -icount 3 -monitor none \
      -drive file=/o/flash-$IMAGE.bin,if=mtd,format=raw -drive file=/o/efuse.bin,if=none,format=raw,id=efuse \
      -global driver=nvram.esp32c3.efuse,property=drive,value=efuse \
      -global driver=timer.esp32c3.timg,property=wdt_disable,value=true \
      -global driver=esp32c3.gpio,property=strap_mode,value=0x08 \
      -serial file:/o/uart0-$IMAGE.log -gdb tcp:127.0.0.1:3333 -S 2>/o/qemu-$IMAGE.log &
    Q=$!
    sleep 1
    R=0
    timeout 600 riscv32-esp-elf-gdb -batch -x /t/v1_relay_board_gdb.py /b/$N.elf > /o/gdb-$BOARD.log 2>&1 || R=$?
    kill $Q 2>/dev/null || true
    grep -aq "^Traceback\|^Python Exception\|^Error occurred in Python" /o/gdb-$BOARD.log && R=1
    exit $R'
}

for b in supermini xiao; do
  watch $b $b || { grep -aE "^(ok |FAIL|   [a-z]|gdb\.error|Traceback)" "$OUT/gdb-$b.log" | tail -20; fail "$b ($OUT/gdb-$b.log)"; }
  echo "== $b"
  grep -aE "^(ok |   [a-z])" "$OUT/gdb-$b.log"
  for c in boot status blinks pins boot-button; do
    grep -aq "^ok $c:" "$OUT/gdb-$b.log" || fail "$b: $c did not pass ($OUT/gdb-$b.log)"
  done
  grep -aq "^done $b" "$OUT/gdb-$b.log" || fail "$b did not finish ($OUT/gdb-$b.log)"
done

# The two images are two boards: each names its own and not the other's.
names() { strings "$1" | grep -xE "supermini|xiao" | sort -u | tr "\n" " "; }
[ "$(names out/v1-relay.bin)" = "supermini " ] || fail "out/v1-relay.bin says: $(names out/v1-relay.bin)"
[ "$(names out-xiao/v1-relay-xiao.bin)" = "xiao " ] || fail "out-xiao/v1-relay-xiao.bin says: $(names out-xiao/v1-relay-xiao.bin)"
grep -aq "the light is GPIO8," "$OUT/gdb-supermini.log" && grep -aq "the light is GPIO10," "$OUT/gdb-xiao.log" \
  || fail "the two boards' lights are not on their own pins"
# Control: the SuperMini's image held to what a XIAO must do has to fail.
mv "$OUT/gdb-xiao.log" "$OUT/gdb-xiao.kept"
if watch supermini xiao; then fail "CONTROL: the SuperMini's image passed as a XIAO's"; fi
mv "$OUT/gdb-xiao.log" "$OUT/gdb-control.log"; mv "$OUT/gdb-xiao.kept" "$OUT/gdb-xiao.log"
grep -aq "^FAIL " "$OUT/gdb-control.log" || fail "CONTROL: it failed without saying why ($OUT/gdb-control.log)"
echo "control OK: the SuperMini's image held to the XIAO's does not pass: $(grep -a "^FAIL " "$OUT/gdb-control.log" | head -1 | cut -c1-110)"
echo "PASS v1-relay-board: the SuperMini's image as before (GPIO8, its status line), the XIAO's the same blinks on D10 and its state in words, BOOT on GPIO9 on both; no radio in QEMU ($OUT)"
