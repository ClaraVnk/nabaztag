#!/bin/sh
# A long sound on a v1 Reborn (v1-native/src/app/sound.c, LINK=esp): what is
# said to a rabbit was cut at 7.5 s (60,000 B, the card's limit and
# Violet's). Behind the bridge the PIC takes up to a minute (480,000 B)
# into the serial flash, and says so in its poll (cp=01) so the Terrier
# cuts for the others only. Since the same day the sound plays while it
# arrives (v1-reborn-stream-proof.sh): here, what a long sound must still
# be when it does.
# In the emulator: the native firmware built LINK=esp, the bridge's model
# (v1/esp.c: the line at 115,200 baud), the OKI's model (its FIFO, the
# bytes it was fed, the time it played).
#   1. build: LINK=esp; the card's build must not grow, and keeps 60,000;
#   2. the witness, 7.4 s: fetched, played, its CRC three times in sc=
#      (as it came, read again for the OKI, read with the loader's opcode);
#   3. 30 s: the same; how long the fetch took, the OKI's FIFO never empty,
#      every byte fed, played in the sound's own time; its CRC as it
#      came in sc= (the two reads again are not made after a long sound);
#   4. 59.9 s, with an answer lost and one corrupted on the line during
#      the fetch: the same;
#   5. 60.1 s: refused (sp=04), never fetched.
# PASS or FAIL.
#
#   tools/v1-reborn-long-sound-proof.sh  from firmware-arm/emulator, on a machine with podman
#
# V1_PORT overrides the warren's port (28194). About ten minutes.
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28194}
OUT=$(mktemp -d)
NATIVE=$(cd ../v1-native && pwd)
fail() { echo "FAIL: $*"; exit 1; }

echo "== 1. build"
podman build -q -t v1native-toolchain -f "$NATIVE/Containerfile" "$NATIVE" >/dev/null
mkdir -p "$OUT/esp" "$OUT/t"
build() {
  podman run --rm -v "$NATIVE":/src:z -w /src v1native-toolchain sh -c "make clean >/dev/null && make $*" \
    > "$OUT/build.log" 2>&1 || { tail -20 "$OUT/build.log"; fail "make $* does not build"; }
  sed -n '/^app-30:$/,$p' "$OUT/build.log" | grep -E '^flash ' | sed -E 's/^flash ([0-9]+) .*/\1/'
}
CARD=$(build)
[ "$CARD" -le 40964 ] || fail "the card's build grew to $CARD B: it has no room"
E25=$(build LINK=esp)
cp "$NATIVE/out/18f6525/full.hex" "$OUT/esp/"
echo "   application: LINK=esp $E25 B of 40960; the card's $CARD B, unchanged"
podman build -q -t nabaztag-v1-native -f v1/Containerfile .. >/dev/null 2>&1
cp tools/v1_native_warren.py "$OUT/t/"
for s in 7.4 30 59.9 60.1; do python3 tools/violet-vasm/v1-audi.py 16000 "$s" "$OUT/t/s$s.audi" >/dev/null; done
WNAME="v1long-$PORT"
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT

