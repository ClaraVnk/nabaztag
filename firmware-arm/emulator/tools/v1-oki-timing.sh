#!/bin/sh
# What tools/v1-audio-proof.sh cannot see: the bus and the clocks the OKI
# ML2870A is driven with, and the pace of the bursts, Violet's 1.4b against
# the native firmware, for the same 16 kHz tone. The register log and the
# data bytes were equal while Lazare played noise with ours (2026-11-30).
#   1. both firmwares play the tone with --trace-clocks (SSPSTAT, SSPCON1,
#      T2CON, PR2, CCP1CON, CCPR1L at each change), --trace-oki-time (the
#      bus at each OKI chip select, each burst in microseconds) and
#      --oki-fifo (a MODEL of the chip's FIFO: v1/README.md);
#   2. the bus the OKI is spoken to on must be the same line in both logs:
#      SCK rate, SMP, CKE, CKP, the clock on RC2 and its duty; the boot
#      table must have Violet's pauses; and every register the chip was
#      written since the reset must hold Violet's value when the tone
#      starts (63, the volume, apart);
#   3. on the modelled FIFO: no byte lost on a full FIFO, the FIFO empty no
#      more often than with Violet's, never leaner at a refill than
#      Violet's, and the sound as long as its data (10 %).
# The FIFO's depth is not known (no datasheet): OKI_FIFO overrides the 256
# bytes assumed; the result must hold for any depth of 128 or more. PASS or
# FAIL.
#
#   tools/v1-oki-timing.sh       from firmware-arm/emulator, on a machine with podman
#
# V1_PORT overrides the warren's port (28172); V1_TONE the tone's length in
# seconds (1.5; 5 is a spoken sentence's).
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28172}
FIFO=${OKI_FIFO:-256}
SECS=${V1_TONE:-1.5}
OUT=$(mktemp -d)
NATIVE=$(cd ../v1-native && pwd)
DUMPS=$(cd ../v1-icsp/dumps && pwd)
fail() { echo "FAIL: $*"; exit 1; }

echo "== build"
podman build -q -t v1native-toolchain -f "$NATIVE/Containerfile" "$NATIVE" >/dev/null
podman run --rm -v "$NATIVE":/src:z -w /src v1native-toolchain sh -c 'make clean >/dev/null && make >/dev/null' \
  > "$OUT/build.log" 2>&1 || { cat "$OUT/build.log"; fail "the firmware does not build"; }
podman build -q -t nabaztag-v1-native -f v1/Containerfile .. >/dev/null
podman build -q -t violet-vasm -f tools/violet-vasm/Containerfile ../.. >/dev/null

python3 tools/violet-vasm/v1-audi.py 16000 "$SECS" "$OUT/test.audi" >/dev/null
podman run --rm \
  -v "$(cd tools/violet-vasm && pwd)/sound-test.vasm":/out/net/violet/platform/vasm/sound-test.vasm:ro,z \
  -v "$OUT/test.audi":/out/net/violet/platform/vasm/audio/test.audi:ro,z \
  violet-vasm sound-test.vasm > "$OUT/sound.frame"
TRACE="--trace-oki --trace-oki-time --trace-clocks --oki-fifo $FIFO"

echo "== 1. Violet's 1.4b plays the tone"
WNAME="v1okitime-$PORT"
podman rm -f "$WNAME" >/dev/null 2>&1 || true
podman run -d --rm --log-driver k8s-file --network host --name "$WNAME" -v "$PWD/tools/violet-vasm":/t:ro,z -v "$OUT":/img:ro,z \
  docker.io/library/python:3.13-alpine python3 -u /t/violet_warren.py --port "$PORT" --frame /img/sound.frame --after 99 >/dev/null
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT
sleep 2
# shellcheck disable=SC2086
podman run --rm --log-driver none --network host -v "$DUMPS":/d:ro,z nabaztag-v1-native \
  --warren 127.0.0.1 --port80 "$PORT" --hex /d/violet-v1-1.4b.hex --flash-chip 081 --seconds 30 $TRACE \
  > "$OUT/violet.log" 2>&1 || true
podman rm -f "$WNAME" >/dev/null 2>&1 || true

echo "== 2. the native firmware plays it from the serial flash"
mkdir -p "$OUT/fw"
cp "$NATIVE/out/18f6525/full.hex" "$OUT/fw/"
python3 - "$OUT/test.audi" "$OUT/fw/sf.bin" <<'PYEOF'
import struct, sys
audi = open(sys.argv[1], "rb").read()
PAGE, STRIDE, DIR = 264, 528, 976
sf = bytearray(b"\xff" * (4096 * STRIDE))
d = b"SND1" + bytes([1, 1]) + struct.pack("<HI", DIR + 1, len(audi) - 16)
sf[DIR * STRIDE:DIR * STRIDE + len(d)] = d
for i in range(0, len(audi), PAGE):
    p = DIR + 1 + i // PAGE
    sf[p * STRIDE:p * STRIDE + min(PAGE, len(audi) - i)] = audi[i:i + PAGE]
