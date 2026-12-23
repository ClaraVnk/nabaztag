#!/bin/sh
# A v1 Reborn's PIC takes its own firmware through its bridge, hands the
# Terrier the key its loader checks images with, and restarts when its
# owner asks (../../v1-native/DESIGN.md 7, 8 and 11; 2026-12-22). In the v1
# emulator on Lazare's board (PIC18LF6525, AT45DB081B), the firmware built
# with LINK=esp, the bridge the emulator's model (v1/esp.c around the
# bridge's own link.c), the warren v1_native_warren.py. Until this proof
# the loader's update was proven with the Wi-Fi card only
# (v1-loader-proof.sh): nobody knew whether it worked behind the bridge.
#   1. first boot: slot A seeded; the PIC tells the bridge its image key
#      ('K': the board, the EEPROM's 32 bytes), the key the image was built
#      with; its poll says it takes the restart (cp=3F)
#   2. a good update: v31 offered (frame 10), fetched through the line into
#      slot B, checked and copied by the loader, v31 polls and confirms
#   3. a bad signature: v32 signed with another key is refused by the
#      loader, v31 runs on and does not fetch it again
#   4. back to an older version: v30 chosen on v31, installed (no
#      anti-rollback)
#   5. the release's file: `mkimage.py raw` is the served image without its
#      head, and the loader's head made from it and the rabbit's key (the
#      HMAC, as the bridge makes it once it has checked the release's two
#      signatures) is the one the loader took in step 2
#   6. restart: frame 1A in the answer to one poll (the fourth); the PIC restarts once,
#      polls again from st=00
#   7. a server that says restart with every answer: the rabbit still
#      answers three polls at each start (it never restarts in a loop that
#      keeps it from speaking)
# PASS or FAIL.
#
#   tools/v1-reborn-update-proof.sh   from firmware-arm/emulator, with podman
#
# V1_PORT overrides the warren's port (28196); V1_EMULATOR the emulator
# image's name (nabaztag-v1-native: two proofs of two checkouts at once
# build it over each other, and one from before 'K' does not answer it).
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28196}
OUT=$(mktemp -d)
EMU=${V1_EMULATOR:-nabaztag-v1-native}
NATIVE=$(cd ../v1-native && pwd)
fail() { echo "FAIL: $*"; exit 1; }
need() { grep -q -- "$2" "$1" || fail "$3 ($1)"; }
none() { grep -q -- "$2" "$1" && fail "$3 ($1)"; return 0; }
ms_of() { grep -m1 -- "$2" "$1" | sed -E 's/^\[ *([0-9]+) ms\].*/\1/'; }

echo "== build: the bridge's (LINK=esp)"
podman build -q -t v1native-toolchain -f "$NATIVE/Containerfile" "$NATIVE" >/dev/null
podman run --rm -v "$NATIVE":/src:z -w /src v1native-toolchain sh -c '
  make clean >/dev/null && make LINK=esp >/dev/null && make LINK=esp size &&
  make LINK=esp app image APP_VERSION=30 >/dev/null &&
  make LINK=esp app image APP_VERSION=31 | grep ^image &&
  make LINK=esp app image APP_VERSION=32 KEY=keys/wrong.key >/dev/null &&
  python3 mkimage.py raw --app out/18f6525/app-31.hex --out out/18f6525/app-25-31.bin' \
  > "$OUT/build.log" 2>&1 || { cat "$OUT/build.log"; fail "the firmware does not build"; }
sed 's/^/   /' "$OUT/build.log"
podman build -q -t "$EMU" -f v1/Containerfile .. >/dev/null

