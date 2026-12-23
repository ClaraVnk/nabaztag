#!/bin/sh
# The bytes of a sound, from the server to the OKI, on the native v1
# firmware: Lazare played noise with the pace, the bus and the registers
# all Violet's (2026-11-30), so the bytes themselves are checked.
#   1. the warren serves a 16 kHz, 1.5 s Audi tone as frame 13's sound; the
#      firmware fetches it into the serial flash and plays it, on an MSSP
#      where only a read of SSPBUF clears BF (--mssp-strict, as on the
#      part);
#   2. the next poll's sc= must be three times the CRC-16/CCITT-FALSE
#      (0x1021, start 0xFFFF, high bit first, no final XOR; Python's
#      binascii.crc_hqx(data, 0xFFFF)) of the file from its byte 16 on:
#      as received, as read for the OKI (opcode E8), as read with 52;
#   3. the bytes the emulator's OKI received in its bursts must be the
#      file's, and its serial flash must hold the file where it was
#      written;
#   4. no byte was sent with the last one unread (a BF left set would let
#      the firmware run ahead of the bus).
# Then Violet's 1.4b under the same strict rule, as a note, not a check:
# it does not reach its card there, which is why the rule is an option.
# PASS or FAIL.
#
#   tools/v1-sound-crc-proof.sh  from firmware-arm/emulator, on a machine with podman
#
# V1_PORT overrides the warren's port (28173); V1_TONE the tone's length in
# seconds (1.5).
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28173}
OUT=$(mktemp -d)
NATIVE=$(cd ../v1-native && pwd)
DUMPS=$(cd ../v1-icsp/dumps && pwd)
fail() { echo "FAIL: $*"; exit 1; }

echo "== build"
podman build -q -t v1native-toolchain -f "$NATIVE/Containerfile" "$NATIVE" >/dev/null
podman run --rm -v "$NATIVE":/src:z -w /src v1native-toolchain sh -c 'make clean >/dev/null && make' \
  > "$OUT/build.log" 2>&1 || { cat "$OUT/build.log"; fail "the firmware does not build"; }
grep -E '^(loader|app-30):$|^(flash|ram) ' "$OUT/build.log" | tr '\n' ' '; echo
podman build -q -t nabaztag-v1-native -f v1/Containerfile .. >/dev/null

mkdir -p "$OUT/fw" "$OUT/t"
cp tools/v1_native_warren.py "$OUT/t/"
python3 tools/violet-vasm/v1-audi.py 16000 "${V1_TONE:-1.5}" "$OUT/t/tone.audi" >/dev/null
cp "$NATIVE/out/18f6525/full.hex" "$OUT/fw/"
WANT=$(python3 -c 'import binascii, sys; print("%04X" % binascii.crc_hqx(open(sys.argv[1], "rb").read()[16:], 0xFFFF))' "$OUT/t/tone.audi")
[ "$(python3 -c 'import binascii; print("%04X" % binascii.crc_hqx(b"123456789", 0xFFFF))')" = 29B1 ] || fail "this Python's crc_hqx is not CRC-16/CCITT-FALSE"

echo "== 1. the sound fetched and played, strict BF"
WNAME="v1crc-$PORT"
podman rm -f "$WNAME" >/dev/null 2>&1 || true
podman run -d --rm --log-driver k8s-file --network host --name "$WNAME" -v "$OUT/t":/t:ro,z \
  docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" --sound /t/tone.audi >/dev/null
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT
sleep 2
podman run --rm --log-driver none --network host -v "$OUT/fw":/img:z nabaztag-v1-native \
  --hex /img/full.hex --pic 6525 --flash-chip 081 --flash /img/sf.bin --warren 127.0.0.1 --port80 "$PORT" \
  --seconds 100 --slider 1 --mssp-strict --trace-oki --oki-fifo 256 > "$OUT/ours.log" 2>&1 || true
podman logs "$WNAME" > "$OUT/warren.log" 2>&1 || true
podman rm -f "$WNAME" >/dev/null 2>&1 || true

