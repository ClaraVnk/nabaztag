#!/bin/sh
# Everyday use on the native v1 firmware (v1-native/ROADMAP.md section 2),
# on Lazare's board in the v1 emulator, each point against the firmware
# before it (V1_BASE, built here from git): the witness first, then the
# control that must fail.
#
#   0. witness: the firmware before moves its ears and polls, as its own
#      proof says (the harness sees a known-good run);
#   1. the ears' home: from four places at power-on, both ears end on the
#      same holes of the wheel (frame 11 says left 3, right 5: the wheel's
#      slots 5 and 7, the hole after the gap being place 15); eh= says so.
#      Before: where they end depends on where they started. With no
#      access point they look for it after 20 s and end upright;
#   2. an ear that never turns (--stall 0) is driven once and left alone;
#      the other one finds its home. Before: driven at every poll;
#   3. an ear whose motor restarts the rabbit (--ear-sag 0, Lazare's right
#      one): three restarts, each after a poll that says the start (st=00
#      and rc=), then left alone, and the rabbit polls;
#   4. the power cut twice in a row while an ear turns: that ear is not
#      lost. Before: left alone until the next ICSP write;
#   5. an ear order and a sound in the same answer: the sound waits for the
#      ears, the ears end where they were sent. Before: the ear turned on
#      under the sound, uncounted;
#   6. asleep (frame 14 in polls 2-5): the sound offered is not fetched
#      before the first answer without frame 14. Before: fetched at once;
#   7. a queue of three sounds: each starts within 3 s of the end of the
#      one before. Before: one every ten seconds;
#   8. st=00 on the first poll of a start only, also when the count of
#      answered polls wraps (built to start at 65 534). Before: a second
#      st=00, with rc=, at the wrap.
# PASS or FAIL.
#
#   tools/v1-everyday-proof.sh   from firmware-arm/emulator, in a git
#                                checkout, on a machine with podman
#
# V1_PORT overrides the warren's port (28180); V1_BASE the firmware before
# (9ae220c, the sound as Violet's 1.4b plays it); V1_FROM=N starts at step N
# (not a proof: the PASS line says so).
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28180}
BASE=${V1_BASE:-9ae220c}
OUT=$(mktemp -d)
NATIVE=$(cd ../v1-native && pwd)
TOP=$(git rev-parse --show-toplevel)
WNAME="v1every-$PORT"
fail() { echo "FAIL: $*"; exit 1; }
need() { grep -aq -- "$2" "$1" || fail "$3"; }

echo "== build (this firmware, and $BASE as the one before)"
podman build -q -t v1native-toolchain -f "$NATIVE/Containerfile" "$NATIVE" >/dev/null
mk() { # directory, make arguments...
  d=$1; shift
  podman run --rm -v "$d":/src:z -w /src v1native-toolchain sh -c "$*" > "$OUT/build.log" 2>&1 \
    || { cat "$OUT/build.log"; fail "the firmware does not build ($d)"; }
}
mkdir -p "$OUT/fw" "$OUT/t" "$OUT/base"
mk "$NATIVE" "make clean >/dev/null && make loader app full APP_DEFS=-DPOLLS_START=0xFFFE"
cp "$NATIVE/out/18f6525/full.hex" "$OUT/fw/new-wrap.hex"
mk "$NATIVE" "make clean >/dev/null && make"
grep -E '^(loader|app-30):$|^(flash|ram) ' "$OUT/build.log" | tr '\n' ' '; echo
cp "$NATIVE/out/18f6525/full.hex" "$OUT/fw/new.hex"
git -C "$TOP" archive "$BASE" firmware-arm/v1-native | tar -x -C "$OUT/base"
B="$OUT/base/firmware-arm/v1-native"
mk "$B" "make"
cp "$B/out/18f6525/full.hex" "$OUT/fw/base.hex"
# The firmware before, its count of answered polls started at 65 534.
grep -q '^uint16_t polls_answered;$' "$B/src/app/net.c" || fail "$BASE has no polls_answered to start near its wrap"
sed -i 's/^uint16_t polls_answered;$/uint16_t polls_answered = 0xFFFE;/' "$B/src/app/net.c"
mk "$B" "make clean >/dev/null && make"
cp "$B/out/18f6525/full.hex" "$OUT/fw/base-wrap.hex"
podman build -q -t nabaztag-v1-native -f v1/Containerfile .. >/dev/null

