#!/bin/sh
# The Advent door on a v1 Reborn (v1-native, LINK=esp; frame 19, chor.c):
# its tune with the dance, then its line with the gold door, as the Terrier
# sends them to a rabbit whose poll says cp= bit 10 (2026-12-22: Lazare
# played the door's sounds with no light).
#   2. the dance, one turn of the garland (8 s) played again and again
#      under an 18 s tune: it starts with the sound; each change of the
#      three belly LEDs at its tenth of a second, in the first turn and in
#      the next two; an ear forward by two holes every two seconds, one
#      after the other, never two motors at once; over when the sound is;
#      the sound whole (the OKI's FIFO never empty before its end);
#   3. the door, with the line that follows: the frame that comes with the
#      second sound starts with it, the middle LED gold then the three, each
#      ear a twitch, dark after its line, the base's light a second later;
#   4. a frame that comes while one plays takes its place (it was dropped).
# DANCE and DOOR are the Terrier's own bytes (v1native.scene_body of
# advent.dance and advent.choreography; its tests/test_v1_scenes.py holds
# the same). --terrier DIR makes them again from that checkout and fails if
# they differ.
# In the emulator: the native firmware built LINK=esp, the bridge's model,
# the warren's queue of sounds with each sound's frame (--queue-frames).
# PASS or FAIL.
#
#   tools/v1-reborn-scenes-proof.sh [--terrier DIR]   from firmware-arm/emulator, on a machine with podman
#
# V1_PORT overrides the warren's port (28198), V1_IMG the emulator image's
# name (two proofs at once on one machine). About five minutes.
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28198}
IMG=${V1_IMG:-nabaztag-v1-native}
OUT=$(mktemp -d)
NATIVE=$(cd ../v1-native && pwd)
fail() { echo "FAIL: $*"; exit 1; }

