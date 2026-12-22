#!/bin/sh
# The Terrier updates and restarts a v1 Reborn's bridge, on its owner's
# click, and the bridge checks the PIC's image, signed twice as its own,
# before the PIC is given it (../../v1-esp32/main/upd.c, REBORN.md 6;
# 2026-12-22). Until then the bridge took an image from its own page only,
# and the PIC's images were signed with a key per rabbit typed on the
# Terrier's host. In Espressif's QEMU for the ESP32-C3 (its Ethernet for the
# Wi-Fi, build.sh --kx-proof), the PIC's line spoken on UART1
# (v1_bridge_update_proof.py), the proof's warren for the Terrier
# (v1_reborn_warren.py): the bridge's image is the rabbit's but for its
# network, its ports and its signing keys, which are the proof's own.
#   held         a PIC that told no key: its image request goes out as
#                before; after 'K' it never leaves the bridge. The adoption
#                key not confirmed yet: nothing is asked of the Terrier
#   pic          confirmed: the PIC image the Terrier names is fetched, both
#                signatures checked by the bridge, and the PIC's request is
#                answered with the loader's head (HMAC under the PIC's key)
#                and the image, as mkimage.py makes them
#   pic-refused  other keys, the bridge's domain, a byte changed, another
#                board: said (pf=), and the PIC is given nothing
#   other-keys   an image signed with other keys: fetched once, refused,
#                said (bf=<version>.2), withdrawn; the old image runs on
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
#   tools/v1-bridge-update-proof.sh                       from firmware-arm/emulator, with podman
#                                                         and OpenSSL 3.5 or later
set -eu
cd "$(dirname "$0")/../../v1-esp32"
TOOLS=$(cd ../emulator/tools && pwd)
HTTP=28486 PSK=28487 W=v1-bridge-update
VB=9.9.9
OUT=$(mktemp -d)
chmod 755 "$OUT"
fail() { echo "FAIL: $*"; exit 1; }
cleanup() { podman rm -f $W >/dev/null 2>&1 || true; }
cleanup
trap cleanup EXIT
SIGN=tools/sign-bridge.py
VA=$(sed -n 's/^#define BRIDGE_VERSION  "\(.*\)"$/\1/p' main/bridge.h)
[ -n "$VA" ] || fail "no BRIDGE_VERSION in main/bridge.h"

echo "== build: the bridge at $VA and at $VB, the proof's keys"
python3 $SIGN keys "$OUT/k" && python3 $SIGN keys "$OUT/k2"
BRIDGE_PUB="$OUT/k/bridge_pubkey.h" ./build.sh --kx-proof $HTTP $PSK > "$OUT/build-A.log" 2>&1 || { tail -30 "$OUT/build-A.log"; fail "build $VA"; }
BRIDGE_PUB="$OUT/k/bridge_pubkey.h" ./build.sh --kx-proof $HTTP $PSK $VB > "$OUT/build-B.log" 2>&1 || { tail -30 "$OUT/build-B.log"; fail "build $VB"; }
grep -i "total image size\|binary size" "$OUT/build-A.log" | head -2 | sed 's/^/   /' || true
python3 $SIGN sign out-kxproof/v1-bridge.bin "$OUT/A.signed" --ed "$OUT/k/ed25519.pem" --ml "$OUT/k/mldsa65.pem"
python3 $SIGN sign out-kxproof-$VB/v1-bridge.bin "$OUT/B.signed" --ed "$OUT/k/ed25519.pem" --ml "$OUT/k/mldsa65.pem"
python3 $SIGN sign out-kxproof-$VB/v1-bridge.bin "$OUT/B.other" --ed "$OUT/k2/ed25519.pem" --ml "$OUT/k2/mldsa65.pem"
# The PIC's images: mkimage.py's header at 0x40 is all the bridge reads of one.
python3 - "$OUT" <<'PY'
import struct, sys
for name, board in (("P.bin", 0x25), ("P27.bin", 0x27)):
    img = bytearray((i * 7 + board) & 0xFF for i in range(28032))
    img[0x40:0x4C] = b"NBV1" + bytes([1, board]) + struct.pack("<HI", 31, len(img))
    open(f"{sys.argv[1]}/{name}", "wb").write(img)