cp tools/v1_native_warren.py "$OUT/t/"
python3 tools/violet-vasm/v1-audi.py 16000 1.0 "$OUT/t/tone.audi" >/dev/null
trap 'podman rm -f "$WNAME" >/dev/null 2>&1 || true' EXIT

# run NAME HEX SECONDS "warren arguments" emulator arguments...
run() {
  name=$1; hex=$2; secs=$3; wargs=$4; shift 4
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
  # shellcheck disable=SC2086
  podman run -d --rm --log-driver k8s-file --network host --name "$WNAME" -v "$OUT/t":/t:ro,z \
    docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" $wargs >/dev/null
  sleep 2
  rm -f "$OUT/fw/sf.bin"
  podman run --rm --log-driver none --network host -v "$OUT/fw":/img:z nabaztag-v1-native \
    --hex "/img/$hex.hex" --pic 6525 --flash-chip 081 --flash /img/sf.bin --warren 127.0.0.1 --port80 "$PORT" \
    --bcast-deaf --slider 1 --oki-fifo 256 --seconds "$secs" "$@" > "$OUT/$name.log" 2>&1 || true
  podman logs "$WNAME" > "$OUT/$name.warren" 2>&1 || true
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
  ! grep -aq 'watchdog:\|halted\|unknown opcode\|strobe too short' "$OUT/$name.log" \
    || fail "$name: the watchdog fired, the PIC halted, or a strobe was too short"
}
# The slot of the wheel an ear's motor last stopped at ("-": it never ran).
slot() { grep -a "ear $2: motor stopped, slot" "$OUT/$1.log" | tail -1 | sed -E 's/.*stopped, slot ([0-9]+),.*/\1/' | grep . || echo -; }
ms() { sed -E 's/^\[ *([0-9]+) ms\].*/\1/'; }

s0() {
echo "== 0. witness: $BASE moves its ears and polls"
run w base 70 "--ears 3 5"
need "$OUT/w.log" 'uart: ear 0 done at 5' "witness: the firmware before did not take ear 0 to 5"
need "$OUT/w.log" 'uart: ear 1 done at 3' "witness: the firmware before did not take ear 1 to 3"
need "$OUT/w.log" 'uart: poll 3 done' "witness: the firmware before did not poll three times"
echo "   ears at 5 and 3 as it counts them, $(grep -ac 'REQUEST GET /vl/FR/p3.jsp' "$OUT/w.warren") polls"
}

s1() {
echo "== 1. the ears' home, from four places at power-on"
ENDS_NEW=""; ENDS_BASE=""; n=0
for at in "3 3" "0 9" "16 16" "8 1"; do
  n=$((n + 1))
  # shellcheck disable=SC2086
  run "home$n" new 80 "--ears 3 5" --ears-at $at
  # shellcheck disable=SC2086
  run "homeb$n" base 80 "--ears 3 5" --ears-at $at
  e="$(slot "home$n" 0)/$(slot "home$n" 1)"; b="$(slot "homeb$n" 0)/$(slot "homeb$n" 1)"
  echo "   power-on at slots $at: now ears 0/1 end on slots $e ($(grep -a 'uart: ear . home after' "$OUT/home$n.log" | sed -E 's/.*uart: //' | tr '\n' ';')); before $b"
  [ "$e" = "7/5" ] || fail "from slots $at the ears end on slots $e, not 7/5"
  need "$OUT/home$n.warren" '&eh=02[7-9A][0-9A-F][0-9A-F][0-9A-F]02[7-9A][0-9A-F][0-9A-F][0-9A-F]' "from slots $at: no eh= with both ears home and a gap of 1.2 to 1.9 s"
  [ "$(grep -ac 'st=00' "$OUT/home$n.warren")" = 1 ] || fail "from slots $at: st=00 on other than the first poll"
  ENDS_NEW="$ENDS_NEW $e"; ENDS_BASE="$ENDS_BASE $b"
done
[ "$(echo $ENDS_BASE | tr ' ' '\n' | sort -u | wc -l)" -gt 1 ] || fail "control: the firmware before also ends on the same slots from anywhere"
echo "   control: before, the ends differ ($ENDS_BASE )"

run nonet new 60 "" --link-down 0.1 0
e="$(slot nonet 0)/$(slot nonet 1)"
echo "   no access point: the ears end on slots $e"
[ "$e" = "2/2" ] || fail "with no access point the ears end on slots $e, not upright (2/2)"
}

