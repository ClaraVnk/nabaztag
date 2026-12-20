#!/bin/sh
# The v1's card bus as Violet's 2.0b and 1.4b drive it: every card cycle
# with its timing (the emulator's --bus-log), summed up by bus-summary.py.
# On a machine with podman (the dev VM, never HAOS), from anywhere:
#
#   firmware-arm/v1-wifi/tools/bus-measure.sh [OUT]
#
# Two runs per firmware on the emulator's Prism model: 90 s polling
# violet_warren.py (a 34 KB program comes down), and 140 s with the access
# point gone at 30 s (for good on the 2.0b; 20 s, back as LinkStatus 5, on
# the 1.4b). A fifth: the 1.4b with nothing on port 80 (its polls refused,
# so it re-initialises the card) and the same access point loss; it is the
# run that reads INFOFID. README.md's "Measured" table comes from this output.
# 2026-12-20. V1_PORT moves the warrens' ports (28280 up).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
FW=$(cd "$HERE/../.." && pwd)
OUT=${1:-$(mktemp -d)}
mkdir -p "$OUT"
BASE=${V1_PORT:-28280}

podman build -q -t nabaztag-v1-card -f "$FW/v1-wifi/emu/Containerfile" "$FW" >/dev/null
podman build -q -t violet-vasm -f "$FW/emulator/tools/violet-vasm/Containerfile" "$FW/.." >/dev/null
podman run --rm violet-vasm Nabaztag_wait.vasm > "$OUT/wait.frame"

H20="--hex /fw/emulator/v1/nabaztag.hex"
H14="--hex /fw/v1-icsp/dumps/violet-v1-1.4b.hex --flash-chip 081 --pic 6525"
n=0
run() {   # run NAME SECONDS HEX-ARGS... -- ARGS...
  name=$1 secs=$2; shift 2
  hex=""
  while [ "$1" != -- ]; do hex="$hex $1"; shift; done
  shift
  n=$((n + 1)); port=$((BASE + n))
  (
    python3 "$FW/emulator/tools/violet-vasm/violet_warren.py" --port $port --frame "$OUT/wait.frame" \
      --ears 5 10 --after 2 > "$OUT/$name.warren" 2>&1 &
    w=$!
    sleep 1
    # shellcheck disable=SC2086   (z, shared: four runs write there at once)
    podman run --rm --network host -v "$OUT":/out:z nabaztag-v1-card nabv1 $hex --warren 127.0.0.1 \
      --port80 $port --seconds "$secs" --bus-log /out/$name.csv "$@" > "$OUT/$name.log" 2>&1 || true
    kill $w 2>/dev/null || true
  ) &
}
# shellcheck disable=SC2086
run poll-2.0b 90 $H20 --
# shellcheck disable=SC2086
run poll-1.4b 90 $H14 --
# shellcheck disable=SC2086
run linkdown-2.0b 140 $H20 -- --link-down 30 0
# shellcheck disable=SC2086
run linkdown-1.4b 140 $H14 -- --link-down 30 20 --link-back 5
# shellcheck disable=SC2086   (the second --port80 wins: nothing listens there)
run refused-1.4b 140 $H14 -- --port80 $((BASE + 99)) --link-down 30 20 --link-back 5
wait
grep -h "tc=" "$OUT"/poll-*.warren | sort | uniq -c
python3 "$HERE/bus-summary.py" "$OUT"/poll-2.0b.csv "$OUT"/poll-1.4b.csv "$OUT"/linkdown-2.0b.csv \
  "$OUT"/linkdown-1.4b.csv "$OUT"/refused-1.4b.csv > "$OUT/summary.txt"
cat "$OUT/summary.txt"
echo "MEASURED ($OUT/summary.txt)"