PY
python3 $SIGN sign-pic "$OUT/P.bin" "$OUT/P.signed" --ed "$OUT/k/ed25519.pem" --ml "$OUT/k/mldsa65.pem"
python3 $SIGN sign-pic "$OUT/P27.bin" "$OUT/P27.signed" --ed "$OUT/k/ed25519.pem" --ml "$OUT/k/mldsa65.pem"
python3 $SIGN sign-pic "$OUT/P.bin" "$OUT/P.other" --ed "$OUT/k2/ed25519.pem" --ml "$OUT/k2/mldsa65.pem"
python3 $SIGN sign "$OUT/P.bin" "$OUT/P.asbridge" --ed "$OUT/k/ed25519.pem" --ml "$OUT/k/mldsa65.pem"
python3 $SIGN verify-pic "$OUT/P.signed" --pub "$OUT/k/bridge_pubkey.h" >/dev/null || fail "the PIC image does not verify"
python3 $SIGN verify-pic "$OUT/P.asbridge" --pub "$OUT/k/bridge_pubkey.h" >/dev/null && fail "a bridge signature verifies as a PIC image's"
cp "$OUT/P.signed" "$OUT/P.changed" && printf '\001' | dd of="$OUT/P.changed" bs=1 seek=20000 conv=notrunc 2>/dev/null
rm -rf "$OUT/k/ed25519.pem" "$OUT/k/mldsa65.pem" "$OUT/k2"
chmod a+r "$OUT"/*.signed "$OUT"/B.other "$OUT"/P.*
echo "   $(wc -c < "$OUT/B.signed") B signed"

# The warren: it serves the images from the same directory, by the same path.
podman run -d --name $W -v "$TOOLS":/t:z,ro -v "$OUT":"$OUT":z,ro docker.io/library/python:3.13-alpine sh -c \
  "pip install -q --root-user-action=ignore cryptography==49.0.0 2>/dev/null && exec python3 /t/v1_reborn_warren.py $HTTP $PSK" >/dev/null
i=0; until podman logs $W 2>&1 | grep -q "^v1_reborn_warren:" || [ $i -ge 90 ]; do sleep 1; i=$((i + 1)); done
podman logs $W 2>&1 | grep "^v1_reborn_warren:" || { podman logs $W 2>&1 | tail -5; fail "the warren did not start"; }

R=0
podman run --rm --network container:$W -v "$PWD":/b:z,ro -v "$TOOLS":/t:z,ro -v "$OUT":"$OUT":z -w "$OUT" v1-esp32-idf sh -c '
  esptool.py --chip esp32c3 merge_bin --fill-flash-size 4MB -o '"$OUT"'/flash-fresh.bin \
    0x0 /b/out-kxproof/bootloader.bin 0x8000 /b/out-kxproof/partition-table.bin \
    0xf000 /b/out-kxproof/ota_data_initial.bin 0x20000 /b/out-kxproof/v1-bridge.bin >/dev/null
  python3 -c "import sys; sys.path.insert(0, \"$IDF_PATH/tools\"); from idf_py_actions.qemu_ext import QEMU_TARGETS; open(\"'"$OUT"'/efuse.bin\", \"wb\").write(QEMU_TARGETS[\"esp32c3\"].default_efuse)"
  python3 /t/v1_bridge_update_proof.py '"$OUT $HTTP $VA $VB" > "$OUT/cases.log" 2>&1 || R=$?
cat "$OUT/cases.log"
podman logs $W > "$OUT/warren.log" 2>&1 || true
[ $R -eq 0 ] || { echo "--- the warren ---"; tail -30 "$OUT/warren.log"; fail "see above ($OUT)"; }
for c in held pic pic-refused other-keys cut restart update older rolled-back; do
  grep -q "^ok $c:" "$OUT/cases.log" || fail "$c did not pass ($OUT)"
done
# the PIC's key (the proof's: 40 41 .. 5f) is in no log, the warren's requests included
grep -qi "404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f" "$OUT"/*.log && fail "the PIC's key is in a log"
grep -q "plain: poll for 0019dbdeadbe, which has a key" "$OUT/warren.log" && fail "a poll of a rabbit with a key went in the clear"
echo "PASS v1-bridge-update: the bridge asks inside its session on the key; a PIC image signed Ed25519 + ML-DSA-65 is checked by the bridge and given to the PIC under its own key, any other refused and the PIC's request never forwarded; a signed bridge image is taken and runs, one with other keys or cut is refused and said, an older one is taken, one that does not stay up is undone and said; restart taken once; the PIC's key in no log ($OUT)"
