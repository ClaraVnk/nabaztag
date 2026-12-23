#!/bin/sh
# The adoption key's colours on a v1's five LEDs (v1-esp32/REBORN.md, 2):
# the bridge says the key's state and its 15 bits of colours in its 'S'
# answer (LINK_VERSION 3), and the PIC shows them while the key waits for
# its owner. In the emulator: the native firmware built LINK=esp, the
# bridge the emulator's model (v1/esp.c) around the bridge's own link.c,
# its key a schedule (--esp-kx-at SECONDS STATE COLOURS). What the LEDs
# should show is worked out here from the colours, not read from the
# firmware: the on/off word and the dot correction the TLC5922 latched.
#   1. build: LINK=esp for both PICs, and the card's build, which must not
#      grow (it has no room left);
#   2. the witness: no key, the LEDs as before (the breath);
#   3. an older bridge (nine bytes in 'S'): as before;
#   4. pending with 0 7 3 1 2: red, orange, yellow, green, blue; orange's
#      green at half by its dot correction; no breath meanwhile, the polls
#      go on; confirmed at 40 s: the network's LEDs and the breath again;
#   5. pending with 4 5 6 0 7, refused at 30 s (dark), a new exchange at
#      45 s with 1 2 3 4 5: the new colours;
#   6. the same as 4 on a bad line (an answer lost, one corrupted).
# PASS or FAIL.
#
#   tools/v1-reborn-colours-proof.sh  from firmware-arm/emulator, on a machine with podman
#
# V1_PORT overrides the warren's port (28199).
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28199}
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
podman build -q -t nabaztag-v1-native -f v1/Containerfile .. >/dev/null
cp tools/v1_native_warren.py "$OUT/t/"
WNAME="v1colours-$PORT"
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT

run() {
  name=$1; secs=$2; shift 2
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
  podman run -d --rm --log-driver k8s-file --network host --name "$WNAME" -v "$OUT/t":/t:ro,z \
    docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" >/dev/null
  sleep 2
  rm -f "$OUT/esp/sf.bin"
  podman run --rm --log-driver none --network host -v "$OUT/esp":/img:z nabaztag-v1-native \
    --hex /img/full.hex --pic 6525 --flash-chip 081 --flash /img/sf.bin --warren 127.0.0.1 --port80 "$PORT" \
    --seconds "$secs" --slider 1 --esp "$@" > "$OUT/$name.log" 2>&1 || true
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
}
# The TLC5922's 16 outputs for five colours, as the emulator logs them
# (OUT15 first; a LED is red, blue, green; OUT0 is not wired), and their
# dot correction: 7f everywhere but an orange LED's green, 40.
want() {
  python3 -c '
import sys
rgb = ["100", "010", "001", "110", "011", "101", "111", "110"]      # the page: red green blue yellow cyan magenta white orange
on, dc = "", []
for c in sys.argv[1]:
    r, g, b = rgb[int(c)]
    on += "".join("#" if x == "1" else "." for x in (r, b, g))
    dc += ["7f", "7f", "40" if c == "7" else "7f"]
print(on + "." if sys.argv[2] == "on" else " ".join(dc + ["7f"]))' "$1" "$2"
}
ms() { sed -E 's/^\[ *([0-9]+) ms\].*/\1/'; }
# the last line matching $2 logged in [$3, $4) ms of run $1, without its time
last() { awk -v a="$3" -v b="$4" -v pat="$2" '{ t = $0; sub(/^\[ */, "", t); t += 0 } t >= a && t < b && $0 ~ pat { l = $0 } END { sub(/^\[[^]]*\] /, "", l); print l }' "$OUT/$1.log"; }
count() { awk -v a="$3" -v b="$4" -v pat="$2" '{ t = $0; sub(/^\[ */, "", t); t += 0 } t >= a && t < b && $0 ~ pat { n++ } END { print n + 0 }' "$OUT/$1.log"; }
# run, from, to, colours: the LEDs show them at the end of that stretch, and nothing breathed in it after they came
shows() {
  W=$(want "$4" on); D=$(want "$4" dc)
  [ "$(last "$1" '\\] leds: [#.]' "$2" "$3")" = "leds: $W" ] \
    || { grep 'leds\|esp:' "$OUT/$1.log" | tail -30; fail "$1: the LEDs are '$(last "$1" '\\] leds: [#.]' "$2" "$3")', wanted $W for $4"; }
  [ "$(last "$1" 'leds dc:' "$2" "$3")" = "leds dc: $D" ] \
    || { grep 'leds dc' "$OUT/$1.log" | tail -5; fail "$1: the dot correction is '$(last "$1" 'leds dc:' "$2" "$3")', wanted $D"; }
  echo "   $4: leds $W, dc $D"
}

