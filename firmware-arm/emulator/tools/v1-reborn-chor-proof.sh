#!/bin/sh
# A choreography on a v1 Reborn (v1-native, LINK=esp; frame 19, chor.c):
# the ears and the LEDs moved in time by the PIC, with a sound or without,
# where the Terrier could only tell ear places poll after poll.
#   2. by itself: each LED step at its tenth of a second, each ear asked at
#      its own, the LEDs back a second after the last step; the ears' places
#      of the polls (frame 11) not taken while it plays, taken after;
#   3. with a sound: it waits for the sound and starts with it; the LEDs
#      change and an ear turns and stops at its place under the sound, and
#      the sound has no gap (the OKI's FIFO never empty before its end);
#   4. with a sound that never comes: nothing plays.
# The poll says the build takes it (cp=3F: bit 08 for it).
# In the emulator: the native firmware built LINK=esp, the bridge's model,
# the frames given by the warren (--frames FROM TO HEX). PASS or FAIL.
#
#   tools/v1-reborn-chor-proof.sh  from firmware-arm/emulator, on a machine with podman
#
# V1_PORT overrides the warren's port (28197). About five minutes.
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28197}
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
python3 tools/violet-vasm/v1-audi.py 16000 12 "$OUT/t/tone.audi" >/dev/null
WNAME="v1chor-$PORT"
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT

# run NAME SECONDS WARREN OPTIONS...
run() {
  name=$1; secs=$2; shift 2
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
  podman run -d --log-driver k8s-file --network host --name "$WNAME" -v "$OUT/t":/t:ro,z \
    docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" "$@" >/dev/null
  sleep 2
  rm -f "$OUT/esp/sf.bin"
  podman run --rm --log-driver none --network host -v "$OUT/esp":/img:z nabaztag-v1-native \
    --hex /img/full.hex --pic 6525 --flash-chip 081 --flash /img/sf.bin --warren 127.0.0.1 --port80 "$PORT" \
    --seconds "$secs" --slider 1 --trace-oki --oki-fifo 256 --esp > "$OUT/$name.log" 2>&1 || true
  podman logs "$WNAME" > "$OUT/$name.warren" 2>&1 || true
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
}
ms() { sed -E 's/^\[ *([0-9]+) ms\].*/\1/'; }
# first NAME PATTERN AFTER_MS: when PATTERN is first seen after AFTER_MS
first() { awk -v a="$3" -v pat="$2" '{ t = $0; sub(/^\[ */, "", t); t += 0 } t >= a && index($0, pat) { print t; exit }' "$OUT/$1.log"; }
# near WHAT GOT WANTED SLACK
near() { [ -n "$2" ] && [ "$2" -ge $(($3 - $4)) ] && [ "$2" -le $(($3 + $4)) ] || fail "$1 at ${2:-never} ms, wanted $3 (within $4)"; }
# frame FLAGS STEP...: frame 19, each step "TENTHS WHAT VALUE"
frame() {
  python3 - "$@" <<'PY'
import sys
flags = int(sys.argv[1]); body = bytes([flags])
for st in sys.argv[2:]:
    d, what, v = (int(x) for x in st.split())
    body += bytes([d, what << 5 | v])
print((bytes([0x19]) + len(body).to_bytes(3, "big") + body).hex())
PY
}

echo "== 2. by itself"
F=$(frame 0 "0 2 2" "10 0 1" "10 5 8" "10 2 0" "10 6 6" "80 7 0")
run alone 110 --ears-from 2 2 2 --frames 5 5 "$F"
grep -q 'p3.jsp.*&cp=3F' "$OUT/alone.warren" || fail "alone: the poll does not say cp=3F"
S=$(first alone 'uart: chor: start, 6 steps' 0); [ -n "$S" ] || fail "alone: the choreography did not start"
near "alone: the middle LED green" "$(first alone '] leds: ........#.......' "$((S - 50))")" "$S" 100
near "alone: the top LED red beside it" "$(first alone '] leds: #.......#.......' "$S")" $((S + 1000)) 150
near "alone: the left ear asked" "$(first alone 'uart: ear 1 fwd' "$S")" $((S + 2000)) 150
near "alone: the middle LED out" "$(first alone '] leds: #...............' "$S")" $((S + 3000)) 150
grep -q 'uart: ear 1 done at 8 ' "$OUT/alone.log" || fail "alone: the left ear did not stop at 8"
grep -q 'uart: ear 0 done at 6 ' "$OUT/alone.log" || fail "alone: the right ear did not stop at 6"
E=$(first alone 'uart: chor: end' "$S"); near "alone: its end" "$E" $((S + 12000)) 300
near "alone: the base again" "$(first alone '] leds: ............##..' "$E")" $((E + 1000)) 300
# a poll answered while it played said the ears at 2 and 2 (frame 11): not taken
P=$(awk -v a="$S" -v b="$E" '/uart: poll [0-9]+ done/ { t = $0; sub(/^\[ */, "", t); t += 0; if(t > a + 1000 && t < b) n++ } END { print n + 0 }' "$OUT/alone.log")
[ "$P" -ge 1 ] || fail "alone: no poll was answered while it played"
B=$(awk -v a="$S" -v b="$E" '/uart: ear [01] done at 2 / { t = $0; sub(/^\[ */, "", t); t += 0; if(t > a && t < b) n++ } END { print n + 0 }' "$OUT/alone.log")
[ "$B" -eq 0 ] || fail "alone: an ear went back to the poll's place while it played"
[ -n "$(first alone 'uart: ear 0 done at 2 ' "$E")" ] && [ -n "$(first alone 'uart: ear 1 done at 2 ' "$E")" ] || fail "alone: the ears did not go back to the Terrier's places after it"
echo "   steps at 0, 1, 2 and 3 s to the tenth, the ears at 8 and 6, the end at $((E - S)) ms and the base a second later; $P poll(s) answered meanwhile left the ears alone, the next took them back"

