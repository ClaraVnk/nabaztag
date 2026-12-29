#!/bin/sh
# The emulator's --esp-tty path (a real bridge on a serial port, for
# v1-esp32-bench.sh), proven without an ESP32: a pseudo-terminal pair
# (socat), the bridge's own link.c on one end (tools/pty-bridge.c, this
# machine's sockets for its Wi-Fi), the emulated PIC built LINK=esp on the
# other, at the wall clock's pace. Same checks as the bench: polls, the
# sound's CRC three times the file's, the OKI's bytes the file's, no
# receive overrun. PASS or FAIL.
#
#   tools/v1-esp32-tty-proof.sh     from firmware-arm/emulator, with podman
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28198}
OUT=$(mktemp -d)
NATIVE=$(cd ../v1-native && pwd)
fail() { echo "FAIL: $*"; exit 1; }

podman build -q -t v1native-toolchain -f "$NATIVE/Containerfile" "$NATIVE" >/dev/null
podman run --rm -v "$NATIVE":/src:z -w /src v1native-toolchain sh -c 'make clean >/dev/null && make LINK=esp' \
  > "$OUT/build.log" 2>&1 || { tail -20 "$OUT/build.log"; fail "the bridge build does not build"; }
cp "$NATIVE/out/18f6525/full.hex" "$OUT/"
podman build -q -t nabaztag-v1-native -f v1/Containerfile .. >/dev/null
mkdir -p "$OUT/t" && cp tools/v1_native_warren.py "$OUT/t/"
python3 tools/violet-vasm/v1-audi.py 16000 1.5 "$OUT/t/tone.audi" >/dev/null
WANT=$(python3 -c 'import binascii, sys; print("%04X" % binascii.crc_hqx(open(sys.argv[1], "rb").read()[16:], 0xFFFF))' "$OUT/t/tone.audi")

WNAME="v1tty-$PORT"
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT
podman rm -f "$WNAME" >/dev/null 2>&1 || true
podman run -d --rm --log-driver k8s-file --network host --name "$WNAME" -v "$OUT/t":/t:ro,z \
  docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" --sound /t/tone.audi >/dev/null
sleep 2
podman run --rm --log-driver none --network host -v "$OUT":/img:z --entrypoint sh nabaztag-v1-native -c "
  socat pty,raw,echo=0,link=/tmp/pic pty,raw,echo=0,link=/tmp/bridge & sleep 1
  pty-bridge /tmp/bridge 127.0.0.1 $PORT 2>/img/bridge.log & sleep 0.5
  ./nabv1 --hex /img/full.hex --pic 6525 --flash-chip 081 --flash /img/sf.bin \
    --seconds 60 --slider 1 --trace-oki --oki-fifo 256 --esp-tty /tmp/pic" > "$OUT/run.log" 2>&1 || true
podman logs "$WNAME" > "$OUT/warren.log" 2>&1 || true

grep -q 'esp: a real bridge on UART1' "$OUT/run.log" || { tail "$OUT/run.log"; fail "--esp-tty did not open the pty"; }
grep -q 'uart: esp: up' "$OUT/run.log" || { grep 'uart:\|esp:' "$OUT/run.log" | tail -20; fail "the PIC never heard the bridge ($OUT)"; }
POLLS=$(grep -c 'uart: poll [0-9]* done' "$OUT/run.log" || true)
[ "$POLLS" -ge 4 ] || { grep 'uart:' "$OUT/run.log" | tail -20; fail "$POLLS polls in 60 s ($OUT)"; }
grep -q 'uart: oki: done' "$OUT/run.log" || fail "the sound was not played ($OUT)"
SC=$(grep -ao '&sc=[0-9A-F]*' "$OUT/warren.log" | head -1 | cut -c5-)
[ "$SC" = "$WANT$WANT$WANT" ] || fail "sc=$SC, wanted three times $WANT ($OUT)"
grep 'oki: reg 01 <- ' "$OUT/run.log" | sed -E 's/.*bytes //' | tr -d '\n' > "$OUT/oki.hex"
python3 -c 'import sys; sys.exit(0 if bytes.fromhex(open(sys.argv[2]).read()) == open(sys.argv[1], "rb").read()[16:] else 1)' \
  "$OUT/t/tone.audi" "$OUT/oki.hex" || fail "the OKI's bytes are not the file's ($OUT)"
grep -q 'receive overruns on the PIC 0$' "$OUT/run.log" || fail "the PIC's receiver overran ($OUT)"
echo "PASS v1-esp32-tty: $POLLS polls and the sound through link.c on a pty at the wall clock's pace, sc=$WANT three times ($OUT)"