echo "== 2. the witness: no key"
run plain 45
grep -q 'leds: key' "$OUT/plain.log" && fail "plain: colours with no key"
B=$(count plain 'leds dc:' 20000 45000)
[ "$B" -ge 50 ] || fail "plain: the bottom LED does not breathe ($B dot corrections in 25 s)"
[ "$(count plain 'uart: poll [0-9]* done' 0 45000)" -ge 3 ] || fail "plain: the polls were not answered"
echo "   no colours; the bottom LED breathes ($B dot corrections in 25 s)"

echo "== 3. an older bridge (LINK_VERSION 2, nine bytes), told to show colours it cannot say"
run old 45 --esp-old-s --esp-kx-at 0 1 07312
grep -q 'leds: key' "$OUT/old.log" && fail "old: colours from a bridge that says none"
[ "$(count old 'leds dc:' 20000 45000)" -ge 50 ] || fail "old: the bottom LED does not breathe"
[ "$(count old 'uart: poll [0-9]* done' 0 45000)" -ge 3 ] || fail "old: the polls were not answered"
echo "   as the witness"

echo "== 4. pending, then confirmed at 40 s"
run pending 60 --esp-kx-at 0 1 07312 --esp-kx-at 40 2 07312
K=$(grep -m1 'uart: leds: key' "$OUT/pending.log" | ms)
[ -n "$K" ] || { grep 'uart:\|esp:' "$OUT/pending.log" | tail -20; fail "pending: the PIC never showed the colours"; }
shows pending "$K" 40000 07312
[ "$(count pending 'leds dc:' $((K + 500)) 40000)" -eq 0 ] || fail "pending: the breath went on under the colours"
P=$(count pending 'uart: poll [0-9]* done' "$K" 40000)
[ "$P" -ge 2 ] || fail "pending: the polls stopped ($P)"
O=$(grep 'uart: leds: key off' "$OUT/pending.log" | ms | head -1)
[ -n "$O" ] && [ "$O" -ge 40000 ] && [ "$O" -le 46000 ] || fail "pending: the colours did not go within 6 s of the confirmation (${O:-never})"
[ "$(last pending '\\] leds: [#.]' "$O" 60000)" = "leds: ............##.." ] \
  || fail "pending: after the confirmation the LEDs are '$(last pending '\\] leds: [#.]' "$O" 60000)', not the bottom one in violet"
[ "$(count pending 'leds dc:' $((O + 1000)) 60000)" -ge 20 ] || fail "pending: the breath did not come back"
echo "   shown from $K ms, $P polls answered meanwhile, no breath; confirmed at 40 s, gone at $O ms, the breath back"

echo "== 5. pending, refused at 30 s, a new exchange at 45 s"
run refused 60 --esp-kx-at 0 1 45607 --esp-kx-at 30 3 45607 --esp-kx-at 45 1 12345
K=$(grep -m1 'uart: leds: key' "$OUT/refused.log" | ms)
[ -n "$K" ] || fail "refused: the PIC never showed the colours"
shows refused "$K" 30000 45607
O=$(grep 'uart: leds: key off' "$OUT/refused.log" | ms | head -1)
[ -n "$O" ] && [ "$O" -ge 30000 ] && [ "$O" -le 36000 ] || fail "refused: the colours stayed after the refusal (${O:-never})"
N=$(grep 'uart: leds: key [0-9A-Fa-f]' "$OUT/refused.log" | ms | awk '$1 >= 45000' | head -1)
[ -n "$N" ] && [ "$N" -le 51000 ] || fail "refused: the new colours did not come within 6 s (${N:-never})"
shows refused "$N" 60000 12345
echo "   gone at $O ms, the new ones at $N ms"

echo "== 6. pending on a bad line"
run bad 60 --esp-kx-at 0 1 07312 --esp-kx-at 40 2 07312 --esp-lose 40 --esp-corrupt 41 --esp-garble 60
grep 'esp: answer .* lost\|esp: answer .* flipped\|esp: a bit' "$OUT/bad.log" | sed -E 's/^\[ *[0-9]+ ms\] /   /'
K=$(grep -m1 'uart: leds: key' "$OUT/bad.log" | ms)
[ -n "$K" ] || fail "bad: the PIC never showed the colours"
shows bad "$K" 40000 07312
O=$(grep 'uart: leds: key off' "$OUT/bad.log" | ms | head -1)
[ -n "$O" ] && [ "$O" -le 46000 ] || fail "bad: the colours did not go after the confirmation (${O:-never})"
echo "PASS v1-reborn-colours: the key's five colours on the LEDs while it is pending (orange by dot correction), the network's LEDs and the breath before and after; an older bridge and the card's build unchanged; LINK=esp $E25 B ($OUT)"