echo "== 3. with a sound"
F=$(frame 1 "0 2 2" "20 0 4" "10 5 5" "30 2 0" "40 7 0")
run sound 75 --sound /t/tone.audi --frames 2 2 "$F"
W0=$(first sound 'uart: chor: waits for its sound' 0); C=$(first sound 'uart: sound: playing' 0); S=$(first sound 'uart: chor: start' 0)
D=$(first sound 'uart: oki: done' 0)
[ -n "$W0" ] && [ -n "$C" ] && [ -n "$S" ] && [ -n "$D" ] || { grep 'uart: chor\|uart: sound\|uart: oki' "$OUT/sound.log" | tail; fail "sound: not waited for, played and danced"; }
[ "$W0" -lt "$C" ] || fail "sound: it did not wait for the sound"
near "sound: its start, at the sound's" "$S" "$C" 50
near "sound: the top LED blue" "$(first sound '] leds: .#......#.......' "$S")" $((S + 2000)) 200
near "sound: the left ear asked" "$(first sound 'uart: ear 1 fwd' "$S")" $((S + 3000)) 200
near "sound: the middle LED out" "$(first sound '] leds: .#..............' "$S")" $((S + 6000)) 200
A=$(first sound 'uart: ear 1 done at 5 ' "$S"); [ -n "$A" ] && [ "$A" -lt "$D" ] || fail "sound: the left ear did not stop at 5 under the sound (${A:-never}, the sound ended at $D)"
E=$(first sound 'uart: chor: end' "$S"); near "sound: its end" "$E" $((S + 10000)) 300
[ "$E" -lt "$D" ] || fail "sound: it ended after its sound"
size=$(wc -c < "$OUT/t/tone.audi"); data=$((size - 16))
o=$(grep 'oki: fifo of .* ms from start to stop' "$OUT/sound.log" | tail -1)
lean=$(echo "$o" | sed -E 's/.* ([0-9]+) bytes left at the leanest refill.*/\1/')
echo "$o" | grep -q ": $data bytes in, 0 lost on a full fifo, empty 1 time(s)" && [ "$lean" -gt 0 ] \
  || { echo "$o"; fail "sound: the OKI was not fed the sound's $data bytes without a gap under the choreography"; }
msp=$(echo "$o" | sed -E 's/.* ([0-9]+) ms from start to stop.*/\1/'); want=$((data / 8))
[ "$msp" -ge $((want - 300)) ] && [ "$msp" -le $((want + 600)) ] || fail "sound: played in $msp ms, the sound lasts $want ms"
grep -q 'p3.jsp.*&sp=01' "$OUT/sound.warren" || fail "sound: the poll after it does not say it was played"
echo "   waited $((C - W0)) ms for its sound, started $((S - C)) ms after it; LEDs at 2 and 6 s, the left ear turning from 3 s and stopped at 5 $((D - A)) ms before the sound's end; the sound whole in $msp ms, $lean bytes left in the FIFO at the leanest refill"

echo "== 4. with a sound that never comes"
run nosound 45 --frames 2 2 "$F"
grep -q 'uart: chor: waits for its sound' "$OUT/nosound.log" || fail "nosound: the frame was not taken"
! grep -q 'uart: chor: start' "$OUT/nosound.log" || fail "nosound: it played without its sound"
[ "$(grep -c 'uart: leds: ordered' "$OUT/nosound.log")" -eq 0 ] || fail "nosound: LEDs ordered"
echo "   taken, never played"
echo "PASS v1-reborn-chor: a choreography's LEDs and ears in time by itself and under its sound, the sound whole, the polls' ear places not taken meanwhile; LINK=esp $E25 B, the card's build unchanged ($OUT)"
