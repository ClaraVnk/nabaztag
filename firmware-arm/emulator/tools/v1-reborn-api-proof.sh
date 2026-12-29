#!/bin/sh
# What the Terrier's API asks of a v1 Reborn beyond sounds and ears
# (v1-native, LINK=esp; the Terrier's v1native.answer):
#   - the nose (frame 17): the top LED flashing violet over the breath,
#     once every two seconds (1) or twice (2), as a tag's nose says
#     "something waits"; 0 stops it;
#   - the volume (frame 18): the OKI's attenuation (register 63) for the
#     sounds, where a v1 only had its three-position switch; the switch on
#     silent still silences;
#   - the five LEDs for some seconds (frame 12, which the weather uses):
#     the frame the Terrier's /leds makes for top red, right green, middle
#     blue, left white, the base dark, 20 s.
# The poll says what the build takes (cp= bits 02 and 04).
# In the emulator: the native firmware built LINK=esp, the bridge's model,
# the frames given by the warren (--frames FROM TO HEX). PASS or FAIL.
#
#   tools/v1-reborn-api-proof.sh  from firmware-arm/emulator, on a machine with podman
#
# V1_PORT overrides the warren's port (28193). About six minutes.
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28193}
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
python3 tools/violet-vasm/v1-audi.py 16000 1.5 "$OUT/t/tone.audi" >/dev/null
WNAME="v1api-$PORT"
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT

# run NAME SECONDS SLIDER WARREN OPTIONS...
run() {
  name=$1; secs=$2; slider=$3; shift 3
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
  podman run -d --log-driver k8s-file --network host --name "$WNAME" -v "$OUT/t":/t:ro,z \
    docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" "$@" >/dev/null
  sleep 2
  rm -f "$OUT/esp/sf.bin"
  podman run --rm --log-driver none --network host -v "$OUT/esp":/img:z nabaztag-v1-native \
    --hex /img/full.hex --pic 6525 --flash-chip 081 --flash /img/sf.bin --warren 127.0.0.1 --port80 "$PORT" \
    --seconds "$secs" --slider "$slider" --trace-oki --oki-fifo 256 --esp > "$OUT/$name.log" 2>&1 || true
  podman logs "$WNAME" > "$OUT/$name.warren" 2>&1 || true
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
}
ms() { sed -E 's/^\[ *([0-9]+) ms\].*/\1/'; }
poll_at() { grep "uart: poll $2 done" "$OUT/$1.log" | ms; }
count() { awk -v a="$3" -v b="$4" -v pat="$2" '{ t = $0; sub(/^\[ */, "", t); t += 0 } t >= a && t < b && index($0, pat) { n++ } END { print n + 0 }' "$OUT/$1.log"; }
NOSE='leds: ##..........##..'       # the nose violet over the base at rest
REST='leds: ............##..'

echo "== 2. the nose"
run nose 110 1 --frames 2 4 17000001"01" --frames 5 7 17000001"02" --frames 8 99 17000001"00"
grep -q 'p3.jsp.*&cp=[0-9A-F][67EF]' "$OUT/nose.warren" || fail "nose: the poll does not say it takes the nose and the volume (cp= bits 02, 04)"
P2=$(poll_at nose 2); P5=$(poll_at nose 5); P8=$(poll_at nose 8); P10=$(poll_at nose 10)
[ -n "$P2" ] && [ -n "$P5" ] && [ -n "$P8" ] && [ -n "$P10" ] || fail "nose: not ten polls answered"
B=$(count nose "$NOSE" 0 "$P2"); A=$(count nose "$NOSE" "$P2" "$P5"); D=$(count nose "$NOSE" "$P5" "$P8"); Z=$(count nose "$NOSE" $((P8 + 2100)) "$P10")
S1=$(( (P5 - P2) / 1000 )); S2=$(( (P8 - P5) / 1000 ))
[ "$B" -eq 0 ] || fail "nose: $B flashes before any was asked"
[ "$A" -ge $((S1 / 2 - 2)) ] && [ "$A" -le $((S1 / 2 + 2)) ] || fail "nose: $A flashes in $S1 s of mode 1, not one every two seconds"
[ "$D" -ge $((S2 - 3)) ] && [ "$D" -le $((S2 + 3)) ] || fail "nose: $D flashes in $S2 s of mode 2, not two every two seconds"
[ "$Z" -eq 0 ] || fail "nose: $Z flashes after it was stopped"
O=$(awk '/\] leds: [#.]/ && !/'"$NOSE"'|'"$REST"'/ { t = $0; sub(/^\[ */, "", t); if(t + 0 > 12000) n++ } END { print n + 0 }' "$OUT/nose.log")
[ "$O" -eq 0 ] || fail "nose: $O other LED patterns: the flash touched another LED"
[ "$(count nose 'leds dc:' "$P2" "$P8")" -ge 300 ] || fail "nose: the base stopped breathing under it"
echo "   none before; $A flashes in $S1 s (one every two seconds), $D in $S2 s (two), none after it was stopped; the base breathing under it, no other LED touched"

