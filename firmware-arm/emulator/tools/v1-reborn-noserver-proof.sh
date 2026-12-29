#!/bin/sh
# A v1 Reborn says "no server" as a Naboot rabbit does (boot_noserver;
# v1-native/src/app/main.c): the bridge says the Wi-Fi is up and no poll
# was answered for two minutes, so the nose and the belly's three LEDs
# blink violet and the base breathes green, until a poll is answered. A
# Wi-Fi that is down keeps its own look, and a rabbit asleep stays dark.
# In the emulator: the native firmware built LINK=esp, the bridge's model
# (v1/esp.c), its server gone with --esp-server-down AT SECONDS. The LEDs
# are read off the TLC5922's 16 outputs as the emulator logs them (OUT15
# first; a LED is red, blue, green; top, the belly's three, the base).
#   1. build: LINK=esp for both PICs; the card's build must not grow;
#   2. the witness: a server that answers, 150 s: never;
#   3. no server from the start: "no server" 120 s after the Wi-Fi came
#      up, then lit and dark by turns, half a second each, and the base's
#      dot correction moving (the breath); the server back at 200 s: the
#      base alone, in violet, breathing, at the first answered poll;
#   4. a server that stops answering at 60 s: 120 s after the last answer;
#   5. the Wi-Fi lost for good at 30 s: never, the base in blue;
#   6. asleep, then no server: never.
# PASS or FAIL.
#
#   tools/v1-reborn-noserver-proof.sh  from firmware-arm/emulator, on a machine with podman
#
# V1_PORT overrides the warren's port (28196).
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28196}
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
E27=$(build DEV=18f6627 LINK=esp)
E25=$(build LINK=esp)
cp "$NATIVE/out/18f6525/full.hex" "$OUT/esp/"
echo "   application: LINK=esp $E25 B (18f6525), $E27 B (18f6627), of 40960; the card's $CARD B, unchanged"
podman build -q -t nabaztag-v1-native -f v1/Containerfile .. >/dev/null 2>&1
cp tools/v1_native_warren.py "$OUT/t/"
WNAME="v1noserver-$PORT"
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT

# run NAME SECONDS "WARREN OPTIONS" EMULATOR OPTIONS...
run() {
  name=$1; secs=$2; wopt=$3; shift 3
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
  # shellcheck disable=SC2086
  podman run -d --log-driver k8s-file --network host --name "$WNAME" -v "$OUT/t":/t:ro,z \
    docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" $wopt >/dev/null
  sleep 2
  rm -f "$OUT/esp/sf.bin"
  podman run --rm --log-driver none --network host -v "$OUT/esp":/img:z nabaztag-v1-native \
    --hex /img/full.hex --pic 6525 --flash-chip 081 --flash /img/sf.bin --warren 127.0.0.1 --port80 "$PORT" \
    --seconds "$secs" --slider 1 --esp "$@" > "$OUT/$name.log" 2>&1 || true
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
}
ON='##.##.##.##...#.'       # nose and belly violet, the base green
OFF='..............#.'      # the base green alone
REST='............##..'     # the base violet: at rest on the Terrier
BLUE='.............#..'     # the base blue: no Wi-Fi
ms() { sed -E 's/^\[ *([0-9]+) ms\].*/\1/'; }
at() { grep -m1 "$2" "$OUT/$1.log" | ms; }
last() { awk -v a="$3" -v b="$4" -v pat="$2" '{ t = $0; sub(/^\[ */, "", t); t += 0 } t >= a && t < b && $0 ~ pat { l = $0 } END { sub(/^\[[^]]*\] /, "", l); print l }' "$OUT/$1.log"; }
count() { awk -v a="$3" -v b="$4" -v pat="$2" '{ t = $0; sub(/^\[ */, "", t); t += 0 } t >= a && t < b && index($0, pat) { n++ } END { print n + 0 }' "$OUT/$1.log"; }
never() { grep -q 'uart: leds: no server' "$OUT/$1.log" && { grep 'no server' "$OUT/$1.log" | head -2; fail "$1: \"no server\" shown"; }; return 0; }

echo "== 2. the witness: a server that answers"
run up 150 ""
never up
[ "$(last up '\\] leds: [#.]' 0 150000)" = "leds: $REST" ] || fail "up: the LEDs are '$(last up '\\] leds: [#.]' 0 150000)'"
echo "   never; the base in violet, $(count up 'uart: poll' 0 150000) polls answered"

