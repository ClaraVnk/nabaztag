#!/bin/sh
# The Terrier rings a v1 through its Wi-Fi bridge (v1-esp32/main/push.c:
# an MQTT session beside the PIC's polls; Clara, 2026-12-21: "passer du
# polling au MQTT"), in the emulator. The bridge is the emulator's model
# (v1/esp.c) around the bridge's own protocol file (link.c); its session
# is modelled by --esp-ring-at: up with the Wi-Fi, one ring at that time.
#   1. the bridge build of the native firmware (make LINK=esp);
#   2. the witness: no session, the firmware polls every 10 s as before;
#   3. a session and a ring at 40 s: before it the polls are three times
#      rarer (every 30 s); the ring makes a poll start within a second;
#   4. the same with a bad line (an answer lost, one corrupted, during the
#      session): the ring still brings its poll.
# PASS or FAIL.
#
#   tools/v1-ring-proof.sh  from firmware-arm/emulator, on a machine with podman
#
# V1_PORT overrides the warren's port (28198).
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28198}
OUT=$(mktemp -d)
NATIVE=$(cd ../v1-native && pwd)
fail() { echo "FAIL: $*"; exit 1; }

echo "== 1. build: the bridge's"
podman build -q -t v1native-toolchain -f "$NATIVE/Containerfile" "$NATIVE" >/dev/null
mkdir -p "$OUT/esp" "$OUT/t"
podman run --rm -v "$NATIVE":/src:z -w /src v1native-toolchain sh -c 'make clean >/dev/null && make LINK=esp' \
  > "$OUT/build-esp.log" 2>&1 || { cat "$OUT/build-esp.log"; fail "the bridge build does not build"; }
cp "$NATIVE/out/18f6525/full.hex" "$OUT/esp/"
sed -n '/^app-30:$/,$p' "$OUT/build-esp.log" | grep -E '^(flash|ram) ' | sed 's/^/   /'
podman build -q -t nabaztag-v1-native -f v1/Containerfile .. >/dev/null
cp tools/v1_native_warren.py "$OUT/t/"
WNAME="v1ring-$PORT"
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
# the times (ms) the PIC opened a poll
opens() { grep 'uart: http: connect' "$OUT/$1.log" | sed -E 's/^\[ *([0-9]+) ms\].*/\1/'; }
between() { opens "$1" | awk -v a="$2" -v b="$3" '$1 >= a && $1 < b { n++ } END { print n + 0 }'; }

echo "== 2. the witness: no session"
run plain 75
N=$(between plain 0 75000)
grep -q 'esp: rung' "$OUT/plain.log" && fail "plain: a ring with no session"
echo "   $N polls opened in 75 s"
[ "$N" -ge 6 ] || { grep 'uart:' "$OUT/plain.log" | tail; fail "plain: fewer than 6 polls in 75 s"; }

echo "== 3. a session, a ring at 40 s"
run ring 75 --esp-ring-at 40
grep -q "esp: the Terrier's session is up" "$OUT/ring.log" || fail "ring: the session never came up"
grep -q 'uart: esp: rung' "$OUT/ring.log" || { grep 'uart:\|esp:' "$OUT/ring.log" | tail -20; fail "ring: the PIC never saw the ring"; }
R=$(grep -m1 'esp: the Terrier rings' "$OUT/ring.log" | sed -E 's/^\[ *([0-9]+) ms\].*/\1/')
P=$(opens ring | awk -v r="$R" '$1 >= r { print; exit }')
B=$(between ring 10000 40000)
echo "   rung at $R ms, the poll opened at $P ms ($((P - R)) ms later); $B polls between 10 and 40 s (3 without one)"
[ $((P - R)) -le 1000 ] || fail "ring: the poll came $((P - R)) ms after the ring"
[ "$B" -le 2 ] || fail "ring: the polls were not rarer with the session up"
[ "$(grep -c 'uart: poll [0-9]* done' "$OUT/ring.log")" -ge 2 ] || fail "ring: the polls were not answered"

echo "== 4. a bad line around the ring"
run bad 60 --esp-ring-at 40 --esp-lose 160 --esp-corrupt 161
grep 'esp: answer .* lost\|esp: answer .* flipped' "$OUT/bad.log" | sed -E 's/^\[ *[0-9]+ ms\] /   /'
R=$(grep -m1 'esp: the Terrier rings' "$OUT/bad.log" | sed -E 's/^\[ *([0-9]+) ms\].*/\1/')
P=$(opens bad | awk -v r="$R" '$1 >= r { print; exit }')
[ -n "$P" ] && [ $((P - R)) -le 2000 ] || { grep 'uart:\|esp:' "$OUT/bad.log" | tail -20; fail "bad: no poll after the ring"; }
echo "   rung at $R ms, the poll opened at $P ms"
echo "PASS v1-ring: a poll $((P - R)) ms after the Terrier's ring, polls three times rarer with the session up, unchanged without ($OUT)"