echo "== 3. the volume"
run plain 45 1 --sound /t/tone.audi
grep -q 'oki: reg 63 <- 03' "$OUT/plain.log" || { grep 'oki: reg 63' "$OUT/plain.log" | tail -3; fail "plain: the witness does not play at 03"; }
run vol 45 1 --sound /t/tone.audi --frames 1 99 18000001"0A"
grep -q 'oki: reg 63 <- 0A' "$OUT/vol.log" || { grep 'oki: reg 63' "$OUT/vol.log" | tail -3; fail "vol: register 63 is not what frame 18 said"; }
grep 'oki: reg 63' "$OUT/vol.log" | tail -1 | grep -q '<- 0A' || fail "vol: the last word on register 63 is not frame 18's"
grep -q 'p3.jsp.*&sp=01' "$OUT/vol.warren" || fail "vol: the sound was not played"
run quiet 45 0 --sound /t/tone.audi --frames 1 99 18000001"03"
grep -q 'uart: oki: silent' "$OUT/quiet.log" || fail "quiet: the switch on silent did not silence"
run unset 45 1 --sound /t/tone.audi --frames 1 99 18000001"FF"
grep 'oki: reg 63' "$OUT/unset.log" | tail -1 | grep -q '<- 03' || fail "unset: FF did not leave the switch's own level"
echo "   register 63 at 03 without it, at 0A with frame 18 0A, the switch's own again with FF; silent on the switch stays silent"

echo "== 4. the five LEDs, as the Terrier's /leds sends them"
run leds 60 1 --frames 3 3 12000006"0102040700"14
L=$(grep -m1 'uart: leds: ordered' "$OUT/leds.log" | ms)
[ -n "$L" ] || fail "leds: no order seen"
G=$(awk -v a="$((L - 200))" '{ t = $0; sub(/^\[ */, "", t); t += 0 } t >= a && /\] leds: [#.]/ { sub(/^\[[^]]*\] /, ""); print; exit }' "$OUT/leds.log")
[ "$G" = "leds: #....#.#.###...." ] || fail "leds: '$G', not top red, right green, middle blue, left white, the base dark"
E=$(awk -v a="$L" '{ t = $0; sub(/^\[ */, "", t); t += 0 } t > a + 1000 && /\] '"$REST"'/ { print t; exit }' "$OUT/leds.log")
[ -n "$E" ] && [ $((E - L)) -ge 19000 ] && [ $((E - L)) -le 22000 ] || fail "leds: back at rest after $((E - L)) ms, not 20 s"
echo "   $G for $((E - L)) ms, then the base again"
echo "PASS v1-reborn-api: the nose flashing once or twice every two seconds over the breath, the volume in the OKI's register 63 under the switch's silence, five LEDs for 20 s; LINK=esp $E25 B, the card's build unchanged ($OUT)"
