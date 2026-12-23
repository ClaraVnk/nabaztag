#!/bin/sh
# Changing a v1 Reborn's server (v1-native, LINK=esp): one place, the
# bridge's page, which asks the head button for it as Naboot does.
#   2. the server changed on the page while the rabbit runs: the bridge
#      restarts (its Wi-Fi is away a few seconds), the PIC sees it away,
#      asks the page's server again ('N') and opens the new one at its next
#      poll, without a restart of its own (before 2026-12-22 it kept the old
#      one until it was unplugged); the same when the bridge is back on its
#      Wi-Fi before the PIC asked anything, seen by its minutes up going
#      back;
#   3. frame 15 (a server and a network from whoever answers a poll) is not
#      taken behind the bridge: nothing written, the same server at the
#      next start. The card's build takes it: v1-native-proof.sh.
# In the emulator: the native firmware built LINK=esp, the bridge's model
# (--esp-server NAME, --esp-server-at SECONDS NAME, --esp-wifi-down AT
# SECONDS, --esp-restart-at SECONDS), the warren. PASS or FAIL.
#
#   tools/v1-reborn-server-proof.sh  from firmware-arm/emulator, on a machine with podman
#
# V1_PORT overrides the warren's port (28201). About five minutes.
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28201}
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
WNAME="v1server-$PORT"
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT

# run NAME SECONDS KEEP EMULATOR-OPTIONS -- WARREN-OPTIONS (KEEP 1: the serial flash of the run before)
run() {
  name=$1; secs=$2; keep=$3; shift 3
  eo=""
  while [ $# -gt 0 ] && [ "$1" != "--" ]; do eo="$eo $1"; shift; done
  [ $# -gt 0 ] && shift
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
  podman run -d --log-driver k8s-file --network host --name "$WNAME" -v "$OUT/t":/t:ro,z \
    docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" "$@" >/dev/null
  sleep 2
  [ "$keep" = 1 ] || rm -f "$OUT/esp/sf.bin"
  # shellcheck disable=SC2086
  podman run --rm --log-driver none --network host -v "$OUT/esp":/img:z nabaztag-v1-native \
    --hex /img/full.hex --pic 6525 --flash-chip 081 --flash /img/sf.bin --warren 127.0.0.1 --port80 "$PORT" \
    --seconds "$secs" --slider 1 --esp $eo > "$OUT/$name.log" 2>&1 || true
  podman logs "$WNAME" > "$OUT/$name.warren" 2>&1 || true
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
}
first() { awk -v a="$3" -v pat="$2" '{ t = $0; sub(/^\[ */, "", t); t += 0 } t >= a && index($0, pat) { print t; exit }' "$OUT/$1.log"; }
count() { awk -v a="$3" -v b="$4" -v pat="$2" '{ t = $0; sub(/^\[ */, "", t); t += 0 } t >= a && t < b && index($0, pat) { n++ } END { print n + 0 }' "$OUT/$1.log"; }

echo "== 2. the server changed on the page while the rabbit runs"
run moved 85 0 --esp-server first.example --esp-server-at 40 second.example --esp-wifi-down 42 6
A=$(first moved 'uart: esp: away' 40000); U=$(first moved 'uart: esp: up' 42000)
N=$(first moved 'uart: esp: server second.example' 42000); C=$(first moved 'uart: http: connect second.example' 42000)
[ "$(count moved 'uart: http: connect first.example' 0 42000)" -ge 3 ] || fail "moved: the first server was not polled before"
[ -n "$A" ] && [ -n "$U" ] && [ -n "$N" ] && [ -n "$C" ] || { grep 'uart: esp\|uart: http: connect' "$OUT/moved.log" | tail -8; fail "moved: the new server was not taken (away ${A:-never}, up ${U:-never}, asked ${N:-never}, opened ${C:-never})"; }
[ "$A" -le 48000 ] || fail "moved: the bridge away at 42 s seen at $A ms only"
[ "$C" -le $((U + 2000)) ] || fail "moved: the new server opened $((C - U)) ms after the bridge was back"
[ "$(count moved 'uart: http: connect first.example' "$U" 999999)" -eq 0 ] || fail "moved: the old server opened again after"
[ "$(grep -c 'p3.jsp.*st=00' "$OUT/moved.warren")" -eq 1 ] || fail "moved: the rabbit restarted"
P=$(count moved 'uart: http: connect second.example' "$U" 999999)
echo "   first.example polled; the bridge away at 42 s seen at $A ms, back at $U ms, second.example asked and opened $((C - U)) ms later ($P polls there), the rabbit never restarted"

# the same with a bridge back on its Wi-Fi before the PIC asked anything:
# its minutes up went back (--esp-restart-at), which the PIC reads in 'S'
run quick 100 0 --esp-server first.example --esp-server-at 70 second.example --esp-restart-at 70
R=$(first quick 'uart: esp: restarted' 70000); C=$(first quick 'uart: http: connect second.example' 70000)
[ -n "$R" ] && [ -n "$C" ] && [ "$C" -le 78000 ] || { grep 'uart: esp\|uart: http: connect' "$OUT/quick.log" | tail -6; fail "quick: a bridge restarted with its Wi-Fi back at once was not seen (restarted ${R:-never}, opened ${C:-never})"; }
! grep -q 'uart: esp: away' "$OUT/quick.log" || fail "quick: the witness saw the Wi-Fi away"
[ "$(grep -c 'p3.jsp.*st=00' "$OUT/quick.warren")" -eq 1 ] || fail "quick: the rabbit restarted"
echo "   a bridge restarted at 70 s with its Wi-Fi back at once: seen at $R ms by its minutes up, second.example opened at $C ms"

echo "== 3. frame 15 behind the bridge"
run f15 40 0 -- --config evil.example Elsewhere
grep -q 'uart: frame 15 len' "$OUT/f15.log" || fail "f15: the frame did not come"
! grep -q 'uart: config: set' "$OUT/f15.log" || fail "f15: the configuration was written"
H=$(grep -m1 'uart: http: connect ' "$OUT/f15.log" | sed 's/.*connect //')
run f15again 25 1 --
H2=$(grep -m1 'uart: http: connect ' "$OUT/f15again.log" | sed 's/.*connect //')
[ -n "$H" ] && [ "$H" = "$H2" ] || fail "f15: the server is '$H2' at the next start, was '$H'"
echo "   the frame came, nothing written; $H2 again at the next start"
echo "PASS v1-reborn-server: the page's server taken when the bridge comes back, without unplugging the rabbit; frame 15 not taken behind the bridge; LINK=esp $E25 B, the card's build unchanged ($OUT)"
