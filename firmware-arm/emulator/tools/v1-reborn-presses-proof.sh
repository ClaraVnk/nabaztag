#!/bin/sh
# The head button of a v1 Reborn (v1-native/src/app/input.c, LINK=esp):
#   - a press is told to the Terrier at once. With the Terrier's ring live
#     the polls are 30 s apart: a click, a double click (which wakes the
#     rabbit) or a long press waited up to that long;
#   - three presses in a row open the bridge's set-up access point, as a
#     Naboot rabbit's triple press opens its own. Until now only a start
#     with the button held did. The Terrier hears nothing of them.
# In the emulator: the native firmware built LINK=esp, the bridge's model
# (v1/esp.c) with its session up, the head button pressed by --press.
#   1. build: LINK=esp; the card's build must not grow;
#   2. the session up: a click at 45 s, a double click at 70 s, a long
#      press at 95 s: each in a poll opened within a second (sd=0003, 0001,
#      0004), each once;
#   3. three presses at 45 s: the bridge is asked for its access point,
#      no sd= is sent, the base goes blue (no Wi-Fi: it is on its page);
#   4. the same three presses without the session: the same.
#   5. the server set on the bridge's page (its 'N', --esp-server): the
#      one the PIC opens; without one, the configuration's.
# PASS or FAIL.
#
#   tools/v1-reborn-presses-proof.sh  from firmware-arm/emulator, on a machine with podman
#
# V1_PORT overrides the warren's port (28195).
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28195}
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
WNAME="v1presses-$PORT"
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT

run() {
  name=$1; secs=$2; shift 2
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
  podman run -d --log-driver k8s-file --network host --name "$WNAME" -v "$OUT/t":/t:ro,z \
    docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" >/dev/null
  sleep 2
  rm -f "$OUT/esp/sf.bin"
  podman run --rm --log-driver none --network host -v "$OUT/esp":/img:z nabaztag-v1-native \
    --hex /img/full.hex --pic 6525 --flash-chip 081 --flash /img/sf.bin --warren 127.0.0.1 --port80 "$PORT" \
    --seconds "$secs" --slider 1 --esp "$@" > "$OUT/$name.log" 2>&1 || true
  podman logs "$WNAME" > "$OUT/$name.warren" 2>&1 || true
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
}
ms() { sed -E 's/^\[ *([0-9]+) ms\].*/\1/'; }
# told NAME SD: ms between the report and the poll opened after it
told() {
  r=$(grep -m1 "uart: input: sd $2" "$OUT/$1.log" | ms)
  [ -n "$r" ] || { grep 'button\|input' "$OUT/$1.log" | tail -12; fail "$1: sd $2 was never reported"; }
  p=$(grep 'uart: http: connect' "$OUT/$1.log" | ms | awk -v r="$r" '$1 >= r { print; exit }')
  [ -n "$p" ] || fail "$1: no poll after sd $2"
  n=$(grep -c "REQUEST GET /vl/FR/p3.jsp.*&sd=$2&" "$OUT/$1.warren" || true)
  [ "$n" -eq 1 ] || fail "$1: sd=$2 reached the warren $n times, not once"
  echo $((p - r))
}

echo "== 2. the session up: a click, a double click, a long press"
run live 130 --esp-ring-at 125 --press 45 0.15 --press 70 0.1 --press 70.25 0.1 --press 95 2
grep -q "esp: the Terrier's session is up" "$OUT/live.log" || fail "live: the session never came up"
B=$(grep 'uart: http: connect' "$OUT/live.log" | ms | awk '$1 >= 10000 && $1 < 40000 { n++ } END { print n + 0 }')
[ "$B" -le 2 ] || fail "live: $B polls between 10 and 40 s: the polls are not rarer, the witness is void"
C=$(told live 0003); D=$(told live 0001); L=$(told live 0004)
for d in "$C" "$D" "$L"; do case $d in FAIL*) echo "$d"; exit 1;; esac; [ "$d" -le 1000 ] || fail "live: a press told $d ms later"; done
grep -q 'three presses' "$OUT/live.log" && fail "live: a click or a double click taken for three presses"
echo "   $B polls between 10 and 40 s (rarer: the session is up); a click told $C ms after it, a double click $D ms, a long press $L ms; each once at the warren"

three() {
  run "$1" 80 $2 --press 45 0.1 --press 45.25 0.1 --press 45.5 0.1
  grep -q 'uart: input: three presses' "$OUT/$1.log" || { grep 'button\|input' "$OUT/$1.log" | tail; fail "$1: three presses not seen"; }
  a=$(grep -m1 'esp: the set-up access point is asked for' "$OUT/$1.log" | ms)
  r=$(grep -m1 'uart: input: three presses' "$OUT/$1.log" | ms)
  [ -n "$a" ] && [ $((a - r)) -le 1500 ] || fail "$1: the bridge was not asked for its access point (${a:-never})"
  grep -q 'REQUEST GET /vl/FR/p3.jsp.*&sd=' "$OUT/$1.warren" && fail "$1: the three presses were told to the Terrier"
  l=$(awk -v a="$a" '{ t = $0; sub(/^\[ */, "", t); t += 0 } t >= a && /\] leds: [#.]/ { l = $0 } END { sub(/^\[[^]]*\] /, "", l); print l }' "$OUT/$1.log")
  [ "$l" = "leds: .............#.." ] || fail "$1: the LEDs after it are '$l', not the base in blue"
  echo "   three presses at $r ms, the bridge asked $((a - r)) ms later; nothing told to the Terrier; the base in blue"
}
echo "== 3. three presses, the session up"
three triple "--esp-ring-at 200"
echo "== 4. three presses, no session"
three plain ""
echo "== 5. the server set on the bridge's page"
run server 30 --esp-server other.example
grep -q 'uart: esp: server other.example' "$OUT/server.log" && grep -q 'uart: http: connect other.example' "$OUT/server.log" \
  || { grep 'uart: esp\|uart: http' "$OUT/server.log" | head; fail "server: the PIC does not open the page's server"; }
grep -q 'uart: http: connect p.nabaztag.com' "$OUT/plain.log" && ! grep -q 'uart: esp: server' "$OUT/plain.log" \
  || fail "server: without one set, the configuration's server is not kept"
echo "   other.example asked of the bridge ('N') and opened; without one, the configuration's"
echo "PASS v1-reborn-presses: a click, a double click and a long press told within a second with the Terrier's ring live; three presses open the bridge's access point; the page's server taken; LINK=esp $E25 B, the card's build unchanged ($OUT)"