echo "== 2. compare"
grep -q 'uart: oki: done' "$OUT/ours.log" || { grep 'uart:' "$OUT/ours.log" | tail -20; fail "the sound was not played ($OUT)"; }
grep 'uart: oki: done\|uart: sound: crc' "$OUT/ours.log" | sed -E 's/^\[ *[0-9]+ ms\] /   /'
SC=$(grep -ao '&sc=[0-9A-F]*' "$OUT/warren.log" | head -1 | cut -c5-)
SP=$(grep -ao '&sp=[0-9A-F]*' "$OUT/warren.log" | head -1 | cut -c5-)
echo "   the file's data: CRC $WANT; the poll after the sound: sp=$SP sc=$SC"
[ "${#SP}" = 18 ] || fail "sp= is not 18 hex digits any more (sp=$SP): the Terrier parses 10 or 18"
[ "$SC" = "$WANT$WANT$WANT" ] || fail "sc=$SC, wanted three times $WANT (network, OKI, opcode 52)"
# the bytes the OKI model was sent
grep 'oki: reg 01 <- ' "$OUT/ours.log" | sed -E 's/.*bytes //' | tr -d '\n' > "$OUT/oki.hex"
python3 - "$OUT/t/tone.audi" "$OUT/oki.hex" "$OUT/fw/sf.bin" <<'PYEOF' || fail "the bytes differ ($OUT)"
import sys
audi = open(sys.argv[1], "rb").read()
oki = bytes.fromhex(open(sys.argv[2]).read())
sf = open(sys.argv[3], "rb").read()
PAGE, STRIDE, FIRST = 264, 528, 1000
back = b"".join(sf[(FIRST + i) * STRIDE:(FIRST + i) * STRIDE + PAGE] for i in range(len(audi) // PAGE + 1))[:len(audi)]
print("   %d bytes to the OKI: %s; %d bytes in the serial flash from page %d: %s"
      % (len(oki), "the file's data" if oki == audi[16:] else "NOT the file's data",
         len(back), FIRST, "the file" if back == audi else "NOT the file"))
sys.exit(0 if oki == audi[16:] and back == audi else 1)
PYEOF
SPI=$(grep 'spi: .* bytes sent' "$OUT/ours.log" | sed -E 's/^\[ *[0-9]+ ms\] //')
echo "   $SPI"
echo "$SPI" | grep -q ' 0 of them with the last byte unread' || fail "the firmware sent bytes on a BF left set"
grep -q 'spi: write collision' "$OUT/ours.log" && fail "a write collision on the bus"
grep 'oki: fifo of' "$OUT/ours.log" | head -1 | sed -E 's/^\[ *[0-9]+ ms\] /   /'
grep 'oki: fifo of' "$OUT/ours.log" | head -1 | grep -q ' 0 lost on a full fifo, empty 1 time' || fail "the pace changed: bytes lost or the FIFO empty before the end"

echo "== 3. a note: Violet's 1.4b under the strict rule"
podman run --rm --log-driver none --network host -v "$DUMPS":/d:ro,z nabaztag-v1-native \
  --hex /d/violet-v1-1.4b.hex --flash-chip 081 --seconds 15 --mssp-strict > "$OUT/violet-strict.log" 2>&1 || true
podman run --rm --log-driver none --network host -v "$DUMPS":/d:ro,z nabaztag-v1-native \
  --hex /d/violet-v1-1.4b.hex --flash-chip 081 --seconds 15 --trace-clocks > "$OUT/violet.log" 2>&1 || true
echo "   strict:  $(grep -c 'card: ' "$OUT/violet-strict.log" || true) card lines in 15 s; $(grep 'spi: .* bytes sent' "$OUT/violet-strict.log" | sed -E 's/^\[ *[0-9]+ ms\] //')"
echo "   default: $(grep -c 'card: ' "$OUT/violet.log" || true) card lines in 15 s; $(grep 'spi: .* bytes sent' "$OUT/violet.log" | sed -E 's/^\[ *[0-9]+ ms\] //')"
echo "PASS v1-sound-crc: sc=$SC, three times the file's $WANT; the OKI's bytes and the flash's are the file's; no byte sent on a stale BF ($OUT)"
