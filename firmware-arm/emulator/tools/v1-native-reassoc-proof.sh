#!/bin/sh
# The native v1 firmware keeps polling after the card re-associates by
# itself and reports LinkStatus 5 (AP in range), not 1. Lazare, 2026-12-20:
# one poll, a re-association 48 s later (UniFi), the card's last LinkStatus
# 5 read back from the EEPROM at 0x46, and the firmware at blue for good,
# waiting for a 1. The emulator drops the access point at 30 s for 3 s and
# brings it back with status 5; the firmware must poll again after. PASS or
# FAIL. FW=<full.hex> runs a given image instead of a fresh build (the
# control: the firmware before the fix must FAIL).
#
#   tools/v1-native-reassoc-proof.sh    from firmware-arm/emulator, with podman
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28161}
OUT=$(mktemp -d)
NATIVE=$(cd ../v1-native && pwd)
fail() { echo "FAIL: $*"; exit 1; }

mkdir -p "$OUT/fw"
if [ -n "${FW:-}" ]; then cp "$FW" "$OUT/fw/full.hex"; else
  podman build -q -t v1native-toolchain -f "$NATIVE/Containerfile" "$NATIVE" >/dev/null
  podman run --rm -v "$NATIVE":/src:Z -w /src v1native-toolchain sh -c "make clean >/dev/null && make" > "$OUT/build.log" 2>&1 \
    || { cat "$OUT/build.log"; fail "the firmware does not build"; }
  cp "$NATIVE/out/18f6525/full.hex" "$OUT/fw/"
fi
podman build -q -t nabaztag-v1-native -f v1/Containerfile .. >/dev/null
podman run --rm --network host --name "v1warren-$PORT" -v "$PWD/tools":/t:ro,Z \
  docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" \
  > "$OUT/warren.log" 2>&1 &
trap 'podman rm -f "v1warren-$PORT" >/dev/null 2>&1' EXIT
sleep 2
podman run --rm --log-driver none --network host -v "$OUT/fw":/img:Z nabaztag-v1-native \
  --hex /img/full.hex --pic 6525 --flash-chip 081 --flash /img/v1native.flash \
  --warren 127.0.0.1 --port80 "$PORT" --bcast-deaf --seconds 75 \
  --link-down 30 3 --link-back 5 > "$OUT/run.log" 2>&1 || true
grep -E 'card: (link|the access)|uart: (card: link|net: link|poll [0-9]+ done)' "$OUT/run.log"
grep -q 'card: link status 5' "$OUT/run.log" || fail "the emulator never reported LinkStatus 5"
before=$(awk '/card: the access point is gone/{exit} /uart: poll [0-9]+ done/{n++} END{print n+0}' "$OUT/run.log")
after=$(awk '/card: the access point is back/{f=1} f && /uart: poll [0-9]+ done/{n++} END{print n+0}' "$OUT/run.log")
echo "polls before the drop: $before, after the access point came back: $after"
[ "$before" -ge 1 ] || fail "no poll before the drop"
[ "$after" -ge 2 ] || fail "the firmware stopped polling after the card re-associated with status 5"
echo PASS
