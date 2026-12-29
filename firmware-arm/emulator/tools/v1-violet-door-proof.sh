#!/bin/sh
# Does a v1 on Violet's own firmware play the Terrier's Advent door? Two
# programs one after the other, each with one sound (nabv1.program_frame):
# a tune of about 120 KB (15 s at 16 kHz), then a spoken line of about
# 50 KB (6 s). On the emulator, Violet's 1.4b on Lazare's AT45DB081B and
# the 2.0b on its AT45DB161:
#   1. the two frames: sound-test.vasm's bytecode (WAVPLAY, then waits) put
#      together by Violet's assembler, with the id and the sound of each
#      (violet-vasm/door-frames.py);
#   2. the warren hands the second program at the first poll that says the
#      rabbit runs the first (violet_warren.py, two --frame);
#   3. the bytes the OKI received (--trace-oki) are compared with the two
#      files' data: how much of the tune went out before the line's
#      program took over, and the whole line.
# The answer is printed for each firmware; PASS when both sounds went out
# whole on both, FAIL with the numbers otherwise. V1_TUNE and V1_LINE are
# the two lengths in seconds (15.05 and 6.25): the largest tune that plays
# whole is found by running it with others.
#
#   tools/v1-violet-door-proof.sh    from firmware-arm/emulator, on a machine with podman
#
# V1_HOLD is the number of polls the tune's program is left running before
# the line's goes out (0: the next poll, as a queue of sounds on the
# Terrier; a poll is about 12 s). V1_PORT overrides the warren's port (28174).
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28174}
TUNE=${V1_TUNE:-15.05}
LINE=${V1_LINE:-6.25}
HOLD=${V1_HOLD:-0}
OUT=$(mktemp -d)
DUMPS=$(cd ../v1-icsp/dumps && pwd)
fail() { echo "FAIL: $*"; exit 1; }

echo "== build"
podman build -q -t nabaztag-v1-native -f v1/Containerfile .. >/dev/null
podman build -q -t violet-vasm -f tools/violet-vasm/Containerfile ../.. >/dev/null
python3 tools/violet-vasm/v1-audi.py 16000 0.2 "$OUT/test.audi" >/dev/null
podman run --rm \
  -v "$(cd tools/violet-vasm && pwd)/sound-test.vasm":/out/net/violet/platform/vasm/sound-test.vasm:ro,z \
  -v "$OUT/test.audi":/out/net/violet/platform/vasm/audio/test.audi:ro,z \
  violet-vasm sound-test.vasm > "$OUT/template.frame"
python3 tools/violet-vasm/v1-audi.py 16000 "$TUNE" "$OUT/tune.audi" >/dev/null
python3 tools/violet-vasm/v1-audi.py 16000 "$LINE" "$OUT/line.audi" >/dev/null
python3 tools/violet-vasm/door-frames.py "$OUT/template.frame" 11111111 "$OUT/tune.audi" "$OUT/tune.frame" | sed 's/^/   /'
python3 tools/violet-vasm/door-frames.py "$OUT/template.frame" 22222222 "$OUT/line.audi" "$OUT/line.frame" | sed 's/^/   /'
SECS=$(python3 -c "import sys; print(int(40 + 3 * (float(sys.argv[1]) + float(sys.argv[2])) + 14 * int(sys.argv[3])))" "$TUNE" "$LINE" "$HOLD")

WNAME="v1door-$PORT"
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT
RESULT=PASS
run() {  # name, emulator arguments
  name=$1; shift
  echo "== Violet's $name"
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
  podman run -d --rm --log-driver k8s-file --network host --name "$WNAME" -v "$PWD/tools/violet-vasm":/t:ro,z -v "$OUT":/img:ro,z \
    docker.io/library/python:3.13-alpine python3 -u /t/violet_warren.py --port "$PORT" \
    --frame /img/tune.frame --frame /img/line.frame --hold "$HOLD" >/dev/null
  sleep 2
  # shellcheck disable=SC2086
  podman run --rm --log-driver none --network host -v "$DUMPS":/d:ro,z nabaztag-v1-native \
    --warren 127.0.0.1 --port80 "$PORT" "$@" --seconds "$SECS" --trace-oki --oki-fifo 256 \
    > "$OUT/$name.log" 2>&1 || true
  podman logs "$WNAME" > "$OUT/$name-warren.log" 2>&1 || true
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
  grep -a '^poll' "$OUT/$name-warren.log" | sed -E 's/: .* -> /: /' | head -12 | sed 's/^/   /'
  grep 'oki: reg 3[35] <- \|oki: fifo of' "$OUT/$name.log" | grep -v 'reg 35 <- 03' | cut -c1-150 | sed 's/^/   /'
  awk 'f || /oki: reg 35 <- 06/ { f = 1; print }' "$OUT/$name.log" | grep 'oki: reg 01 <- ' | sed -E 's/.*bytes //' | tr -d '\n' > "$OUT/$name.hex"
  python3 - "$OUT/tune.audi" "$OUT/line.audi" "$OUT/$name.hex" <<'PYEOF' || RESULT=FAIL
import sys
tune = open(sys.argv[1], "rb").read()[16:]
line = open(sys.argv[2], "rb").read()[16:]
got = bytes.fromhex(open(sys.argv[3]).read())
n = 0
while n < len(tune) and n < len(got) and got[n] == tune[n]:
    n += 1
rest = got[n:]
m = 0
while m < len(line) and m < len(rest) and rest[m] == line[m]:
    m += 1
print("   the tune: %d of %d bytes to the OKI (%.1f of %.1f s); the line: %d of %d bytes; %d bytes that are neither"
      % (n, len(tune), n / 8000, len(tune) / 8000, m, len(line), len(rest) - m))
sys.exit(0 if n == len(tune) and m == len(line) and len(rest) == m else 1)
PYEOF
}
run 1.4b --hex /d/violet-v1-1.4b.hex --flash-chip 081
run 2.0b
[ "$RESULT" = PASS ] || fail "a sound did not go out whole (the numbers above; $OUT)"
echo "PASS v1-violet-door: a tune of $TUNE s and a line of $LINE s, each in its program, played whole by Violet's 1.4b and 2.0b ($OUT)"