s2() {
echo "== 2. an ear that never turns"
run stall new 80 "--ears 3 5" --stall 0
run stallb base 80 "--ears 3 5" --stall 0
# One move, made of pushes (v1/native-lazare, 2026-12-20): the motor starts
# once per push, up to the 1.9 s budget, then never again this start.
N=$(grep -ac 'ear 0: motor forward' "$OUT/stall.log" || true); NB=$(grep -ac 'ear 0: motor forward' "$OUT/stallb.log" || true)
AFTER=$(sed -n '/uart: ear 0 blocked/,$p' "$OUT/stall.log" | grep -ac 'ear 0: motor forward' || true)
echo "   ear 0's motor started $N time(s) in 80 s (pushes of one move), $AFTER after it was found blocked, before $NB; ear 1 ends on slot $(slot stall 1)"
need "$OUT/stall.log" 'uart: ear 0 blocked' "the stalled ear was not found blocked"
[ "$AFTER" = 0 ] || fail "the stalled ear was driven again after it was found blocked"
[ "$N" -le 20 ] || fail "the stalled ear was pushed $N times, more than one move's budget"
[ "$(slot stall 1)" = 5 ] || fail "with ear 0 stalled, ear 1 did not end on slot 5"
need "$OUT/stall.warren" '&eh=03' "the stalled ear is not reported (eh=03)"
[ "$NB" -ge 3 ] || fail "control: the firmware before does not drive a stalled ear again and again"
}

s3() {
echo "== 3. an ear whose motor restarts the rabbit"
run sag new 80 "--ears 3 5" --ear-sag 0
R=$(grep -ac 'the rabbit restarts' "$OUT/sag.log" || true)
echo "   $R restarts; $(grep -a 'uart: ear.*restart' "$OUT/sag.log" | tail -1 | sed -E 's/.*uart: //'); ear 1 ends on slot $(slot sag 1)"
[ "$R" = 1 ] || fail "$R restarts for an ear that restarts the rabbit, not 1 (left alone for the start after)"
[ "$(slot sag 1)" = 5 ] || fail "with ear 0 restarting the rabbit, ear 1 did not end on slot 5"
need "$OUT/sag.log" 'uart: poll 3 done' "with ear 0 restarting the rabbit, fewer than three polls answered"
need "$OUT/sag.warren" '&eh=04' "the ear left alone is not reported (eh=04)"
[ "$(grep -ac 'st=00.*&rc=' "$OUT/sag.warren")" = 2 ] || fail "not two starts said to the server (st=00 with rc=) for one restart"
}

s4() {
echo "== 4. the power cut while an ear turns, then once more"
# A cut under a turning ear leaves that ear alone for the next start only
# (2026-12-20: gears put back free an ear; no strikes kept across starts):
# the start after a second cut, with the ear still, homes it.
start() { grep -a 'ear 0: motor forward' "$OUT/$1.log" | sed -n "$2p" | ms; }
for f in new base; do
  run "cut0-$f" $f 20 "--ears 3 5"
  C1=$(python3 -c "print(($(start "cut0-$f" 1) + 300) / 1000)")
  if [ "$f" = base ]; then
    # the witness: cut again under its second move, as it needs two (below)
    run "cut1-$f" $f 30 "--ears 3 5" --power-cut "$C1"
    C2=$(python3 -c "print(($(start "cut1-$f" 2) + 250) / 1000)")
  else
    C2=$(python3 -c "print($C1 + 25)")
  fi
  run "cut-$f" $f 100 "--ears 3 5" --power-cut "$C1" --power-cut "$C2"
  echo "   $f: cuts at $C1 and $C2 s; $(grep -a 'uart: ear.*\(restart\|left alone\)' "$OUT/cut-$f.log" | sed -E 's/.*uart: //' | tr '\n' ';') ear 0 ends on slot $(slot "cut-$f" 0)"
done
need "$OUT/cut-new.log" 'driven at the restart: left alone' "the cut under a turning ear did not leave it alone for the next start"
[ "$(slot cut-new 0)" = 7 ] || fail "after the second cut, ear 0 did not find its home again (slot 7)"
need "$OUT/cut-base.log" 'that ear is left alone' "control: the firmware before did not give the ear up"
}