DANCE=0300230042006100d204270043006204210047006304220041006704230042006104270043006200b204210047006304220041006704230042006104270043006204210047006300d204220041006704230042006104270043006204210047006304220041006700b204230042006104270043006204210047006304220041006704e0
DOOR=01004300b20623006309d2372000400060
if [ "${1:-}" = "--terrier" ]; then
  got=$(cd "$2" && python3 -c '
from terrier import advent, v1native
print(v1native.scene_body(advent.TEMPO_MS, advent.dance("v1", 15), 31, True, more=True).hex(),
      v1native.scene_body(advent.TEMPO_MS, advent.choreography("v1", 7), 31, True).hex())')
  [ "$got" = "$DANCE $DOOR" ] || fail "the Terrier in $2 makes other bytes: $got"
  echo "== 0. the bytes are those of the Terrier in $2"
fi
f19() { python3 -c 'import sys; b = bytes.fromhex(sys.argv[1]); print((bytes([0x19]) + len(b).to_bytes(3, "big") + b).hex())' "$1"; }

echo "== 1. build"
podman build -q -t v1native-toolchain -f "$NATIVE/Containerfile" "$NATIVE" >/dev/null
mkdir -p "$OUT/esp" "$OUT/t"
build() {
  podman run --rm -v "$NATIVE":/src:z -w /src v1native-toolchain sh -c "make clean >/dev/null && make $*" \
    > "$OUT/build.log" 2>&1 || { tail -20 "$OUT/build.log"; fail "make $* does not build"; }
  sed -n '/^app-30:$/,$p' "$OUT/build.log" | grep -E "^$WHAT " | sed -E "s/^$WHAT ([0-9]+) .*/\1/"
}
WHAT=flash
CARD=$(build)
[ "$CARD" -le 40964 ] || fail "the card's build grew to $CARD B: it has no room"
E25=$(build LINK=esp)
RAM=$(sed -n '/^app-30:$/,$p' "$OUT/build.log" | grep -E '^ram ' | sed -E 's/^ram ([0-9]+) .*/\1/')
cp "$NATIVE/out/18f6525/full.hex" "$OUT/esp/"
echo "   application: LINK=esp $E25 B of 40960, $RAM B of RAM; the card's $CARD B, unchanged"
podman build -q -t "$IMG" -f v1/Containerfile .. >/dev/null 2>&1
cp tools/v1_native_warren.py "$OUT/t/"
python3 tools/violet-vasm/v1-audi.py 16000 18 "$OUT/t/tune.audi" >/dev/null
python3 tools/violet-vasm/v1-audi.py 16000 6 "$OUT/t/line.audi" >/dev/null
WNAME="v1scenes-$PORT"
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT

# run NAME SECONDS WARREN OPTIONS...
# The log drivers (2026-12-23): where podman logs to the journal, the
# emulator's lines went there too (--trace-oki: 1.6 MB in 25 s) and the
# journal's rate limit dropped the warren's with them ("Suppressed 7004
# messages from user@1000.service"): podman logs gave four lines of the
# warren's and the proof said "the polls do not say both sounds were
# played" of a rabbit that had played both. The emulator's output is kept
# in no log (it is redirected here), the warren's in a file.
run() {
  name=$1; secs=$2; shift 2
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
  podman run -d --log-driver k8s-file --network host --name "$WNAME" -v "$OUT/t":/t:ro,z \
    docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" "$@" >/dev/null
  sleep 2
  rm -f "$OUT/esp/sf.bin"
  podman run --rm --log-driver none --network host -v "$OUT/esp":/img:z "$IMG" \
    --hex /img/full.hex --pic 6525 --flash-chip 081 --flash /img/sf.bin --warren 127.0.0.1 --port80 "$PORT" \
    --seconds "$secs" --slider 1 --trace-oki --oki-fifo 256 --esp > "$OUT/$name.log" 2>&1 || true
  podman logs "$WNAME" > "$OUT/$name.warren" 2>&1 || true
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
}
first() { awk -v a="$3" -v pat="$2" '{ t = $0; sub(/^\[ */, "", t); t += 0 } t >= a && index($0, pat) { print t; exit }' "$OUT/$1.log"; }
near() { [ -n "$2" ] && [ "$2" -ge $(($3 - $4)) ] && [ "$2" -le $(($3 + $4)) ] || fail "$1 at ${2:-never} ms, wanted $3 (within $4)"; }

# check LOG HEX WHICH TURNS DONE: the WHICH-th "chor: start" of LOG played
# HEX (frame 19's body), TURNS times over: every LED change and every ear's
# start at its time, each ear forward by its holes, one motor at a time.
# A step after DONE ms (its sound's end) may come up to 4 s late: a sound
# under 60,000 B is read twice more for its CRCs (sound.c), the loop held.
check() {
  python3 - "$OUT/$1.log" "$2" "$3" "$4" "$5" <<'PY'
import re, sys
log, body, which, turns = sys.argv[1], bytes.fromhex(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4])
done = int(sys.argv[5])
lines = []
for ln in open(log, errors="replace"):
    m = re.match(r"\[ *(\d+) ms\] (.*)", ln)
    if m:
        lines.append((int(m.group(1)), m.group(2)))
starts = [t for t, s in lines if "uart: chor: start" in s]
ends = [t for t, s in lines if "uart: chor: end" in s]
if len(starts) < which:
    sys.exit("FAIL: no choreography number %d started" % which)
S = starts[which - 1]
E = min((t for t in ends if t > S), default=None)
if E is None:
    sys.exit("FAIL: the choreography started at %d ms never ended" % S)
steps, t = [], 0
for i in range(1, len(body) - 1, 2):
    t += body[i]
    steps.append((t, body[i + 1] >> 5, body[i + 1] & 31))
period = steps[-1][0]


def shown(five):
    # spi.c's line: bit 15 first, a LED's red, blue, green (main.c leds_order)
    s = ""
    for v in five:
        s += ("#" if v & 1 else ".") + ("#" if v & 4 else ".") + ("#" if v & 2 else ".")
    return s + "."


def first(pat, a, b):
    return next((t for t, s in lines if a <= t <= b and s.startswith(pat)), None)


five, leds, ears = [0] * 5, 0, 0
worst = 0
for turn in range(turns):
    at = None
    for k, (t, what, v) in enumerate(steps):
        ms = S + turn * period * 100 + t * 100
        if ms > E:
            break
        if what < 5:
            five[what] = v
            if k + 1 < len(steps) and steps[k + 1][0] == t and steps[k + 1][1] < 5:
                continue                        # the LEDs of one tenth: the last one's line
            got = first("leds: " + shown(five), ms - 150, ms + (150 if ms < done else 4000))
            if got is None:
                sys.exit("FAIL: turn %d, the LEDs %s not shown at %d ms (%.1f s into it)" % (turn + 1, shown(five), ms, t / 10))
            if ms < done:
                worst = max(worst, abs(got - ms))
            leds += 1
        elif what < 7:
            e = 1 if what == 5 else 0           # ears.c: 0 the right, 1 the left
            got = first("uart: ear %d fwd" % e, ms - 150, ms + 350)
            if got is None:
                sys.exit("FAIL: turn %d, ear %d not started at %d ms (%.1f s into it)" % (turn + 1, e, ms, t / 10))
            ears += 1
# the ears: each move forward by the holes asked (here: all the same), one motor at a time
holes = {v - 16 for _, what, v in steps if what in (5, 6)}
moving, at, moves = None, {}, 0
for t, s in lines:
    if not S - 100 <= t <= E + 3000:
        m = re.search(r"uart: ear (\d) done at (\d+) ", s)
        if m and t < S:
            at[int(m.group(1))] = int(m.group(2))
        continue
    m = re.search(r"uart: ear (\d) fwd", s)
    if m:
        if moving is not None:
            sys.exit("FAIL: ear %s started at %d ms while ear %s turned" % (m.group(1), t, moving))
        moving = m.group(1)
    m = re.search(r"uart: ear (\d) done at (\d+) ", s)
    if m:
        e, p = int(m.group(1)), int(m.group(2))
        if e in at and holes and (p - at[e]) % 17 not in holes:
            sys.exit("FAIL: ear %d went from %d to %d, not forward by %s" % (e, at[e], p, sorted(holes)))
        at[e] = p
        moving = None
        moves += 1
print("%d %d %d %d %d %d" % (S, E, leds, ears, moves, worst))
PY
}

