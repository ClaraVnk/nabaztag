#!/bin/sh
# The whole v1 Reborn, each half real (../../v1-esp32/REBORN.md, steps 1
# and 2 together): the PIC's firmware (LINK=esp) in the v1 emulator, the
# bridge's image in Espressif's QEMU for the ESP32-C3, the two joined by
# the line (the emulator's --esp-tty on QEMU's UART1), and the warren of
# v1-reborn-kx-proof.sh (v1_reborn_warren.py) for the Terrier. The other
# proofs hold each half against a model of the other; this one holds them
# against each other.
#   - the PIC polls; the bridge adopts (v3) and carries the poll inside TLS
#     1.3 on the key; the warren holds it (pending);
#   - the PIC's five LEDs show the colours the warren holds for the page,
#     worked out here from the warren's own (on/off word, dot correction);
#   - the owner confirms on the warren: the bridge learns it inside its
#     session, the PIC's LEDs go back to the network's, the polls are
#     answered in full;
#   - no poll went in the clear.
# PASS or FAIL. Both run at the wall clock's pace: about two minutes after
# the builds.
#
#   tools/v1-reborn-rabbit-proof.sh    from firmware-arm/emulator, with podman
set -eu
cd "$(dirname "$0")/../../v1-esp32"
TOOLS=$(cd ../emulator/tools && pwd)
NATIVE=$(cd ../v1-native && pwd)
HTTP=28482 PSK=28483 W=v1-reborn-rabbit
MAC=0019dbdeadbe
OUT=$(mktemp -d)
chmod 755 "$OUT"
fail() { echo "FAIL: $*"; exit 1; }
# the bridge lives in the warren's network: it goes first, or the warren stays
cleanup() { for c in $W-pic $W-bridge $W; do podman rm -f $c >/dev/null 2>&1 || true; done; }
cleanup
trap cleanup EXIT

echo "== 1. build: the PIC's firmware, the bridge's image, the emulator"
podman build -q -t v1native-toolchain -f "$NATIVE/Containerfile" "$NATIVE" >/dev/null
# the server the PIC asks for: QEMU's name for the machine it runs on, where the warren is
podman run --rm -v "$NATIVE":/src:z -w /src v1native-toolchain sh -c \
  'make clean >/dev/null && make LINK=esp APP_DEFS="-DSERVER_NAME=\\\"10.0.2.2\\\""' \
  > "$OUT/build-pic.log" 2>&1 || { tail -20 "$OUT/build-pic.log"; fail "the PIC's firmware does not build"; }
cp "$NATIVE/out/18f6525/full.hex" "$OUT/"
./build.sh --kx-proof $HTTP $PSK > "$OUT/build-bridge.log" 2>&1 || { tail -30 "$OUT/build-bridge.log"; fail "the bridge does not build"; }
podman build -q -t nabaztag-v1-native -f ../emulator/v1/Containerfile .. >/dev/null

echo "== 2. the warren, the bridge in QEMU, the PIC in the emulator"
podman run -d --name $W -v "$TOOLS":/t:z,ro docker.io/library/python:3.13-alpine sh -c \
  "pip install -q --root-user-action=ignore cryptography==49.0.0 2>/dev/null && exec python3 /t/v1_reborn_warren.py $HTTP $PSK" >/dev/null
i=0; until podman logs $W 2>&1 | grep -q "^v1_reborn_warren:" || [ $i -ge 90 ]; do sleep 1; i=$((i + 1)); done
podman logs $W 2>&1 | grep -q "^v1_reborn_warren:" || { podman logs $W 2>&1 | tail -5; fail "the warren did not start"; }
warren() { podman exec $W python3 -c 'import sys, urllib.request; print(urllib.request.urlopen("http://127.0.0.1:%s/_proof/%s" % (sys.argv[1], sys.argv[2]), timeout=10).read().decode())' $HTTP "$1"; }
field() { python3 -c 'import json, sys; d = json.load(sys.stdin); print(eval(sys.argv[1], {"d": d}))' "$1"; }

# The bridge, in the warren's network (QEMU's 10.0.2.2 is then the
# warren's 127.0.0.1); its UART1 is a socket in $OUT. -icount: v1_reborn_pic.py.
podman run -d --name $W-bridge --network container:$W -v "$PWD":/b:z,ro -v "$OUT":/o:z -w /o v1-esp32-idf sh -c '
  esptool.py --chip esp32c3 merge_bin --fill-flash-size 4MB -o /o/flash.bin \
    0x0 /b/out-kxproof/bootloader.bin 0x8000 /b/out-kxproof/partition-table.bin \
    0xf000 /b/out-kxproof/ota_data_initial.bin 0x20000 /b/out-kxproof/v1-bridge.bin >/dev/null
  python3 -c "import sys; sys.path.insert(0, \"$IDF_PATH/tools\"); from idf_py_actions.qemu_ext import QEMU_TARGETS; open(\"/o/efuse.bin\", \"wb\").write(QEMU_TARGETS[\"esp32c3\"].default_efuse)"
  exec qemu-system-riscv32 -machine esp32c3 -display none -icount 3 -monitor none \
    -drive file=/o/flash.bin,if=mtd,format=raw \
    -drive file=/o/efuse.bin,if=none,format=raw,id=efuse \
    -global driver=nvram.esp32c3.efuse,property=drive,value=efuse \
    -global driver=timer.esp32c3.timg,property=wdt_disable,value=true \
    -global driver=esp32c3.gpio,property=strap_mode,value=0x08 \
    -nic user,model=open_eth -serial file:/o/bridge.log -serial unix:/o/u1.sock,server=on,wait=off' >/dev/null
