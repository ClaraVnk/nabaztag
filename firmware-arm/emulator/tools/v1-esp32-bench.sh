#!/bin/sh
# The v1's Wi-Fi bridge on the bench: a real ESP32-C3 on this machine's USB
# port, the PIC the emulator's (the native firmware built LINK=esp), no
# rabbit opened. What v1-esp32-proof.sh cannot show, QEMU's ESP32 having
# no Wi-Fi: the bridge joining the house's Wi-Fi, resolving, connecting
# and carrying a poll and a sound over its real radio.
#
#   1. the bridge built for the bench, flashed (once):
#        ../v1-esp32/build.sh --bench <this machine's LAN address>:28199
#      (built with the release's public keys: its updates come from the
#      release workflow; for a bench that signs its own, keys of its own:
#        ../v1-esp32/tools/sign-bridge.py keys /tmp/bench-keys, then
#        BRIDGE_PUB=/tmp/bench-keys/bridge_pubkey.h before build.sh)
#        ../v1-esp32/flash.sh out-bench
#   2. its Wi-Fi set once from a phone: join "Nabaztag-xxxx", the page
#      opens, the house's network and passphrase, any serial number;
#   3. tools/v1-esp32-bench.sh [/dev/ttyACM0]   from firmware-arm/emulator
#
# The warren here listens on 0.0.0.0:28199 for the bridge: a firewall that
# blocks it needs, for the time of the test,
#   sudo firewall-cmd --add-port=28199/tcp        (gone at the next reload)
# PASS or FAIL, as the proof: polls answered, the sound's CRC three times
# the file's, the OKI's bytes the file's, no receive overrun.
set -eu
cd "$(dirname "$0")/.."
TTY=${1:-/dev/ttyACM0}
PORT=${V1_PORT:-28199}
SECS=${V1_SECONDS:-120}
OUT=$(mktemp -d)
NATIVE=$(cd ../v1-native && pwd)
fail() { echo "FAIL: $*"; exit 1; }
[ -e "$TTY" ] || fail "$TTY is not there: is the bridge plugged in? (ls /dev/ttyACM*)"

echo "== 1. the PIC's firmware, LINK=esp; the emulator"
podman build -q -t v1native-toolchain -f "$NATIVE/Containerfile" "$NATIVE" >/dev/null
podman run --rm -v "$NATIVE":/src:z -w /src v1native-toolchain sh -c 'make clean >/dev/null && make LINK=esp' \
  > "$OUT/build.log" 2>&1 || { tail -20 "$OUT/build.log"; fail "the bridge build does not build"; }
cp "$NATIVE/out/18f6525/full.hex" "$OUT/"
podman build -q -t nabaztag-v1-native -f v1/Containerfile .. >/dev/null
mkdir -p "$OUT/t" && cp tools/v1_native_warren.py "$OUT/t/"
python3 tools/violet-vasm/v1-audi.py 16000 1.5 "$OUT/t/tone.audi" >/dev/null
WANT=$(python3 -c 'import binascii, sys; print("%04X" % binascii.crc_hqx(open(sys.argv[1], "rb").read()[16:], 0xFFFF))' "$OUT/t/tone.audi")

echo "== 2. the warren on 0.0.0.0:$PORT, the emulated PIC on $TTY, $SECS s at the wall clock's pace"
WNAME="v1bench-$PORT"
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT
podman rm -f "$WNAME" >/dev/null 2>&1 || true
podman run -d --rm --log-driver k8s-file --network host --name "$WNAME" -v "$OUT/t":/t:ro,z \
  docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" --host 0.0.0.0 --sound /t/tone.audi >/dev/null
sleep 2
podman run --rm --network host --device "$TTY" --group-add keep-groups --security-opt label=disable \
  -v "$OUT":/img:z nabaztag-v1-native \
  --hex /img/full.hex --pic 6525 --flash-chip 081 --flash /img/sf.bin \
  --seconds "$SECS" --slider 1 --trace-oki --oki-fifo 256 --esp-tty "$TTY" > "$OUT/run.log" 2>&1 || true
podman logs "$WNAME" > "$OUT/warren.log" 2>&1 || true

echo "== 3. what came through"
grep -q 'esp: a real bridge on UART1' "$OUT/run.log" || { tail "$OUT/run.log"; fail "the emulator could not open $TTY"; }
grep -q 'uart: esp: up' "$OUT/run.log" || { grep 'uart:\|esp:' "$OUT/run.log" | tail -20; fail "the PIC never heard the bridge (flashed with out-bench? its Wi-Fi set? $OUT)"; }
grep -m1 'uart: esp: up' "$OUT/run.log" | sed -E 's/^\[ *[0-9]+ ms\] /   /'
POLLS=$(grep -c 'uart: poll [0-9]* done' "$OUT/run.log" || true)
echo "   $POLLS polls answered through the bridge's Wi-Fi"
[ "$POLLS" -ge 2 ] || { grep 'uart:' "$OUT/run.log" | tail -20; fail "fewer than 2 polls (the firewall? the address given to build.sh --bench? $OUT)"; }
grep -q 'uart: oki: done' "$OUT/run.log" || { grep 'uart:' "$OUT/run.log" | tail -20; fail "the sound was not played ($OUT)"; }
SC=$(grep -ao '&sc=[0-9A-F]*' "$OUT/warren.log" | head -1 | cut -c5-)
[ "$SC" = "$WANT$WANT$WANT" ] || fail "sc=$SC, wanted three times $WANT ($OUT)"
grep 'oki: reg 01 <- ' "$OUT/run.log" | sed -E 's/.*bytes //' | tr -d '\n' > "$OUT/oki.hex"
python3 -c 'import sys; sys.exit(0 if bytes.fromhex(open(sys.argv[2]).read()) == open(sys.argv[1], "rb").read()[16:] else 1)' \
  "$OUT/t/tone.audi" "$OUT/oki.hex" || fail "the OKI's bytes are not the file's ($OUT)"
grep -q 'receive overruns on the PIC 0$' "$OUT/run.log" || fail "the PIC's receiver overran ($OUT)"
T0=$(grep -m1 'uart: http: sound' "$OUT/run.log" | sed -E 's/^\[ *([0-9]+) ms\].*/\1/')
T1=$(grep -m1 'uart: sound: in' "$OUT/run.log" | sed -E 's/^\[ *([0-9]+) ms\].*/\1/')
echo "PASS v1-esp32-bench: $POLLS polls and a $(wc -c < "$OUT/t/tone.audi") B sound in $((T1 - T0)) ms over the real bridge's Wi-Fi, sc=$WANT three times ($OUT)"