echo "== 2. the dance, again and again under its tune; 3. the door with its line"
run door 130 --queue /t/tune.audi /t/line.audi --queue-frames "$(f19 $DANCE)" "$(f19 $DOOR)"
grep -q 'p3.jsp.*&cp=3F' "$OUT/door.warren" || fail "the poll does not say cp=3F"
C=$(first door 'uart: sound: playing' 0); D=$(first door 'uart: oki: done' 0)
[ -n "$C" ] && [ -n "$D" ] || { grep 'uart: chor\|uart: sound\|uart: oki' "$OUT/door.log" | tail; fail "the tune did not play"; }
R=$(check door $DANCE 1 3 "$D") || { echo "$R"; exit 1; }
set -- $R; S=$1; E=$2
near "the dance's start, at the tune's" "$S" "$C" 50
grep -q 'uart: chor: start, 65 steps' "$OUT/door.log" || fail "the dance is not 65 steps"
near "the garland's second turn" "$(first door 'uart: chor: again' "$S")" $((S + 8000)) 200
near "the garland's third turn" "$(first door 'uart: chor: again' "$((S + 9000))")" $((S + 16000)) 200
near "the dance's end, at the tune's" "$E" "$D" 300
[ "$5" -ge 8 ] || fail "the ears made $5 moves under the tune, 8 or more wanted"
size=$(wc -c < "$OUT/t/tune.audi"); data=$((size - 16))
o=$(grep 'oki: fifo of .* ms from start to stop' "$OUT/door.log" | head -1)
lean=$(echo "$o" | sed -E 's/.* ([0-9]+) bytes left at the leanest refill.*/\1/')
echo "$o" | grep -q ": $data bytes in, 0 lost on a full fifo, empty 1 time(s)" && [ "$lean" -gt 0 ] \
  || { echo "$o"; fail "the OKI was not fed the tune's $data bytes without a gap under the dance"; }
echo "   the dance started $((S - C)) ms after its tune and ended $((E - D)) ms after it; $3 LED changes over three turns, each within $6 ms of its tenth; $4 ear starts at theirs, $5 moves of two holes, one motor at a time; the tune whole, $lean bytes left in the FIFO at the leanest refill"

C2=$(first door 'uart: sound: playing' "$((D + 100))"); D2=$(first door 'uart: oki: done' "$((D + 100))")
[ -n "$C2" ] && [ -n "$D2" ] || { grep 'uart: chor\|uart: sound\|uart: oki' "$OUT/door.log" | tail; fail "the line did not play after the tune"; }
R=$(check door $DOOR 2 1 "$D2") || { echo "$R"; exit 1; }
set -- $R; S2=$1; E2=$2
near "the door's start, at the line's" "$S2" "$C2" 50
# 7 s, a second after its line: the line's two readings for its CRCs first
[ "$E2" -ge $((S2 + 6900)) ] && [ "$E2" -le $((D2 + 4000)) ] || fail "the door ended at $E2 ms: started at $S2, its line over at $D2"
[ "$5" -eq 2 ] || fail "the ears made $5 moves at the door, a twitch each wanted"
near "the base's light again" "$(first door '] leds: ............##..' "$E2")" $((E2 + 1000)) 400
[ "$(grep -c 'p3.jsp.*&sp=01' "$OUT/door.warren")" -ge 2 ] || fail "the polls do not say both sounds were played"
echo "   the door started $((S2 - C2)) ms after its line, $((C2 - D)) ms after the tune: gold in the middle, the three at 0.6 s, a twitch of each ear, dark at $((E2 - S2)) ms ($((E2 - D2)) ms after the line, read twice for its CRCs), the base's light a second later"

echo "== 4. a frame that comes while one plays"
A=$(f19 000001c8e0); B=$(f19 00000414e0)
# an idle rabbit polls every ten seconds: the first with the second answer, the other with the third
run takes 45 --frames 2 2 "$A" --frames 3 3 "$B"
S=$(first takes 'uart: chor: start' 0); [ -n "$S" ] || fail "takes: the first did not start"
E=$(first takes 'uart: chor: end' "$S"); S2=$(first takes 'uart: chor: start' "$((S + 100))")
[ -n "$E" ] && [ -n "$S2" ] || fail "takes: the second did not start"
[ "$E" -lt $((S + 15000)) ] && [ "$S2" -ge "$E" ] && [ "$S2" -le $((E + 100)) ] || fail "takes: the second did not take the first's place (first $S to $E, second at $S2)"
near "takes: the top LED blue" "$(first takes '] leds: .#..............' "$S2")" "$S2" 150
echo "   the first, of 20 s, ended at $((E - S)) ms for the second, shown at once"
echo "PASS v1-reborn-scenes: the Advent's dance again and again under its tune, LEDs and ears in time, then the gold door with its line; LINK=esp $E25 B, $RAM B of RAM, the card's build unchanged ($OUT)"
