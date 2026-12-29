#!/bin/sh
# The Terrier updates and restarts a v1 Reborn's bridge, on its owner's
# click, and the bridge checks the PIC's image, signed twice as its own
# but with a pair of keys of its own (2026-12-23), before the PIC is given it (../../v1-esp32/main/upd.c, REBORN.md 6;
# 2026-12-22). Until then the bridge took an image from its own page only,
# and the PIC's images were signed with a key per rabbit typed on the
# Terrier's host. In Espressif's QEMU for the ESP32-C3 (its Ethernet for the
# Wi-Fi, build.sh --kx-proof), the PIC's line spoken on UART1
# (v1_bridge_update_proof.py), the proof's warren for the Terrier
# (v1_reborn_warren.py): the bridge's image is the rabbit's but for its
# network, its ports and its signing keys, which are the proof's own: a
# pair for the bridge's images, another for the PIC's.
#   held         a PIC that told no key: its image request goes out as
#                before; after 'K' it never leaves the bridge. The adoption
#                key not confirmed yet: nothing is asked of the Terrier
#   pic          confirmed: the PIC image the Terrier names is fetched, both
#                signatures checked by the bridge, and the PIC's request is
#                answered with the loader's head (HMAC under the PIC's key)
#                and the image, as mkimage.py makes them
#   pic-refused  other keys, the bridge's own keys (under the PIC's
#                domain), the bridge's domain (under the PIC's keys), a byte
#                changed, another board: said (pf=), and the PIC is given
#                nothing
#   other-keys   a bridge image signed with other keys, the PIC's: fetched
#                once, refused, said (bf=<version>.2), withdrawn; the old
#                image runs on
#   cut          an image cut half way: not installed, said (bf=<version>.1)
#   restart      "restart": taken once
#   update       a signed image: fetched inside the session on the key,
#                both signatures good, taken; the new version runs, is kept
#                after its 30 s, and says its version
#   older        the older version offered to the newer: taken
#   rolled-back  the new image cut before its 30 s: the bootloader comes
#                back to the old one, which says so (bf=<version>.4)
# PASS or FAIL. About ten minutes after the builds.
#
# V1_PORT overrides the warren's port (28486, and the next one); the
# warren's container is named after it, so that two checkouts prove at once.
# V1_PROBE=1 runs the same cases under v1_bridge_probe.py: when the bridge
# stops answering its line, who holds its locks and where (gdb on QEMU's stub).
# V1_BRIDGE_SRC=<another checkout's firmware-arm/v1-esp32> proves that
# tree's bridge with this tree's tools (a control: v1-bridge-update-ab.sh).
# V1_OUT=<directory> keeps the builds there and, when they are there
# already, runs the cases again on them without building (a short path: the
# line is a UNIX socket in it).
# V1_QEMU=<a qemu-system-riscv32 under V1_OUT> runs the cases under that
# emulator in place of the image's (a control: Espressif's release
# tarballs run as they are in the image); the cases' first line says which.
#
#   tools/v1-bridge-update-proof.sh                       from firmware-arm/emulator, with podman
#                                                         and OpenSSL 3.5 or later
set -eu
cd "$(dirname "$0")/../../v1-esp32"
TOOLS=$(cd ../emulator/tools && pwd)
HTTP=${V1_PORT:-28486}
PSK=$((HTTP + 1)) W=v1-bridge-update
[ $HTTP = 28486 ] || W=v1-bridge-update-$HTTP
VB=9.9.9
OUT=${V1_OUT:-$(mktemp -d)}
mkdir -p "$OUT"
chmod 755 "$OUT"
SRC=$(cd "${V1_BRIDGE_SRC:-.}" && pwd)
fail() { echo "FAIL: $*"; exit 1; }
cleanup() { podman rm -f $W >/dev/null 2>&1 || true; }
cleanup
trap cleanup EXIT
SIGN=tools/sign-bridge.py
VA=$(sed -n 's/^#define BRIDGE_VERSION  "\(.*\)"$/\1/p' "$SRC/main/bridge.h")
[ -n "$VA" ] || fail "no BRIDGE_VERSION in $SRC/main/bridge.h"