i=0; until [ -S "$OUT/u1.sock" ] || [ $i -ge 60 ]; do sleep 1; i=$((i + 1)); done
[ -S "$OUT/u1.sock" ] || { podman logs $W-bridge 2>&1 | tail -5; fail "QEMU did not start"; }
i=0; until grep -q "proof: bridge .* key none" "$OUT/bridge.log" 2>/dev/null || [ $i -ge 60 ]; do sleep 1; i=$((i + 1)); done
grep -q "proof: bridge .* key none" "$OUT/bridge.log" || { tail -20 "$OUT/bridge.log"; fail "the bridge did not start"; }

# The PIC: its UART1 on a pseudo-terminal, that on QEMU's socket.
SECS=110
podman run -d --name $W-pic -v "$OUT":/o:z --entrypoint sh nabaztag-v1-native -c "
  socat pty,raw,echo=0,link=/tmp/pic unix-connect:/o/u1.sock & sleep 1
  ./nabv1 --hex /o/full.hex --pic 6525 --flash-chip 081 --flash /o/sf.bin \
    --seconds $SECS --slider 1 --esp-tty /tmp/pic > /o/pic.log 2>&1" >/dev/null

echo "== 3. adoption, and the colours on the PIC's LEDs"
i=0; until grep -q 'uart: leds: key [0-9A-Fa-f]' "$OUT/pic.log" 2>/dev/null || [ $i -ge 60 ]; do sleep 1; i=$((i + 1)); done
grep -q 'uart: leds: key [0-9A-Fa-f]' "$OUT/pic.log" || {
  grep 'uart:\|esp:' "$OUT/pic.log" | tail -20; tail -20 "$OUT/bridge.log"; podman logs $W 2>&1 | tail; fail "the PIC never showed colours ($OUT)"; }
sleep 3
S=$(warren state)
COLS=$(echo "$S" | field "d['keys']['$MAC']['colors']")
[ "$(echo "$S" | field "d['keys']['$MAC']['state'] + ' ' + d['keys']['$MAC']['hw']")" = "pending v1reborn" ] || fail "the warren holds $S"
want() {
  python3 -c '
import sys
rgb = ["100", "010", "001", "110", "011", "101", "111", "110"]      # the page: red green blue yellow cyan magenta white orange
on, dc = "", []
for c in sys.argv[1]:
    r, g, b = rgb[int(c)]
    on += "".join("#" if x == "1" else "." for x in (r, b, g))
    dc += ["7f", "7f", "40" if c == "7" else "7f"]
print(on + "." if sys.argv[2] == "on" else " ".join(dc + ["7f"]))' "$1" "$2"
}
GOT=$(grep '\] leds: [#.]' "$OUT/pic.log" | tail -1 | sed -E 's/^\[[^]]*\] //')
[ "$GOT" = "leds: $(want "$COLS" on)" ] || { grep 'leds' "$OUT/pic.log" | tail; fail "the LEDs are '$GOT', the warren's colours $COLS want $(want "$COLS" on)"; }
DC=$(grep 'leds dc:' "$OUT/pic.log" | tail -1 | sed -E 's/^\[[^]]*\] //')
[ "$DC" = "leds dc: $(want "$COLS" dc)" ] || fail "the dot correction is '$DC', wanted $(want "$COLS" dc)"
grep -q "adoption v3, committed" "$OUT/bridge.log" || fail "the bridge did not adopt by v3"
echo "   the warren's page: $COLS; the PIC's LEDs: $GOT"
echo "   $DC"

echo "== 4. the owner confirms"
sleep 8
HELD=$(warren state | field "d['seen']['held']")
[ "$HELD" -ge 1 ] || fail "no poll was held while the key was pending"
warren "confirm?m=$MAC" >/dev/null
i=0; until grep -q 'uart: leds: key off' "$OUT/pic.log" || [ $i -ge 40 ]; do sleep 1; i=$((i + 1)); done
grep -q 'uart: leds: key off' "$OUT/pic.log" || { grep 'uart: leds\|uart: poll' "$OUT/pic.log" | tail; tail -8 "$OUT/bridge.log"; fail "the colours stayed after the owner confirmed ($OUT)"; }
echo "   the colours went $i s after the confirmation"
grep -q "the Terrier says the key is confirmed" "$OUT/bridge.log" || fail "the bridge did not learn it from the Terrier"
i=0; until [ "$(warren state | field "d['seen']['answered']")" -ge 2 ] || [ $i -ge 45 ]; do sleep 1; i=$((i + 1)); done
S=$(warren state)
ANS=$(echo "$S" | field "d['seen']['answered']")
[ "$ANS" -ge 2 ] || fail "the polls were not answered in full after the confirmation ($ANS)"
[ "$(echo "$S" | field "d['seen']['plain_polls']")" = 0 ] || fail "a poll went in the clear"
POLLS=$(grep -c 'uart: poll [0-9]* done' "$OUT/pic.log" || true)
[ "$POLLS" -ge $((HELD + ANS - 1)) ] || fail "the PIC counts $POLLS polls done, the warren $HELD held and $ANS answered"
podman logs $W > "$OUT/warren.log" 2>&1 || true
echo "PASS v1-reborn-rabbit: the PIC's firmware and the bridge's image together: adopted by v3, colours $COLS on the PIC's LEDs as on the warren's page, $HELD polls held then $ANS answered inside TLS 1.3 PSK once confirmed, none in the clear ($OUT)"