open(sys.argv[2], "wb").write(sf)
PYEOF
# shellcheck disable=SC2086
podman run --rm --log-driver none --network host -v "$OUT/fw":/img:z nabaztag-v1-native \
  --hex /img/full.hex --pic 6525 --flash-chip 081 --flash /img/sf.bin --seconds 24 --slider ${V1_SLIDER:-2} $TRACE \
  > "$OUT/ours.log" 2>&1 || true

echo "== 3. compare"
# Each log from the line that sets the 16 kHz rate: Violet's boot jingle
# (MIDI) and its own start-up are not the tone.
tone() { awk 'f || /oki: reg 35 <- 06/ { f = 1; print }' "$1"; }
strip() { sed -E 's/^\[ *[0-9]+ ms\] //'; }
grep -q 'oki: reg 35 <- 06' "$OUT/violet.log" || fail "Violet never played the tone ($OUT/violet.log)"
grep -q 'oki: reg 35 <- 06' "$OUT/ours.log" || fail "our firmware never played the tone ($OUT/ours.log)"
echo "   the clock registers, last value before the tone (Violet | ours):"
for r in SSPCON1 T2CON PR2 CCP1CON CCPR1L; do
  v=$(awk '/oki: reg 35 <- 06/ { exit } { print }' "$OUT/violet.log" | grep "clocks: $r <-" | tail -1 | sed -E 's/.*<- ([0-9A-F]+):.*/\1/')
  o=$(awk '/oki: reg 35 <- 06/ { exit } { print }' "$OUT/ours.log" | grep "clocks: $r <-" | tail -1 | sed -E 's/.*<- ([0-9A-F]+):.*/\1/')
  echo "     $r  ${v:-(reset value)} | ${o:-(reset value)}"
