#!/bin/sh
# Violet's asleep program puts a v1's belly out for the night and the wait
# program lights it again in the morning (2026-12-08, an owner's v1 on
# firmware 2.0: "ses lumières ne s'éteignent pas en mode nuit"; the Terrier
# only lowered the ears). One run: the wait program with the weather "sun"
# on the belly, the asleep program sent at poll AT, the wait program
# again at poll BACK, both immediate, as the Terrier sends them. From
# firmware-arm/emulator on the dev VM, after the builds of the RUNBOOK's
# "Violet's own v1 programs" (violet-vasm, nabaztag-v1):
#
#   tools/v1-violet-asleep.sh [seconds] [at] [back]
#
# PASS when the belly is lit before AT, dark between AT and BACK, lit after
# BACK, the ears turn one at a time, and the rabbit polls all along. KEEP=1
# keeps the logs (warren.log, v1.log) and prints where.
set -eu
SECS=${1:-280}
AT=${2:-6}
BACK=${3:-14}
W=$(mktemp -d)
[ -n "${KEEP:-}" ] && echo "W=$W" || trap 'rm -rf "$W"' EXIT
HERE=$(cd "$(dirname "$0")" && pwd)
# The programs the Terrier serves (terrier/violet/*.frame are these bytes).
podman run --rm violet-vasm Nabaztag_wait_terrier.vasm > "$W/wait.frame"
podman run --rm violet-vasm Nabaztag_asleep_terrier.vasm > "$W/asleep.frame"
port=28191
python3 "$HERE/violet-vasm/violet_warren.py" --port $port --frame "$W/wait.frame" \
  --source 1 0 --then "$W/asleep.frame" "$AT" "$BACK" > "$W/warren.log" 2>&1 &
wp=$!
sleep 1
podman run --rm --network host nabaztag-v1 --warren 127.0.0.1 --port80 $port --seconds "$SECS" > "$W/v1.log" 2>&1 || true
kill $wp 2>/dev/null || true
polls=$(grep -c "^poll" "$W/warren.log" || true)
echo "== $polls polls"
grep -E "then-program|first program again" "$W/warren.log" || true
# The emulator logs the LED driver only when it changes, and the wait
# program breathes (the belly goes dark between breaths), so each phase is
# judged by its brightest moment once settled (the asleep program first shows
# its sign while it homes the ears, one at a time: about 30 s), from SETTLE
# ms after the poll that carried the program to the next change of phase. The polls are the
# gateway's "the rabbit opened ... :80" lines, which can come a little after
# the answer: the poll before BACK ends the night.
SETTLE=${SETTLE:-45000}
awk -v at="$AT" -v back="$BACK" -v settle="$SETTLE" '
  function hex(x,   i, d) { d = 0; x = tolower(x)
    for (i = 1; i <= length(x); i++) d = d * 16 + index("0123456789abcdef", substr(x, i, 1)) - 1
    return d }
  function ph() { if (n < at) return "before"
    if (n < back - 1) return (t >= tat + settle) ? "asleep" : "-"
    if (n < back) return "-"
    return (t >= tback + settle) ? "after" : "-" }
  function note(p) { if (p == "-") return
    if (!(p in max) || cur > max[p]) max[p] = cur }
  { t = $0; sub(/^\[ */, "", t); sub(/ ms\].*/, "", t); t += 0; note(ph()) }
  /gw: the rabbit opened .*:80$/ { n++; if (n == at) tat = t; if (n == back) tback = t }
  /leds dc:/ { sub(/.*leds dc: /, ""); split($0, v, " "); cur = 0
    for (i = 1; i <= 12; i++) if (hex(v[i]) > cur) cur = hex(v[i])
    note(ph()) }
  END { for (p in max) printf "%s brightest %d\n", p, max[p] }' "$W/v1.log" | sort | tee "$W/phases"
b=$(awk '$1=="before"{print $3}' "$W/phases"); a=$(awk '$1=="asleep"{print $3}' "$W/phases")
f=$(awk '$1=="after"{print $3}' "$W/phases")
# One ear motor at a time (patches-asleep/): never a "forward" while the
# other ear turns.
both=$(awk '/ear [01]: motor (forward|backward)/ { split($0, e, "ear "); on[substr(e[2], 1, 1)] = 1
    if (on[0] && on[1]) b++ }
  /ear [01]: motor stopped/ { split($0, e, "ear "); on[substr(e[2], 1, 1)] = 0 }
  END { print b + 0 }' "$W/v1.log")
echo "both ears turning at once: $both times"
grep -a "ear [01]: motor stopped" "$W/v1.log" | sed 's/, after.*//' | tail -4
if [ "${b:-0}" -gt 0 ] && [ "${a:-1}" -eq 0 ] && [ "${f:-0}" -gt 0 ] && [ "$polls" -gt "$BACK" ] && [ "$both" -eq 0 ]; then
  echo "PASS: lit, dark for the night, lit again, polling throughout"
else
  echo "FAIL"; tail -20 "$W/v1.log"; exit 1
fi
