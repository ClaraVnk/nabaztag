#!/bin/sh
# Is v1-bridge-update flaky because of a change, or by itself? The control
# before the verdict: two trees' bridges, A and B, each built once, then the
# proof's cases N times each, a run of A then a run of B so that both see
# the same machine, with this tree's tools for both (the firmware is the
# only difference). Says each run's result and the machine's load, then the
# counts. Count four minutes a run.
#
#   tools/v1-bridge-update-ab.sh <A's checkout> <B's checkout> [N]   from firmware-arm/emulator
#
# V1_PORT: A's warren's port (28560, and the next); B's is ten above.
# V1_PROBE=1: at a silence, what the bridge was doing (v1_bridge_probe.py).
# The directories /tmp/v1ab-<port>-A and -B are kept, with each run's logs.
set -u
cd "$(dirname "$0")/.."
[ -d "${1:-}/firmware-arm/v1-esp32" ] && [ -d "${2:-}/firmware-arm/v1-esp32" ] || { echo "usage: $0 <A checkout> <B checkout> [N]" >&2; exit 2; }
N=${3:-12}
PA=${V1_PORT:-28560}
PB=$((PA + 10))
one() {    # one <A|B> <checkout> <port> <run>: the builds at run 0, then the cases
  d=/tmp/v1ab-$PA-$1
  V1_OUT=$d V1_PORT=$3 V1_BRIDGE_SRC="$2/firmware-arm/v1-esp32" tools/v1-bridge-update-proof.sh > "$d-run-$4.log" 2>&1
  r=$?
  [ ! -f "$d/cases.log" ] || cp "$d/cases.log" "$d/cases-$4.log"
  return $r
}
rm -rf /tmp/v1ab-$PA-A /tmp/v1ab-$PA-B /tmp/v1ab-$PA-[AB]-run-*.log
# run 0: the builds, one tree after the other (and a first run of the cases, not counted)
one A "$1" $PA 0; echo "A built: $(grep -c "^ok " /tmp/v1ab-$PA-A/cases.log 2>/dev/null) cases passed in the run that built it"
one B "$2" $PB 0; echo "B built: $(grep -c "^ok " /tmp/v1ab-$PA-B/cases.log 2>/dev/null) cases passed in the run that built it"
[ -f /tmp/v1ab-$PA-A/img/v1-bridge.bin ] && [ -f /tmp/v1ab-$PA-B/img/v1-bridge.bin ] || { echo "FAIL: a build is missing"; exit 1; }
a=0 b=0 i=1
while [ $i -le "$N" ]; do
  load=$(cut -d" " -f1-3 /proc/loadavg)
  ra=FAIL rb=FAIL
  one A "$1" $PA $i && { ra=PASS; a=$((a + 1)); }
  loadb=$(cut -d" " -f1-3 /proc/loadavg)
  one B "$2" $PB $i && { rb=PASS; b=$((b + 1)); }
  wa=""; [ $ra = PASS ] || wa=" ($(grep -h "^FAIL" /tmp/v1ab-$PA-A-run-$i.log | head -1 | cut -c1-60), after $(grep -c "^ok " /tmp/v1ab-$PA-A/cases-$i.log 2>/dev/null) cases)"
  wb=""; [ $rb = PASS ] || wb=" ($(grep -h "^FAIL" /tmp/v1ab-$PA-B-run-$i.log | head -1 | cut -c1-60), after $(grep -c "^ok " /tmp/v1ab-$PA-B/cases-$i.log 2>/dev/null) cases)"
  echo "run $i: A $ra$wa, load $load; B $rb$wb, load $loadb"
  i=$((i + 1))
done
echo "A ($(git -C "$1" rev-parse --short HEAD)): $a of $N passed; B ($(git -C "$2" rev-parse --short HEAD)): $b of $N passed"