done
# The bus at the OKI's chip selects: every distinct line, from the boot on.
grep 'oki: bus' "$OUT/violet.log" | strip | sort -u > "$OUT/v-bus.txt"
grep 'oki: bus' "$OUT/ours.log" | strip | sort -u > "$OUT/o-bus.txt"
sed 's/^/   Violet: /' "$OUT/v-bus.txt"
sed 's/^/   ours:   /' "$OUT/o-bus.txt"
BUS=same
cmp -s "$OUT/v-bus.txt" "$OUT/o-bus.txt" || BUS=differs
# The boot table: the 19 writes from 11 <- 21 on (Violet's 0x1F48), with the pauses between
# them (to the millisecond).
table() {
  grep 'oki: reg [0-9A-F][13579BDF] <-\|oki: pause' "$1" | strip | awk '/reg 11 <- 21/ { f = 1 } f' | python3 -c '
import sys, re
out, n = [], 0
for l in sys.stdin:
    m = re.match(r"oki: pause (\d+) us", l)
    if m:
        if n: out.append("(%d ms)" % round(int(m.group(1)) / 1000))
        continue
    m = re.match(r"oki: reg (..) <- (..)$", l.strip())
    if m:
        out.append(m.group(1) + "<-" + m.group(2)); n += 1
        if n == 19: break
print(" ".join(out))'
}
table "$OUT/violet.log" > "$OUT/v-table.txt"
table "$OUT/ours.log" > "$OUT/o-table.txt"
echo "   Violet's boot table: $(cat "$OUT/v-table.txt")"
echo "   ours:                $(cat "$OUT/o-table.txt")"
TABLE=same
cmp -s "$OUT/v-table.txt" "$OUT/o-table.txt" || TABLE=differs
# What the chip holds when the tone starts: every register written since
# the reset. Register 63 is the volume, the program's in Violet's.
state() { tone "$1" | grep 'oki: registers at the start' | head -1 | strip | sed -E 's/^oki: registers at the start: //'; }
state "$OUT/violet.log" > "$OUT/v-state.txt"
state "$OUT/ours.log" > "$OUT/o-state.txt"
echo "   Violet's registers at the tone's start: $(cat "$OUT/v-state.txt")"
echo "   ours:                                   $(cat "$OUT/o-state.txt")"
STATE=same
[ "$(sed -E 's/63=[0-9A-F]+/63=xx/' "$OUT/v-state.txt")" = "$(sed -E 's/63=[0-9A-F]+/63=xx/' "$OUT/o-state.txt")" ] || STATE=differs
# The pace: bursts of 64, their length and the gap, and the modelled FIFO.
pace() {
  tone "$1" | grep 'oki: burst' | strip | python3 -c '
import sys, statistics
rows = [l.split() for l in sys.stdin]
full = [int(r[8]) for r in rows if r[3] == "64"]
gaps = [int(r[11]) for r in rows[1:]]
at = [int(r[6]) for r in rows]
print("%d bursts, a 64-byte burst %d us (median), %d us from one burst to the next (median, %d at most), %d ms from the first to the last"
      % (len(rows), statistics.median(full), statistics.median(gaps), max(gaps), (at[-1] - at[0]) / 1000))'
}
fifo() { tone "$1" | grep 'oki: fifo of' | head -1 | strip; }
echo "   Violet: $(pace "$OUT/violet.log")"
echo "   ours:   $(pace "$OUT/ours.log")"
echo "   Violet: $(fifo "$OUT/violet.log")"
echo "   ours:   $(fifo "$OUT/ours.log")"
num() { fifo "$1" | sed -E "s/.*$2.*/\\1/"; }
V_LOST=$(num "$OUT/violet.log" ' ([0-9]+) lost'); O_LOST=$(num "$OUT/ours.log" ' ([0-9]+) lost')
V_DRY=$(num "$OUT/violet.log" 'empty ([0-9]+) time'); O_DRY=$(num "$OUT/ours.log" 'empty ([0-9]+) time')
V_MS=$(num "$OUT/violet.log" ' ([0-9]+) ms from'); O_MS=$(num "$OUT/ours.log" ' ([0-9]+) ms from')
V_LOW=$(num "$OUT/violet.log" ' ([0-9]+) bytes left'); O_LOW=$(num "$OUT/ours.log" ' ([0-9]+) bytes left')
[ -n "$V_MS" ] || fail "Violet never stopped the tone ($OUT/violet.log)"
[ -n "$O_MS" ] || fail "our firmware never stopped the tone ($OUT/ours.log)"
grep 'uart: oki: done' "$OUT/ours.log" | tail -1 | strip | sed 's/^/   ours says: /'
# The volume: Violet's programs never went above 200 of 255, which is
# attenuation 03 in register 63 (0x1FBC: (FF - volume) >> 4), and the run
# has the switch on loud (--slider 2).
O_ATT=$(awk '/oki: reg 35 <- 06/ { exit } { print }' "$OUT/ours.log" | grep 'oki: reg 63 <-' | tail -1 | sed -E 's/.*<- //')
echo "   ours: register 63 (attenuation) <- $O_ATT with the switch on loud"
[ "$((0x$O_ATT))" -ge 3 ] || fail "our firmware plays louder than Violet's programs ever did (63 <- $O_ATT)"
[ "$BUS" = same ] || fail "the bus the OKI is spoken to on differs ($OUT)"
[ "$TABLE" = same ] || fail "the boot table or its pauses differ ($OUT)"
[ "$STATE" = same ] || fail "the chip's registers at the tone's start differ ($OUT)"
[ "$V_LOST" = 0 ] || fail "Violet's own firmware loses bytes on this FIFO model: the model is wrong ($OUT)"
[ "$O_LOST" = 0 ] || fail "our firmware writes $O_LOST bytes to a full FIFO"
[ "$O_DRY" -le "$V_DRY" ] || fail "our firmware lets the FIFO run empty $O_DRY times, Violet's $V_DRY"
[ "$O_LOW" -ge "$V_LOW" ] || fail "our leanest refill finds $O_LOW bytes in the FIFO, Violet's $V_LOW"
# The length the chip's rate gives: 8000 bytes a second at 16 kHz. Violet's
# own firmware is not the measure here: on a 5 s sound it lets this FIFO
# run empty while it polls (2026-11-30: 8 times, 7.1 s for 5).
WANT_MS=$(($(python3 -c "import os, sys; print((os.path.getsize(sys.argv[1]) - 16) // 8)" "$OUT/test.audi")))
D=$((O_MS - WANT_MS)); [ "$D" -ge 0 ] || D=$((-D))
[ $((D * 10)) -le "$WANT_MS" ] || fail "the tone lasts $O_MS ms with ours, $WANT_MS ms of data (Violet's: $V_MS ms)"
echo "PASS v1-oki-timing: same bus, clocks, boot table with its pauses and registers at the start as Violet's 1.4b; FIFO of $FIFO: nothing lost, empty $O_DRY time(s) (Violet's $V_DRY), $O_LOW bytes left at the leanest refill (Violet's $V_LOW), $O_MS ms (Violet's $V_MS) ($OUT)"