echo "== 3. no server from the start, back at 200 s"
run none 260 "" --esp-server-down 0 200
W=$(at none 'uart: esp: up'); N=$(at none 'uart: leds: no server')
[ -n "$N" ] && [ $((N - W)) -ge 119000 ] && [ $((N - W)) -le 123000 ] \
  || { grep 'uart: leds\|uart: esp' "$OUT/none.log" | head; fail "none: \"no server\" at ${N:-never} ms, the Wi-Fi up at $W ms"; }
A=$(count none "leds: $ON" "$N" 200000); B=$(count none "leds: $OFF" "$N" 200000); S=$(( (200000 - N) / 1000 ))
[ "$A" -ge $((S - 6)) ] && [ "$A" -le $((S + 6)) ] && [ $((A - B)) -ge -1 ] && [ $((A - B)) -le 1 ] \
  || fail "none: $A times lit and $B times dark in $S s: not a blink every second"
O=$(awk -v a="$N" '{ t = $0; sub(/^\[ */, "", t); t += 0 } t >= a && t < 200000 && /\] leds: [#.]/ && !/'"$ON"'|'"$OFF"'/ { n++ } END { print n + 0 }' "$OUT/none.log")
[ "$O" -eq 0 ] || fail "none: $O other LED patterns while there was no server"
D=$(count none 'leds dc:' "$N" 200000)
[ "$D" -ge $((S * 10)) ] || fail "none: the base does not breathe ($D dot corrections in $S s)"
grep 'leds dc:' "$OUT/none.log" | awk -v a="$N" '{ t = $0; sub(/^\[ */, "", t); t += 0 } t >= a && t < 200000' | grep -vq ' 7f 7f 7f 7f 7f 7f 7f 7f 7f 7f 7f 7f [0-9a-f][0-9a-f] [0-9a-f][0-9a-f] [0-9a-f][0-9a-f] 7f$' \
  && fail "none: the breath's dot correction touched another LED than the base"
P=$(awk '{ t = $0; sub(/^\[ */, "", t); t += 0 } t >= 200000 && /uart: poll [0-9]* done/ { print t; exit }' "$OUT/none.log")
[ -n "$P" ] || fail "none: no poll answered after the server came back"
[ "$(last none '\\] leds: [#.]' "$P" 260000)" = "leds: $REST" ] && [ "$(count none "leds: $ON" $((P + 600)) 260000)" -eq 0 ] \
  || fail "none: after the server came back the LEDs are '$(last none '\\] leds: [#.]' "$P" 260000)'"
[ "$(count none 'leds dc:' $((P + 1000)) 260000)" -ge 100 ] || fail "none: the violet breath did not come back"
echo "   Wi-Fi up at $W ms, \"no server\" at $N ms; $A times nose and belly violet, $B dark, the base green breathing ($D dot corrections in $S s); a poll answered at $P ms: the base violet again"

echo "== 4. a server that stops answering at 60 s"
run stop 220 "" --esp-server-down 60 0
L=$(awk '/uart: poll [0-9]* done/ { t = $0; sub(/^\[ */, "", t); l = t + 0 } END { print l }' "$OUT/stop.log"); N=$(at stop 'uart: leds: no server')
[ -n "$N" ] && [ $((N - L)) -ge 119000 ] && [ $((N - L)) -le 123000 ] || fail "stop: \"no server\" at ${N:-never} ms, the last answer at $L ms"
[ "$(count stop "leds: $ON" "$N" 220000)" -ge 10 ] || fail "stop: no blink"
echo "   last answer at $L ms, \"no server\" at $N ms"

echo "== 5. the Wi-Fi lost for good at 30 s"
run wifi 220 "" --esp-wifi-down 30 0
never wifi
[ "$(last wifi '\\] leds: [#.]' 0 220000)" = "leds: $BLUE" ] || fail "wifi: the LEDs are '$(last wifi '\\] leds: [#.]' 0 220000)', not the base in blue"
echo "   never; the base in blue"

echo "== 6. asleep, then no server"
run asleep 220 "--asleep-polls 1 99" --esp-server-down 40 0
never asleep
grep -q 'uart: frame 14' "$OUT/asleep.log" || fail "asleep: the rabbit was never told to sleep"
echo "   never"
echo "PASS v1-reborn-noserver: nose and belly blink violet and the base breathes green two minutes after the last answer with the Wi-Fi up, gone at the first answered poll; never with the Wi-Fi down or asleep; LINK=esp $E25 B, the card's build unchanged ($OUT)"
