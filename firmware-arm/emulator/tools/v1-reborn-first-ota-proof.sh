#!/bin/sh
# Can the PIC image a v1 Reborn was written with before 2026-12-23 (Lazare's:
# LINK=esp, v30, cp=0F, no 'K', no frame 1A) take the next one over the air,
# or does it need a PICkit once more? (Clara, 2026-12-22: "ce serait bien de
# le passer en OTA".) The old image is built from the commit it came from
# (its loader too: the loader is never rewritten over the network), the new
# one from this tree. In the v1 emulator on Lazare's board, behind the
# bridge's model, which sends the image request of a PIC that told no key on
# to the server, as bridge 0.3.0 does and 0.4.0 still does.
#   1. the old image runs: v30, cp=0F, tells no key
#   2. the new image under a key that is not the rabbit's: the old loader
#      refuses it, v30 runs on (a rabbit whose key the Terrier does not
#      hold: nothing can be installed, nothing is broken)
#   3. v31 offered (frame 10), served under the rabbit's own key (what the
#      Terrier does for a rabbit whose key it holds: `set-key`): fetched
#      through the line, checked and copied by the old loader; v31 runs,
#      confirms, says cp=3F and tells the bridge its key ('K'): from there
#      its images are the release's, checked by the bridge (REBORN.md 6)
# PASS or FAIL. About five minutes.
#
#   tools/v1-reborn-first-ota-proof.sh [commit]   from firmware-arm/emulator, with podman and git
#                                                 (default e7dd619: main on 2026-12-22, 22:15)
#
# V1_PORT overrides the warren's port (28203); V1_EMULATOR the emulator
# image's name (nabaztag-v1-native: two proofs of two checkouts at once
# build it over each other, and one from before 'K' does not answer it).
set -eu
cd "$(dirname "$0")/.."
REF=${1:-e7dd619}
PORT=${V1_PORT:-28203}
OUT=$(mktemp -d)
EMU=${V1_EMULATOR:-nabaztag-v1-native}
NATIVE=$(cd ../v1-native && pwd)
fail() { echo "FAIL: $*"; exit 1; }
need() { grep -q -- "$2" "$1" || fail "$3 ($1)"; }
none() { grep -q -- "$2" "$1" && fail "$3 ($1)"; return 0; }

echo "== build: the old image from $REF, the new one from this tree (LINK=esp)"
mkdir "$OUT/old" "$OUT/new"
git -C "$NATIVE" archive "$REF" . | tar -x -C "$OUT/old" || fail "no such commit here: $REF"
tar -C "$NATIVE" --exclude ./out -cf - . | tar -x -C "$OUT/new"
chmod -R a+rwX "$OUT"
podman build -q -t v1native-toolchain -f "$NATIVE/Containerfile" "$NATIVE" >/dev/null
podman run --rm -v "$OUT":/w:z -w /w v1native-toolchain sh -c '
  cd /w/old && make LINK=esp >/dev/null 2>&1 && make LINK=esp size &&
  cd /w/new && make LINK=esp app image APP_VERSION=31 >/dev/null 2>&1 &&
  make LINK=esp app image APP_VERSION=32 KEY=keys/wrong.key >/dev/null 2>&1 &&
  make LINK=esp size APP_VERSION=31' > "$OUT/build.log" 2>&1 || { cat "$OUT/build.log"; fail "the firmware does not build"; }
sed 's/^/   /' "$OUT/build.log"
podman build -q -t "$EMU" -f v1/Containerfile .. >/dev/null

FW="$OUT/fw"; mkdir -p "$FW" "$OUT/t"
cp "$OUT/old/out/18f6525/full.hex" "$OUT/new/out/18f6525/app-31.img" "$FW/"
cp "$OUT/new/out/18f6525/app-32.img" "$FW/app-31-otherkey.img"
cp tools/v1_native_warren.py "$OUT/t/"
chmod -R a+rX "$OUT"
WNAME="v1reborn-first-ota-$PORT"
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
healthy() {
  none "$1" 'halted' "the PIC halted"
  none "$1" 'unknown opcode' "an opcode the emulator does not know"
  none "$1" 'L: no good slot' "the loader found no good slot"
}

echo "== 1. the old image as it runs today"
rm -f "$FW/sf.bin" "$FW/pic.bin"
warren
emu --seconds 30 > "$OUT/run1.log" 2>&1 || true
wlog run1
L="$OUT/run1.log"; healthy "$L"
need "$L" 'uart: nabv1 native 30' "the old application did not start"
need "$L" 'uart: poll 1 done' "no poll answered"
need "$OUT/run1.warren" 'v=30.*cp=0F' "the old image's poll does not say cp=0F: not the build this proof is about"
none "$L" 'image key told' "the old image tells a key: not the build this proof is about"
none "$L" 'esp: the PIC (board' "the bridge was given a key by the old image"
cp "$FW/sf.bin" "$OUT/s1.sf"; cp "$FW/pic.bin" "$OUT/s1.pic"
echo "   v30 polls, cp=0F, no key told"

echo "== 2. the new image under a key that is not the rabbit's"
warren --offer 32 --image /img/app-31-otherkey.img
emu --seconds 70 > "$OUT/run2.log" 2>&1 || true
L="$OUT/run2.log"; healthy "$L"
need "$L" 'uart: update: v32 offered' "the image was not offered"
need "$L" 'uart: L: bad hmac' "the old loader did not see the wrong key"
need "$L" 'uart: L: refused' "the image was not refused"
none "$L" 'uart: nabv1 native 3[12]' "an image under another key runs"
[ "$(grep -c 'uart: nabv1 native 30' "$L")" -ge 2 ] || fail "v30 did not run again after the refusal"
echo "   refused by the old loader; v30 runs on"

echo "== 3. the new image under the rabbit's key, over the air"
cp "$OUT/s1.sf" "$FW/sf.bin"; cp "$OUT/s1.pic" "$FW/pic.bin"
warren --offer 31 --image /img/app-31.img
emu --seconds 80 > "$OUT/run3.log" 2>&1 || true
wlog run3
L="$OUT/run3.log"; healthy "$L"
need "$L" 'uart: update: v31 offered' "frame 10 was not taken"
need "$L" 'uart: update: written, rebooting' "the slot was not completed"
need "$L" 'uart: L: installed' "the old loader did not install it"
need "$L" 'uart: nabv1 native 31' "v31 did not start"
need "$L" 'uart: update: image confirmed' "v31 did not confirm itself"
need "$L" 'uart: esp: image key told' "v31 did not tell the bridge its key"
need "$L" 'esp: the PIC (board 25) gave its image key' "the bridge did not take the key"
need "$OUT/run3.warren" 'v1/fw?sn=0019DB00BEEF&v=30' "the image was not asked of the server by the old image"
need "$OUT/run3.warren" 'v=31.*cp=3F' "v31's poll does not say cp=3F"
BYTES=$(grep -m1 -oE 'update: image [0-9]+' "$L" | grep -oE '[0-9]+')
echo "   $BYTES B taken by the image of $REF, installed by its loader; v31 polls (cp=3F) and tells its key"

echo "PASS v1-reborn-first-ota: the PIC image of $REF (v30, cp=0F) takes v31 of this tree over the air behind the bridge, under the rabbit's own key ($BYTES B), and v31 tells the bridge its key; under another key the old loader refuses it and v30 runs on ($OUT)"