FW="$OUT/fw"; mkdir -p "$FW" "$OUT/t"
cp "$NATIVE/out/18f6525/full.hex" "$NATIVE"/out/18f6525/app-3[012].img "$NATIVE/out/18f6525/app-25-31.bin" "$FW/"
cp tools/v1_native_warren.py "$OUT/t/"
cp "$NATIVE/keys/test-rabbit.key" "$OUT/t/"
chmod -R a+rX "$OUT"
WNAME="v1reborn-update-$PORT"
trap 'podman rm -f "$WNAME" >/dev/null 2>&1 || true' EXIT
warren() {
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
  podman run -d --network host --name "$WNAME" -v "$OUT/t":/t:ro,z -v "$FW":/img:ro,z \
    docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" "$@" >/dev/null
  sleep 2
}
wlog() { podman logs "$WNAME" > "$OUT/$1.warren" 2>&1 || true; }
emu() {
  podman run --rm --network host -v "$FW":/img:z "$EMU" \
    --hex /img/full.hex --pic 6525 --flash-chip 081 --flash /img/sf.bin --pic-flash /img/pic.bin \
    --warren 127.0.0.1 --port80 "$PORT" --slider 1 --esp "$@"
}
snap() { cp "$FW/sf.bin" "$OUT/$1.sf"; cp "$FW/pic.bin" "$OUT/$1.pic"; }
restore() { cp "$OUT/$1.sf" "$FW/sf.bin"; cp "$OUT/$1.pic" "$FW/pic.bin"; }
healthy() {
  none "$1" 'halted' "the PIC halted"
  none "$1" 'unknown opcode' "an opcode the emulator does not know"
  none "$1" 'L: no good slot' "the loader found no good slot"
}

echo "== 1. first boot: seeded, the image key told to the bridge"
rm -f "$FW/sf.bin" "$FW/pic.bin"
warren
emu --seconds 30 > "$OUT/run1.log" 2>&1 || true
wlog run1
L="$OUT/run1.log"; healthy "$L"
need "$L" 'uart: L: seeded A' "slot A was not seeded"
need "$L" 'uart: nabv1 native 30' "the application did not start"
need "$L" 'uart: esp: image key told' "the PIC did not tell its image key"
need "$L" 'uart: poll 1 done' "no poll answered"
need "$OUT/run1.warren" 'cp=3F' "the poll does not say the restart is taken (cp=3F)"
CRC=$(python3 - "$NATIVE/keys/test-rabbit.key" <<'PY'
import binascii, sys
key = next(bytes.fromhex(x.strip()) for x in open(sys.argv[1]) if x.strip() and not x.startswith("#"))
print("%04x" % binascii.crc_hqx(key, 0xFFFF))
PY
)
need "$L" "esp: the PIC (board 25) gave its image key, CRC $CRC" "the bridge did not receive the key the image was built with (CRC $CRC)"
[ "$(grep -c 'esp: the PIC (board' "$L")" = 1 ] || fail "the key was told more than once in one start"
echo "   seeded A; 'K' gave the bridge board 25 and the key (CRC $CRC, the build's); cp=3F"
snap s1

echo "== 2. a good update through the bridge: v31"
warren --offer 31 --image /img/app-31.img
emu --seconds 70 > "$OUT/run2.log" 2>&1 || true
wlog run2
L="$OUT/run2.log"; healthy "$L"
need "$L" 'uart: update: v31 offered' "frame 10 was not taken"
need "$L" 'uart: http: image' "the image was not asked for"
need "$L" 'uart: update: image .* B into B' "the image header was not accepted"
need "$L" 'uart: update: written, rebooting' "the slot was not completed"
need "$L" 'uart: L: pending B v001f' "the loader did not see the pending slot"
need "$L" 'uart: L: installed' "the install did not complete"
need "$L" 'uart: nabv1 native 31' "v31 did not start"
need "$L" 'uart: update: image confirmed' "v31 did not confirm itself"
need "$OUT/run2.warren" 'v1/fw?sn=0019DB00BEEF&v=30&b=0x25' "the image was not fetched as DESIGN.md 8 says"
need "$OUT/run2.warren" 'p3.jsp?sn=0019DB00BEEF&v=31' "v31 never polled"
T_OFFER=$(ms_of "$L" 'uart: update: v31 offered'); T_WR=$(ms_of "$L" 'uart: update: written')
T_PEND=$(ms_of "$L" 'uart: L: pending B'); T_INST=$(ms_of "$L" 'uart: L: installed'); T_31=$(ms_of "$L" 'uart: nabv1 native 31')
BYTES=$(grep -m1 -oE 'update: image [0-9]+' "$L" | grep -oE '[0-9]+')
echo "   offered at ${T_OFFER} ms; $BYTES B through the line in $((T_WR - T_OFFER)) ms; loader check and copy $((T_INST - T_PEND)) ms; v31's banner at ${T_31} ms"
snap s2