s5() {
echo "== 5. an ear order and a sound in the same answer"
run both new 80 "--queue /t/tone.audi --ears-from 2 9 12"
run bothb base 80 "--queue /t/tone.audi --ears-from 2 9 12"
e="$(slot both 0)/$(slot both 1)"; b="$(slot bothb 0)/$(slot bothb 1)"
echo "   left 9, right 12: now slots $e (14/11 wanted), before $b (15/12 wanted, counted from power-on)"
[ "$e" = "14/11" ] || fail "an ear order with a sound: the ears end on slots $e, not 14/11"
need "$OUT/both.log" 'uart: oki: done' "an ear order with a sound: the sound was not played"
awk '/uart: oki: play/ { p = 1 } /uart: oki: done/ { p = 0 } p && /ear [01]: motor (forward|backward)/ { bad = 1 } END { exit bad }' "$OUT/both.log" \
  || fail "an ear started under a sound"
# Before, the places are counted from power-on (slots 3 and 3): 12 and 9
# from there are slots 15 and 12.
[ "$b" != "15/12" ] || fail "control: the firmware before also ends where it was sent (slots 15/12 as it counts)"
}

s6() {
echo "== 6. asleep: the sound offered is held"
run sleep new 100 "--queue /t/tone.audi --asleep-polls 2 5"
run sleepb base 100 "--queue /t/tone.audi --asleep-polls 2 5"
after() { awk '/REQUEST GET \/vl\/FR\/p3.jsp/ { n++ } /REQUEST GET \/vl\/v1\/snd/ { print n; exit }' "$OUT/$1.warren"; }
A=$(after sleep); AB=$(after sleepb)
echo "   asleep in polls 2-5: the sound fetched after poll ${A:-never} ($(grep -ac 'uart: sound: held, asleep' "$OUT/sleep.log") times held), before after poll ${AB:-never}"
[ "${A:-0}" = 6 ] || fail "asleep in polls 2-5: the sound was fetched after poll ${A:-never}, not 6"
need "$OUT/sleep.log" 'uart: oki: done' "the held sound was not played once awake"
[ "${AB:-0}" -lt 6 ] || fail "control: the firmware before also holds the sound"
}

s7() {
echo "== 7. a queue of three sounds"
run queue new 80 "--queue /t/tone.audi /t/tone.audi /t/tone.audi"
run queueb base 80 "--queue /t/tone.audi /t/tone.audi /t/tone.audi"
gaps() { grep -a 'uart: oki: \(play\|done\)' "$OUT/$1.log" | awk '{ t = $0; sub(/^\[ */, "", t); sub(/ ms\].*/, "", t); if(/oki: done/) d = t; else if(d) printf "%d ", t - d }'; }
G=$(gaps queue); GB=$(gaps queueb)
echo "   from the end of a sound to the start of the next: now $G ms, before $GB ms"
[ "$(grep -ac 'uart: oki: done' "$OUT/queue.log")" = 3 ] || fail "not three sounds played"
[ "$(grep -ac '&sp=01' "$OUT/queue.warren")" = 3 ] || fail "not three sounds reported (sp=01)"
for g in $G; do [ "$g" -lt 3000 ] || fail "$g ms between two sounds of a queue"; done
[ "$(echo $G | wc -w)" = 2 ] || fail "not two waits between three sounds"
for g in $GB; do [ "$g" -gt 3000 ] || fail "control: the firmware before also plays a queue without the ten seconds"; done
}

s8() {
echo "== 8. st=00 on the first poll only, across the wrap of the count"
run wrap new-wrap 70 ""
run wrapb base-wrap 70 ""
W=$(grep -ac 'st=00' "$OUT/wrap.warren" || true); WB=$(grep -ac 'st=00' "$OUT/wrapb.warren" || true)
P=$(grep -ac 'REQUEST GET /vl/FR/p3.jsp' "$OUT/wrap.warren" || true)
echo "   the count started at 65 534, $P polls: st=00 in $W of them, before in $WB"
[ "$P" -ge 5 ] || fail "fewer than five polls across the wrap"
[ "$W" = 0 ] || fail "st=00 at the wrap of the count"
[ "$WB" -ge 1 ] || fail "control: the firmware before does not say st=00 at the wrap"
}

FROM=${V1_FROM:-0}
for step in 0 1 2 3 4 5 6 7 8; do
  [ "$step" -lt "$FROM" ] || "s$step"
done
[ "$FROM" = 0 ] || { echo "steps $FROM to 8 only: not the proof ($OUT)"; exit 0; }
echo "PASS v1-everyday: home from anywhere, stalled and restarting ears, a power cut, sound and ears apart, asleep, a queue, st=00 ($OUT)"
