#!/bin/sh
# The v1 emulator's proofs, on a machine with podman (the dev VM, never HAOS).
#
#   tools/v1-proof.sh                      boot: DHCP, DNS, the poll it sends
#   tools/v1-proof.sh --terrier ../terrier the Terrier's real p3.jsp answering:
#                                          program taken, ears, a hand, a long
#                                          press, two v1 in "amoureux"
#
# Run from firmware-arm/emulator. --terrier is a checkout of the (private)
# Terrier; its tools/v1_warren.py serves the shipped handler on SQLite.
#
# V1_FW=1.4b runs Lazare's firmware (../v1-icsp/dumps/violet-v1-1.4b.hex) on
# its AT45DB081B instead of Newbaztag's 2.0b: the same proofs, on the other
# firmware a real v1 runs (2026-11-24).
set -eu
cd "$(dirname "$0")/.."
TERRIER=
[ "${1:-}" = --terrier ] && TERRIER=$(cd "$2" && pwd)
OUT=$(mktemp -d)
PORT=${V1_PORT:-28080}
fail() { echo "FAIL: $*"; exit 1; }

podman build -q -t nabaztag-v1 -f v1/Containerfile .. >/dev/null
FW=
if [ "${V1_FW:-}" = 1.4b ]; then
  FW="-v $(cd ../v1-icsp/dumps && pwd):/d:ro,z"   # z, shared: two v1 at once read it
  FWARGS="--hex /d/violet-v1-1.4b.hex --flash-chip 081"
fi
emu() { podman run --rm --network host $FW nabaztag-v1 --warren 127.0.0.1 --port80 $PORT ${FWARGS:-} "$@"; }

if [ -z "$TERRIER" ]; then
  python3 v1/capture.py $PORT > "$OUT/capture.log" 2>&1 &
  CAP=$!
  sleep 1
  emu --seconds 8 > "$OUT/emu.log" 2>&1
  kill $CAP
  cat "$OUT/emu.log"; cat "$OUT/capture.log"
  grep -q 'gw: DHCP acknowledge' "$OUT/emu.log" || fail "no DHCP"
  grep -q 'gw: DNS p.nabaztag.com' "$OUT/emu.log" || fail "no DNS for p.nabaztag.com"
  # 1.4b's poll has no ex= and says v=14: with V1_FW=1.4b this step looked
  # for 2.0b's and always failed (2026-12-16).
  POLL="GET /vl/FR/p3.jsp?sn=0019DB00BEEF&ex=000000000000&v=20&st=00&tc=00000000 HTTP/1.0"
  [ "${V1_FW:-}" != 1.4b ] || POLL="GET /vl/FR/p3.jsp?sn=0019DB00BEEF&v=14&st=00&tc=00000000 HTTP/1.0"
  grep -q "$POLL" "$OUT/capture.log" || fail "not the poll"
  echo "PROOF boot: Violet's firmware joins, gets an address, polls p3.jsp ($OUT)"
  exit 0
fi

warren() {
  podman run -d --rm --network host -v "$TERRIER":/t:ro,Z -w /t docker.io/library/python:3.13-slim \
    sh -c "pip install -q -r requirements.txt >/dev/null 2>&1; python3 tools/v1_warren.py --port $PORT $*"
}

# V1_ONLY=homing runs step 3 alone (the witness: a Terrier before homing).
if [ "${V1_ONLY:-}" != homing ]; then
# 1. One v1: program, ears 5/10 then 2/3, a hand on the right ear at 80 s,
#    the head button held 3 s at 110 s.
W=$(warren --ears 5 10 --ears 2 3 --after 2)
sleep 25
emu --seconds 140 --hand 0 4 80 --press 110 3 > "$OUT/one.log" 2>&1
sleep 2; podman logs "$W" > "$OUT/one-warren.log" 2>&1; podman rm -f "$W" >/dev/null
grep -E 'ear [01]:|button' "$OUT/one.log"; grep -E 'poll|event|queued' "$OUT/one-warren.log"
grep -q 'st=01&tc=[0-9A-F]\{8\}$' "$OUT/one-warren.log" || fail "the program was not taken"
[ "$(grep -c 'motor stopped' "$OUT/one.log")" -ge 5 ] || fail "an ear did not stop"
grep -q 'sd=8603' "$OUT/one-warren.log" || fail "no hand report 8603"
grep -q '"event": "long_press"' "$OUT/one-warren.log" || fail "no long press"

# 2. Two v1 of one owner in "amoureux": a hand on A, B follows.
W=$(warren --amoureux --after 99)
sleep 25
emu --seconds 120 --mac 0019db00bef0 > "$OUT/b.log" 2>&1 &
EB=$!
emu --seconds 120 --mac 0019db00beef --hand 0 4 60 > "$OUT/a.log" 2>&1
wait $EB
sleep 2; podman logs "$W" > "$OUT/pair-warren.log" 2>&1; podman rm -f "$W" >/dev/null
grep -E 'amoureux|sd=' "$OUT/pair-warren.log"; grep -E 'ear 0:' "$OUT/b.log"
grep -q 'amoureux: 0019db00beef ears -> 0019db00bef0' "$OUT/pair-warren.log" || fail "B not told"
# B's ear: 4 holes from where it starts, slot 3 without homing, slot 2 with.
grep -q "ear 0: motor stopped, slot $([ "${V1_HOMING:-1}" = 1 ] && echo 6 || echo 7)" "$OUT/b.log" \
  || fail "B's ear did not follow"
fi
# 3. Homing at boot (2026-12-15): from two different power-on positions the
#    ears end on the same slot, two holes after the gap (target 0, Violet's
#    EARS_OFFZERO); a stalled ear is given up and the other still homes.
#    V1_HOMING=0 skips it, for a Terrier from before homing (the witness).
if [ "${V1_HOMING:-1}" = 1 ]; then
  for at in "3 3" "11 6" "16 9"; do
    W=$(warren --after 99)
    sleep 25
    # shellcheck disable=SC2086
    emu --seconds 50 --ears-at $at > "$OUT/home-${at% *}.log" 2>&1
    podman rm -f "$W" >/dev/null
    echo "start $at:"; grep -E 'ear [01]: motor' "$OUT/home-${at% *}.log"
    for e in 0 1; do
      grep 'ear '$e': motor stopped' "$OUT/home-${at% *}.log" | tail -1 | grep -q 'slot 2,' \
        || fail "ear $e from $at did not home to slot 2"
    done
  done
  W=$(warren --after 99)
  sleep 25
  emu --seconds 50 --ears-at 11 6 --stall 1 > "$OUT/home-stall.log" 2>&1
  podman rm -f "$W" >/dev/null
  grep -E 'ear [01]: motor' "$OUT/home-stall.log"
  grep 'ear 0: motor stopped' "$OUT/home-stall.log" | tail -1 | grep -q 'slot 2,' || fail "ear 0 did not home beside a stalled ear"
  grep -q 'ear 1: motor stopped' "$OUT/home-stall.log" || fail "the stalled ear was never given up"
  echo "PROOF homing: ears home to the same slot from anywhere, a stalled ear is given up"
fi
[ "${V1_ONLY:-}" = homing ] || echo "PROOF terrier: program taken, ears stop, hand and long press reported, amoureux follow ($OUT)"