run() {
  name=$1; secs=$2; snd=$3; shift 3
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
  podman run -d --log-driver k8s-file --network host --name "$WNAME" -v "$OUT/t":/t:ro,z \
    docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" --sound "/t/$snd" >/dev/null
  sleep 2
  rm -f "$OUT/esp/sf.bin"
  podman run --rm --log-driver none --network host -v "$OUT/esp":/img:z nabaztag-v1-native \
    --hex /img/full.hex --pic 6525 --flash-chip 081 --flash /img/sf.bin --warren 127.0.0.1 --port80 "$PORT" \
    --seconds "$secs" --slider 1 --oki-fifo 256 --esp "$@" > "$OUT/$name.log" 2>&1 || true
  podman logs "$WNAME" > "$OUT/$name.warren" 2>&1 || true
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
}
at() { grep -m1 "$2" "$OUT/$1.log" | sed -E 's/^\[ *([0-9]+) ms\].*/\1/'; }
# played NAME FILE: the whole of FILE fetched, fed to the OKI and reported
played() {
  f="$OUT/t/$2"; size=$(wc -c < "$f"); data=$((size - 16))
  crc=$(python3 -c 'import binascii, sys; print("%04X" % binascii.crc_hqx(open(sys.argv[1], "rb").read()[16:], 0xFFFF))' "$f")
  grep -q 'p3.jsp.*&cp=[0-9A-F][13579BDF]' "$OUT/$1.warren" || fail "$1: the poll does not say it takes long sounds (cp= bit 01)"
  a=$(at "$1" 'uart: http: sound'); b=$(at "$1" 'uart: sound: in'); c=$(at "$1" 'uart: sound: playing'); d=$(at "$1" 'uart: oki: done')
  [ -n "$a" ] && [ -n "$b" ] && [ -n "$c" ] && [ -n "$d" ] || { grep 'uart: sound\|uart: http\|uart: oki' "$OUT/$1.log" | tail -8; fail "$1: the sound was not fetched and played"; }
  o=$(grep 'oki: fifo of .* ms from start to stop' "$OUT/$1.log" | tail -1)
  # empty once: at the end; a refill never found it empty
  lean=$(echo "$o" | sed -E 's/.* ([0-9]+) bytes left at the leanest refill.*/\1/')
  echo "$o" | grep -q ": $data bytes in, 0 lost on a full fifo, empty 1 time(s)" && [ "$lean" -gt 0 ] \
    || { echo "$o"; fail "$1: the OKI was not fed the sound's $data bytes without a gap"; }
  ms=$(echo "$o" | sed -E 's/.* ([0-9]+) ms from start to stop.*/\1/'); want=$((data / 8))
  [ "$ms" -ge $((want - 300)) ] && [ "$ms" -le $((want + 600)) ] || fail "$1: played in $ms ms, the sound lasts $want ms"
  # the two reads again after the sound (E8, 52) are not made after a long
  # one: 30 s more of a rabbit that hears nothing
  if [ "$size" -le 60000 ]; then sc="$crc$crc$crc"; else sc="${crc}00000000"; fi
  grep -q "p3.jsp.*&sp=01.*&sc=$sc " "$OUT/$1.warren" \
    || { grep 'REQUEST.*&sp=' "$OUT/$1.warren" | tail -2; fail "$1: the poll after it does not say sp=01 and sc=$sc"; }
  r=$(awk -v d="$d" '/uart: http: connect/ { t = $0; sub(/^\[ */, "", t); t += 0; if(t >= d) { print t; exit } }' "$OUT/$1.log")
  echo "   $size B: fetched in $((b - a)) ms ($(( size * 1000 / (b - a) )) B/s), played in $ms ms without a gap ($lean bytes left in the FIFO at the leanest refill), sc=$sc; the poll after it $((r - d)) ms after the last sample"
}

echo "== 2. the witness: 7.4 s"
run short 50 s7.4.audi
played short s7.4.audi
echo "== 3. 30 s"
run s30 110 s30.audi
played s30 s30.audi
echo "== 4. 59.9 s, a bad line during the fetch"
run s60 190 s59.9.audi --esp-lose 400 --esp-corrupt 900
grep 'esp: answer .* lost\|esp: answer .* flipped' "$OUT/s60.log" | sed -E 's/^\[ *[0-9]+ ms\] /   /'
[ "$(grep -c 'esp: answer .* lost\|esp: answer .* flipped' "$OUT/s60.log")" -eq 2 ] || fail "s60: the line was not disturbed during the fetch"
played s60 s59.9.audi
echo "== 5. 60.1 s: more than it takes"
run over 50 s60.1.audi
grep -q 'uart: sound: refused' "$OUT/over.log" || fail "over: not refused"
grep -q '/vl/v1/snd' "$OUT/over.warren" && fail "over: fetched all the same"
grep -q 'p3.jsp.*&sp=04' "$OUT/over.warren" || fail "over: the refusal is not reported (sp=04)"
echo "   refused, not fetched, sp=04 in the next poll"
echo "PASS v1-reborn-long-sound: 30 s and a minute of sound fetched whole through the bridge and played without a gap, the CRC three times, a bad line survived; more refused; LINK=esp $E25 B, the card's build unchanged ($OUT)"