echo "== 3. a bad signature: v32 signed with another key"
warren --offer 32 --image /img/app-32.img
emu --seconds 70 > "$OUT/run3.log" 2>&1 || true
L="$OUT/run3.log"; healthy "$L"
need "$L" 'uart: update: v32 offered' "v32 was not offered"
need "$L" 'uart: L: bad hmac in A' "the bad signature was not detected"
need "$L" 'uart: L: refused' "the image was not refused"
need "$L" 'uart: nabv1 native 31' "v31 did not run after the refusal"
[ "$(grep -c 'uart: update: v32 offered' "$L")" = 1 ] || fail "the refused version was fetched again after the restart"
echo "   refused by the loader; v31 runs on and does not fetch it again"

echo "== 4. back to an older version: v30 chosen on v31"
restore s2
warren --offer 30 --image /img/app-30.img
emu --seconds 70 > "$OUT/run4.log" 2>&1 || true
L="$OUT/run4.log"; healthy "$L"
need "$L" 'uart: update: v30 offered' "an older version was not taken"
need "$L" 'uart: L: installed' "the loader did not install v30"
need "$L" 'uart: nabv1 native 30' "v30 did not start"
need "$L" 'uart: update: image confirmed' "v30 did not confirm itself"
[ "$(grep -c 'uart: L: installed' "$L")" = 1 ] || fail "the loader installed more than v30"
echo "   v31 -> v30 installed and confirmed"

echo "== 5. the release's file is what the Terrier signs"
python3 - "$FW/app-25-31.bin" "$FW/app-31.img" "$NATIVE/keys/test-rabbit.key" <<'PY' || fail "the raw image and the served one disagree"
import hashlib, hmac, sys
raw, img = open(sys.argv[1], "rb").read(), open(sys.argv[2], "rb").read()
key = next(bytes.fromhex(x.strip()) for x in open(sys.argv[3]) if x.strip() and not x.startswith("#"))
assert img[64:] == raw, "raw is not the served image without its head"
head = bytearray(b"\xff" * 64); head[:12] = raw[0x40:0x4c]; head[12:16] = b"\0\0\0\0"
head[16:48] = hmac.new(key, bytes(head[:12]) + raw, hashlib.sha256).digest()
assert bytes(head) == img[:64], "the head built from raw and the key is not mkimage's"
print(f"   app-25-31.bin, {len(raw)} B: with the rabbit's key it gives the image the loader took in step 2, byte for byte")
PY

echo "== 6. restart: frame 1A in the answer to poll 4"
restore s1
warren --once 4 1A00000101
emu --seconds 75 > "$OUT/run6.log" 2>&1 || true
wlog run6
L="$OUT/run6.log"; healthy "$L"
need "$L" 'uart: restart: asked by the Terrier' "the restart was not taken"
need "$L" 'reset: RESET instruction' "the PIC did not reset"
[ "$(grep -c 'uart: restart: asked by the Terrier' "$L")" = 1 ] || fail "more than one restart for one frame"
[ "$(grep -c 'uart: nabv1 native 30' "$L")" = 2 ] || fail "expected two starts of the application"
[ "$(grep -c 'st=00' "$OUT/run6.warren")" = 2 ] || fail "the poll after the restart does not say a start (st=00)"
T_R=$(ms_of "$L" 'uart: restart: asked'); T_B=$(grep 'uart: nabv1 native 30' "$L" | tail -1 | sed -E 's/^\[ *([0-9]+) ms\].*/\1/')
echo "   restarted at ${T_R} ms, its banner again at ${T_B} ms, then polls from st=00"

echo "== 7. restart said with every answer"
restore s1
warren --frames 1 999 1A00000101
emu --seconds 120 > "$OUT/run7.log" 2>&1 || true
L="$OUT/run7.log"; healthy "$L"
R=$(grep -c 'uart: restart: asked by the Terrier' "$L")
P3=$(grep -c 'uart: poll 3 done' "$L")
[ "$R" -ge 1 ] || fail "no restart at all"
[ "$P3" -ge "$R" ] || fail "$R restarts for $P3 third polls: a restart before three polls were answered"
none "$L" 'uart: poll [12] done.*restart' "a restart in the first two polls"
echo "   $R restarts in 120 s, each after its third answered poll"

echo "PASS v1-reborn-update: behind the bridge the PIC takes v31 ($BYTES B in $((T_WR - T_OFFER)) ms), refuses a bad signature, goes back to v30, tells the bridge its image key, restarts on frame 1A ($OUT)"
