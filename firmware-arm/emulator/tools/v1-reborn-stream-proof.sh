#!/bin/sh
# A sound played while it arrives on a v1 Reborn (v1-native/src/app/oki.c,
# sound.c, LINK=esp): fetched whole and then played, a sound started a
# little more than its own length after the rabbit took it (Lazare,
# 2026-12-22: taken at 22:45:17, a long silence before the first note).
# Now the OKI is started once what is still to come will be in before the
# chip wants it, and fed from where the firmware waits: between two bytes
# of the line, while a page of the serial flash programs.
# In the emulator: the native firmware built LINK=esp, the bridge's model
# (v1/esp.c: the line at 115,200 baud, the PIC's two-byte receiver and its
# overruns), the OKI's model (its FIFO, the CRC of what it was fed, the
# time of its first byte), the serial flash busy 20 ms after each page
# (--flash-busy 20, the AT45DB081B's tEP), unreadable meanwhile.
#   1. build: LINK=esp, and the same with -DSOUND_WHOLE (the fetch whole
#      first, as before); the card's build must not grow;
#   2. the witness, SOUND_WHOLE, 30 s: the wait before the first sample;
#   3. the same sound, played as it arrives: the first sample within 3 s,
#      the OKI's FIFO never empty, every byte fed and the right ones (CRC),
#      played in the sound's own time, no byte of the line lost, the flash
#      never read while it programmed; sf= in the poll says the wait;
#   4. a minute, on a FIFO of 128 with a bad line (an answer lost, one
#      corrupted): the same, within 5 s (the longer the sound, the more
#      of it must be in before the line's pace covers the rest);
#   5. a slow line (--esp-latency 12: 6 kB a second, less than the chip
#      plays): it starts later, by as much as it must, and never runs dry;
#   6. the server stalls 5 s under the sound (--esp-stall): the chip runs
#      dry once, is not stopped nor started again, goes on, and every byte
#      is fed in order (CRC); sf= counts it;
#   7. the connection lost under the sound: what came is played, sp=03.
# PASS or FAIL.
#
#   tools/v1-reborn-stream-proof.sh  from firmware-arm/emulator, on a machine with podman
#
# V1_PORT overrides the warren's port (28196). About five minutes.
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28196}
OUT=$(mktemp -d)
NATIVE=$(cd ../v1-native && pwd)
fail() { echo "FAIL: $*"; exit 1; }

echo "== 1. build"
podman build -q -t v1native-toolchain -f "$NATIVE/Containerfile" "$NATIVE" >/dev/null
mkdir -p "$OUT/esp" "$OUT/whole" "$OUT/t"
build() {
  podman run --rm -v "$NATIVE":/src:z -w /src v1native-toolchain sh -c "make clean >/dev/null && make $*" \
    > "$OUT/build.log" 2>&1 || { tail -20 "$OUT/build.log"; fail "make $* does not build"; }
  sed -n '/^app-30:$/,$p' "$OUT/build.log" | grep -E '^flash ' | sed -E 's/^flash ([0-9]+) .*/\1/'
}
CARD=$(build)
[ "$CARD" -le 40964 ] || fail "the card's build grew to $CARD B: it has no room"
build LINK=esp APP_DEFS=-DSOUND_WHOLE >/dev/null
cp "$NATIVE/out/18f6525/full.hex" "$OUT/whole/"
E25=$(build LINK=esp)
[ "$E25" -le 40960 ] || fail "LINK=esp is $E25 B: over the loader's 40,960"
cp "$NATIVE/out/18f6525/full.hex" "$OUT/esp/"
echo "   application: LINK=esp $E25 B of 40960; the card's $CARD B"
podman build -q -t nabaztag-v1-native -f v1/Containerfile .. >/dev/null 2>&1
cp tools/v1_native_warren.py "$OUT/t/"
for s in 30 59.9; do python3 tools/violet-vasm/v1-audi.py 16000 "$s" "$OUT/t/s$s.audi" >/dev/null; done
WNAME="v1stream-$PORT"
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT

# run NAME BUILD SECONDS SOUND "WARREN OPTIONS" [emulator options]: the
# sound offered at the fourth poll, the ears home by then (they hold a
# sound back while they turn, as they always did)
run() {
  name=$1; img=$2; secs=$3; snd=$4; w=$5; shift 5
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
  podman run -d --log-driver k8s-file --network host --name "$WNAME" -v "$OUT/t":/t:ro,z \
    docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" --sound "/t/$snd" --sound-at 4 $w >/dev/null
  sleep 2
  : > "$OUT/$img/sf.bin"
  podman run --rm --log-driver none --network host -v "$OUT/$img":/img:z nabaztag-v1-native \
    --hex /img/full.hex --pic 6525 --flash-chip 081 --flash /img/sf.bin --warren 127.0.0.1 --port80 "$PORT" \
    --seconds "$secs" --slider 1 --flash-busy 20 --esp "$@" > "$OUT/$name.log" 2>&1 || true
  podman logs "$WNAME" > "$OUT/$name.warren" 2>&1 || true
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
}
at() { grep -m1 "$2" "$OUT/$1.log" | sed -E 's/^\[ *([0-9]+) ms\].*/\1/'; }
crc_of() { python3 -c 'import binascii, sys; d = open(sys.argv[1], "rb").read()[16:]; d = d[:int(sys.argv[2])] if len(sys.argv) > 2 else d; print("%04X" % binascii.crc_hqx(d, 0xFFFF))' "$@"; }
# fed NAME FILE EMPTY [BYTES]: FILE's data (or its first BYTES) fed to the
# OKI, the right bytes in order, the FIFO empty EMPTY times (1: at the
# end), none of the line's bytes lost, the flash never read while busy,
# the chip started once. Sets FIRST (ms from the fetch's start to the
# first sample), MS, LEAN.
fed() {
  f="$OUT/t/$2"; data=$(( $(wc -c < "$f") - 16 )); [ -z "${4:-}" ] || data=$4
  crc=$(crc_of "$f" "$data")
  a=$(at "$1" 'uart: http: sound'); c=$(at "$1" 'oki: first sample'); d=$(at "$1" 'uart: oki: done')
  [ -n "$a" ] && [ -n "$c" ] && [ -n "$d" ] || { grep 'uart: sound\|uart: http\|uart: oki' "$OUT/$1.log" | tail -8; fail "$1: the sound was not fetched and played"; }
  FIRST=$((c - a))
  o=$(grep 'oki: fifo of .* ms from start to stop' "$OUT/$1.log" | tail -1)
  LEAN=$(echo "$o" | sed -E 's/.* ([0-9]+) bytes left at the leanest refill.*/\1/')
  MS=$(echo "$o" | sed -E 's/.* ([0-9]+) ms from start to stop.*/\1/')
  echo "$o" | grep -q ": $data bytes in, 0 lost on a full fifo, empty $3 time(s)" \
    || { echo "$o"; fail "$1: the OKI was not fed $data bytes with the FIFO empty $3 time(s)"; }
  grep -q "oki: fed crc $crc, 0 read(s) of the serial flash while it programmed" "$OUT/$1.log" \
    || { grep 'oki: fed crc' "$OUT/$1.log"; fail "$1: what the OKI was fed is not the sound's bytes (crc $crc), or the flash was read while busy"; }
  grep -q 'receive overruns on the PIC 0$' "$OUT/$1.log" || { grep 'receive overruns' "$OUT/$1.log"; fail "$1: bytes of the line were lost while the OKI was fed"; }
  [ "$(grep -c 'oki: first sample' "$OUT/$1.log")" -eq 1 ] || fail "$1: the OKI was started more than once"
}
whole() {
  [ "$LEAN" -gt 0 ] || fail "$1: a refill found the FIFO empty"
  want=$(( ($(wc -c < "$OUT/t/$2") - 16) / 8 ))
  [ "$MS" -ge $((want - 300)) ] && [ "$MS" -le $((want + 600)) ] || fail "$1: played in $MS ms, the sound lasts $want ms"
}
# sf NAME: the poll's sf= after the sound, as "ms dry bytes"
sf() {
  v=$(grep -o 'p3.jsp.*&sf=[0-9A-F]*&sp=' "$OUT/$1.warren" | head -1 | sed -E 's/.*&sf=([0-9A-F]*)&sp=/\1/')
  [ ${#v} -eq 10 ] || { grep 'REQUEST.*&sp=' "$OUT/$1.warren" | tail -2; fail "$1: no sf= of ten digits in the poll after the sound"; }
  python3 -c 'import sys; v = sys.argv[1]; print(round(int(v[:4], 16) * 10.92), int(v[4:6], 16), int(v[6:], 16) * 256)' "$v"
}

echo "== 2. the witness: 30 s, fetched whole first (SOUND_WHOLE)"
run w30 whole 120 s30.audi "" --oki-fifo 256
fed w30 s30.audi 1; whole w30 s30.audi
W=$FIRST
set -- $(sf w30)
[ "$3" -eq 0 ] || fail "w30: sf= says it started with $3 B in; it was fetched whole"
[ "$FIRST" -ge 20000 ] || fail "w30: the witness started after $FIRST ms: it did not wait for the whole sound"
echo "   first sample $FIRST ms after the fetch began (sf= says $1 ms), played in $MS ms"

echo "== 3. 30 s, played as it arrives"
run s30 esp 100 s30.audi "" --oki-fifo 256
fed s30 s30.audi 1; whole s30 s30.audi
[ "$FIRST" -le 3000 ] || fail "s30: the first sample $FIRST ms after the fetch began"
grep -q 'uart: oki: dry' "$OUT/s30.log" && fail "s30: the chip ran dry"
set -- $(sf s30)
[ "$2" -eq 0 ] || fail "s30: sf= counts $2 dry"
d=$(( $1 - FIRST )); [ "$d" -ge -60 ] && [ "$d" -le 60 ] || fail "s30: sf= says $1 ms, the first sample came after $FIRST ms"
grep -q 'p3.jsp.*&sp=01.*&sc='"$(crc_of "$OUT/t/s30.audi")"'00000000 ' "$OUT/s30.warren" || fail "s30: the poll after it does not say sp=01 and the CRC as it came"
echo "   first sample $FIRST ms after the fetch began (was $W ms), $3 B in by then; played in $MS ms, FIFO never empty ($LEAN bytes at the leanest refill), sf= $1 ms, $2 dry"
S30=$FIRST

echo "== 4. a minute, a FIFO of 128, a bad line"
run s60 esp 130 s59.9.audi "" --oki-fifo 128 --esp-lose 400 --esp-corrupt 900
[ "$(grep -c 'esp: answer .* lost\|esp: answer .* flipped' "$OUT/s60.log")" -eq 2 ] || fail "s60: the line was not disturbed during the fetch"
fed s60 s59.9.audi 1; whole s60 s59.9.audi
grep -q 'uart: oki: dry' "$OUT/s60.log" && fail "s60: the chip ran dry"
[ "$FIRST" -le 5000 ] || fail "s60: the first sample $FIRST ms after the fetch began"
echo "   first sample after $FIRST ms; played in $MS ms, FIFO never empty ($LEAN bytes at the leanest refill)"

echo "== 5. a slow line: 12 ms for each answer"
run slow esp 110 s30.audi "" --oki-fifo 256 --esp-latency 12
fed slow s30.audi 1; whole slow s30.audi
grep -q 'uart: oki: dry' "$OUT/slow.log" && fail "slow: the chip ran dry"
a=$(at slow 'uart: http: sound'); b=$(at slow 'uart: sound: in')
[ "$FIRST" -gt "$S30" ] || fail "slow: it started as early as on the fast line"
echo "   the fetch at $(( 240016 * 1000 / (b - a) )) B/s: first sample after $FIRST ms, played in $MS ms, FIFO never empty ($LEAN bytes at the leanest refill)"

echo "== 6. the server stalls 5 s under the sound"
run stall esp 120 s30.audi "" --oki-fifo 256 --esp-stall 100000 5
grep -q 'esp: the server stalls' "$OUT/stall.log" || fail "stall: the server did not stall"
fed stall s30.audi 2
[ "$(grep -c 'uart: oki: dry' "$OUT/stall.log")" -eq 1 ] && grep -q 'uart: oki: goes on' "$OUT/stall.log" || fail "stall: not dry once and on again"
set -- $(sf stall)
[ "$2" -eq 1 ] || fail "stall: sf= counts $2 dry, 1 wanted"
echo "   dry once $(( $(at stall 'uart: oki: dry') - $(at stall 'oki: first sample') )) ms into the sound, on again $(( $(at stall 'uart: oki: goes on') - $(at stall 'uart: oki: dry') )) ms later; the chip started once, every byte fed in order, sf= 1 dry"

echo "== 7. the connection lost under the sound"
run cut esp 80 s30.audi "--sound-cut 100016" --oki-fifo 256
grep -q 'uart: sound: cut short, playing' "$OUT/cut.log" || fail "cut: not played out"
# what came, in whole pages of the flash: 100,016 B are 378 pages of 264
fed cut s30.audi 1 $(( 100016 / 264 * 264 - 16 ))
grep -q 'p3.jsp.*&sp=03' "$OUT/cut.warren" || fail "cut: the poll after it does not say sp=03"
echo "   what came was played ($MS ms), sp=03 in the next poll"
echo "PASS v1-reborn-stream: a sound of 30 s starts $S30 ms after the rabbit takes it (fetched whole first: $W ms), a minute on a bad line the same; FIFO never empty, every byte fed, none lost on the line; a slow line starts later, a stalled server is waited for; LINK=esp $E25 B, the card's build $CARD B ($OUT)"
