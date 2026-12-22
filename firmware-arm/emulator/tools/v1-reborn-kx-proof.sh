#!/bin/sh
# A Nabaztag v1 behind its ESP32-C3 bridge adopts as a Naboot rabbit does
# (adoption v3: the warren commits to its nonce first), and its
# polls then travel inside TLS 1.3 on the key it agreed
# (../../v1-esp32/REBORN.md; main/kx.c, psk.c, conn.c). In Espressif's QEMU
# for the ESP32-C3, whose OpenCores Ethernet stands for the Wi-Fi it does
# not have (build.sh --kx-proof): the bridge's image as the rabbit's, the
# PIC's line spoken to it on UART1 (v1_reborn_pic.py), a warren that does
# what the Terrier does for the exchange and the PSK (v1_reborn_warren.py,
# OpenSSL's primitives).
#   adopt      no key: X25519 + ML-KEM-768 on kx.jsp (v=3, hw=v1reborn), the
#              same colours on both sides, the key in NVS; the poll goes inside
#              TLS 1.3 PSK (psk_dhe_ke; the warren takes nothing else), held
#              while the key is pending
#   tel        'S' also carries what the bridge says of itself (LINK_VERSION
#              4: version, channel, Wi-Fi losses, minutes up, why it started,
#              the line's counters), which the PIC sends on in its poll's bt=
#   state      while the key is pending 'S' tells the PIC so, with the colours
#              (LINK_VERSION 3), and the bridge asks kx.jsp?s=1 inside its
#              session; the owner confirms: 'S' says confirmed, no more asking
#   confirmed  the owner confirms: the poll's full answer and a 12,000 B
#              sound, byte for byte through the line
#   cut        a sound cut with no close_notify: broken, not ended
#   kept       QEMU cold on the same flash: the key from NVS, no new exchange
#   rejected   the owner says the colours differ: refused three times, then
#              a new exchange, other colours, held again
#   lost       a bridge with no key, a warren that holds one: 409, the polls
#              fail, nothing goes in the clear
#   tampered   one bit of the ciphertext changed on the way: two different
#              keys, the session refused
#   v2only     the offer comes without a commitment, as a v2 warren's or as
#              somebody in the middle would send it: refused, no key kept
#   badreveal  the nonce revealed is not the committed one: no key kept
#   no-kx      a server without kx.jsp: spoken to as before
# PASS or FAIL.
#
#   tools/v1-reborn-kx-proof.sh                       from firmware-arm/emulator, with podman
#   tools/v1-reborn-kx-proof.sh --terrier <checkout>  the warren's exchange done by
#                                                     the Terrier's own kx.py and mlkem.py
#
# V1_KX_PORT (28480: the plain port, the TLS one is the next) and
# V1_KX_WARREN (v1-reborn-warren, the warren container's name) keep two
# checkouts proving at once apart: with one name each start removed the
# other's warren (2026-12-23, "the bridge does not answer" three times).
set -eu
cd "$(dirname "$0")/../../v1-esp32"
TOOLS=$(cd ../emulator/tools && pwd)
HTTP=${V1_KX_PORT:-28480} PSK=$((HTTP + 1)) W=${V1_KX_WARREN:-v1-reborn-warren}
OUT=$(mktemp -d)
chmod 755 "$OUT"
fail() { echo "FAIL: $*"; exit 1; }
TERRIER=""
if [ "${1:-}" = --terrier ]; then
  [ -f "${2:-}/terrier/kx.py" ] || fail "no Terrier checkout at ${2:-}"
  TERRIER=$(cd "$2" && pwd)
fi
cleanup() { podman rm -f $W >/dev/null 2>&1 || true; }
cleanup
trap cleanup EXIT

./build.sh --kx-proof $HTTP $PSK > "$OUT/build.log" 2>&1 || { tail -30 "$OUT/build.log"; fail "build"; }
grep -i "binary size\|DRAM" "$OUT/build.log" | head -2 || true

# The warren: Python 3.13 (the PSK callback) and OpenSSL 3.5 (ML-KEM).
if [ -n "$TERRIER" ]; then
  podman run -d --name $W -v "$TOOLS":/t:z,ro -v "$TERRIER/terrier":/terrier/terrier:z,ro \
    docker.io/library/python:3.13-alpine python3 /t/v1_reborn_warren.py $HTTP $PSK --terrier /terrier >/dev/null
else
  podman run -d --name $W -v "$TOOLS":/t:z,ro docker.io/library/python:3.13-alpine sh -c \
    "pip install -q --root-user-action=ignore cryptography==49.0.0 2>/dev/null && exec python3 /t/v1_reborn_warren.py $HTTP $PSK" >/dev/null
fi
i=0; until podman logs $W 2>&1 | grep -q "^v1_reborn_warren:" || [ $i -ge 90 ]; do sleep 1; i=$((i + 1)); done
podman logs $W 2>&1 | grep "^v1_reborn_warren:" || { podman logs $W 2>&1 | tail -5; fail "the warren did not start"; }

# The bridge and the PIC's line, in the warren's network: QEMU's 10.0.2.2
# is then the warren's own 127.0.0.1.
R=0
podman run --rm --network container:$W -v "$PWD":/b:z,ro -v "$TOOLS":/t:z,ro -v "$OUT":/o:z -w /o v1-esp32-idf sh -c '
  esptool.py --chip esp32c3 merge_bin --fill-flash-size 4MB -o /o/flash-fresh.bin \
    0x0 /b/out-kxproof/bootloader.bin 0x8000 /b/out-kxproof/partition-table.bin \
    0xf000 /b/out-kxproof/ota_data_initial.bin 0x20000 /b/out-kxproof/v1-bridge.bin >/dev/null
  # the IDF'"'"'s own eFuses for QEMU: chip revision 0.3, the least this IDF builds for
  python3 -c "import sys; sys.path.insert(0, \"$IDF_PATH/tools\"); from idf_py_actions.qemu_ext import QEMU_TARGETS; open(\"/o/efuse.bin\", \"wb\").write(QEMU_TARGETS[\"esp32c3\"].default_efuse)"
  python3 /t/v1_reborn_pic.py /o '$HTTP > "$OUT/cases.log" 2>&1 || R=$?
cat "$OUT/cases.log"
podman logs $W > "$OUT/warren.log" 2>&1 || true
[ $R -eq 0 ] || { echo "--- the warren ---"; tail -30 "$OUT/warren.log"; fail "see above ($OUT)"; }
for c in adopt tel state confirmed cut kept rejected lost tampered v2only badreveal no-kx; do
  grep -q "^ok $c:" "$OUT/cases.log" || fail "$c did not pass ($OUT)"
done
grep -q "plain: poll for 0019dbdeadbe, which has a key" "$OUT/warren.log" && fail "a poll of a rabbit with a key went in the clear"
echo "PASS v1-reborn-kx: hybrid adoption key agreed by commit-then-reveal and kept, polls inside TLS 1.3 PSK, held until confirmed, the key's state and colours told to the PIC; cut, rejected, lost, tampered, v2only, badreveal and no-kx as they should ($OUT)"