if [ -f "$OUT/img/v1-bridge.bin" ]; then
echo "== the builds of $OUT, again"
rm -f "$OUT"/u-*.log "$OUT"/u*.sock "$OUT"/flash.bin "$OUT"/flash-before.bin "$OUT"/cases.log "$OUT"/warren.log
else
echo "== build: the bridge at $VA and at $VB, the proof's keys"
# k the bridge's pair, kp the PIC images'; k2 and kp2 are nobody's
for k in k k2; do python3 $SIGN keys "$OUT/$k" >/dev/null; done
for k in kp kp2; do python3 $SIGN keys-pic "$OUT/$k" >/dev/null; done
export REBORN_PUB="$OUT/kp/reborn_pubkey.h"
BRIDGE_PUB="$OUT/k/bridge_pubkey.h" "$SRC/build.sh" --kx-proof $HTTP $PSK > "$OUT/build-A.log" 2>&1 || { tail -30 "$OUT/build-A.log"; fail "build $VA"; }
BRIDGE_PUB="$OUT/k/bridge_pubkey.h" "$SRC/build.sh" --kx-proof $HTTP $PSK $VB > "$OUT/build-B.log" 2>&1 || { tail -30 "$OUT/build-B.log"; fail "build $VB"; }
grep -i "total image size\|binary size" "$OUT/build-A.log" | head -2 | sed 's/^/   /' || true
python3 $SIGN sign "$SRC/out-kxproof/v1-bridge.bin" "$OUT/A.signed" --ed "$OUT/k/ed25519.pem" --ml "$OUT/k/mldsa65.pem"
python3 $SIGN sign "$SRC/out-kxproof-$VB/v1-bridge.bin" "$OUT/B.signed" --ed "$OUT/k/ed25519.pem" --ml "$OUT/k/mldsa65.pem"
# other keys for a bridge image: the PIC images' pair, which this bridge knows
python3 $SIGN sign "$SRC/out-kxproof-$VB/v1-bridge.bin" "$OUT/B.other" --ed "$OUT/kp/ed25519.pem" --ml "$OUT/kp/mldsa65.pem"
python3 $SIGN verify "$OUT/B.signed" --pub "$OUT/k/bridge_pubkey.h" >/dev/null || fail "the bridge image does not verify"
python3 $SIGN verify "$OUT/B.other" --pub "$OUT/k/bridge_pubkey.h" >/dev/null && fail "the PIC's keys verify a bridge image"
# The PIC's images: mkimage.py's header at 0x40 is all the bridge reads of one.
python3 - "$OUT" <<'PY'
import struct, sys
for name, board in (("P.bin", 0x25), ("P27.bin", 0x27)):
    img = bytearray((i * 7 + board) & 0xFF for i in range(28032))
    img[0x40:0x4C] = b"NBV1" + bytes([1, board]) + struct.pack("<HI", 31, len(img))
    open(f"{sys.argv[1]}/{name}", "wb").write(img)
PY
python3 $SIGN sign-pic "$OUT/P.bin" "$OUT/P.signed" --ed "$OUT/kp/ed25519.pem" --ml "$OUT/kp/mldsa65.pem"
python3 $SIGN sign-pic "$OUT/P27.bin" "$OUT/P27.signed" --ed "$OUT/kp/ed25519.pem" --ml "$OUT/kp/mldsa65.pem"
python3 $SIGN sign-pic "$OUT/P.bin" "$OUT/P.other" --ed "$OUT/kp2/ed25519.pem" --ml "$OUT/kp2/mldsa65.pem"
# the bridge's own keys, the very ones this build takes its own images
# under, sign a PIC image as the release would: they must not pass
python3 $SIGN sign-pic "$OUT/P.bin" "$OUT/P.bridgekeys" --ed "$OUT/k/ed25519.pem" --ml "$OUT/k/mldsa65.pem"
# the PIC's keys under the bridge's domain: the domains still part the two
python3 $SIGN sign "$OUT/P.bin" "$OUT/P.asbridge" --ed "$OUT/kp/ed25519.pem" --ml "$OUT/kp/mldsa65.pem"
python3 $SIGN verify-pic "$OUT/P.signed" --pub "$REBORN_PUB" >/dev/null || fail "the PIC image does not verify"
python3 $SIGN verify-pic "$OUT/P.bridgekeys" --pub "$REBORN_PUB" >/dev/null && fail "the bridge's keys verify a PIC image"
python3 $SIGN verify-pic "$OUT/P.asbridge" --pub "$REBORN_PUB" >/dev/null && fail "a bridge-domain signature verifies as a PIC image's"
cp "$OUT/P.signed" "$OUT/P.changed" && printf '\001' | dd of="$OUT/P.changed" bs=1 seek=20000 conv=notrunc 2>/dev/null
rm -rf "$OUT"/k/*.pem "$OUT"/kp/*.pem "$OUT/k2" "$OUT/kp2"
chmod a+r "$OUT"/*.signed "$OUT"/B.other "$OUT"/P.*
echo "   $(wc -c < "$OUT/B.signed") B signed"
# the image the cases start from, kept with its ELF when the build left one
mkdir "$OUT/img"
cp "$SRC"/out-kxproof/bootloader.bin "$SRC"/out-kxproof/partition-table.bin "$SRC"/out-kxproof/ota_data_initial.bin "$OUT/img/"
[ ! -f "$SRC/out-kxproof/v1-bridge.elf" ] || cp "$SRC/out-kxproof/v1-bridge.elf" "$OUT/"
cp "$SRC/out-kxproof/v1-bridge.bin" "$OUT/img/"
fi

# The warren: it serves the images from the same directory, by the same path.
podman run -d --name $W -v "$TOOLS":/t:z,ro -v "$OUT":"$OUT":z,ro docker.io/library/python:3.13-alpine sh -c \
  "pip install -q --root-user-action=ignore cryptography==49.0.0 2>/dev/null && exec python3 /t/v1_reborn_warren.py $HTTP $PSK" >/dev/null
i=0; until podman logs $W 2>&1 | grep -q "^v1_reborn_warren:" || [ $i -ge 90 ]; do sleep 1; i=$((i + 1)); done
podman logs $W 2>&1 | grep "^v1_reborn_warren:" || { podman logs $W 2>&1 | tail -5; fail "the warren did not start"; }

R=0
DRIVER=v1_bridge_update_proof.py
[ -z "${V1_PROBE:-}" ] || DRIVER=v1_bridge_probe.py
podman run --rm --network container:$W -e V1_QEMU="${V1_QEMU:-}" -v "$OUT/img":/b:z,ro -v "$TOOLS":/t:z,ro -v "$OUT":"$OUT":z -w "$OUT" v1-esp32-idf sh -c '
  esptool.py --chip esp32c3 merge_bin --fill-flash-size 4MB -o '"$OUT"'/flash-fresh.bin \
    0x0 /b/bootloader.bin 0x8000 /b/partition-table.bin \
    0xf000 /b/ota_data_initial.bin 0x20000 /b/v1-bridge.bin >/dev/null
  python3 -c "import sys; sys.path.insert(0, \"$IDF_PATH/tools\"); from idf_py_actions.qemu_ext import QEMU_TARGETS; open(\"'"$OUT"'/efuse.bin\", \"wb\").write(QEMU_TARGETS[\"esp32c3\"].default_efuse)"
  python3 /t/'"$DRIVER $OUT $HTTP $VA $VB" > "$OUT/cases.log" 2>&1 || R=$?
cat "$OUT/cases.log"
podman logs $W > "$OUT/warren.log" 2>&1 || true
[ $R -eq 0 ] || { echo "--- the warren ---"; tail -30 "$OUT/warren.log"; fail "see above ($OUT)"; }
for c in held pic pic-refused other-keys cut restart update older rolled-back; do
  grep -q "^ok $c:" "$OUT/cases.log" || fail "$c did not pass ($OUT)"
done
# the PIC's key (the proof's: 40 41 .. 5f) is in no log, the warren's requests included
grep -qi "404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f" "$OUT"/*.log && fail "the PIC's key is in a log"
grep -q "plain: poll for 0019dbdeadbe, which has a key" "$OUT/warren.log" && fail "a poll of a rabbit with a key went in the clear"
echo "PASS v1-bridge-update: the bridge asks inside its session on the key; a PIC image signed Ed25519 + ML-DSA-65 with the PIC images' own keys is checked by the bridge and given to the PIC under its own key, any other refused (the bridge's keys included) and the PIC's request never forwarded; a signed bridge image is taken and runs, one with other keys (the PIC's) or cut is refused and said, an older one is taken, one that does not stay up is undone and said; restart taken once; the PIC's key in no log ($OUT)"
