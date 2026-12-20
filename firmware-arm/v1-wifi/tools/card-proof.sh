#!/bin/sh
# Can a board in the v1's card slot replace its Prism card, with Violet's
# 2.0b and 1.4b left as they are? On a machine with podman (the dev VM,
# never HAOS), from anywhere:
#
#   firmware-arm/v1-wifi/tools/card-proof.sh [OUT]
#
# Each run is Violet's firmware in the emulator, polling Violet's wait
# program from violet_warren.py (a 34 KB answer, so a program comes down
# through the card), judged by card-judge.py: DHCP, DNS, three polls, the
# program taken, no frame dropped.
#
#   witness   the emulator's own Prism model (prism.c): must PASS, or the
#             harness proves nothing
#   design    the card's logic (../card/card.c) answering 600 ns after a
#             read strobe falls (the RP2350 budget, README "Design"): PASS
#   edge      at the PIC's limit, 1333 ns, with core 0 serving the card
#             only every 2 ms and an 8 s WPA join: PASS
#   relink    the access point gone 20 s at 30 s (the 1.4b reads INFOFID
#             then): PASS, polling again after
#   reinit    the access point gone 70 s: the PIC re-initialises the card
#             (a 100 ms RESET pulse, INITIALIZE, ENABLE) and polls again
#             once it is back; PASS
#   boot      core 0 serves nothing for the first 6 s (the CYW43 loading
#             its firmware): the PIC waits for its commands; PASS
#   controls  must FAIL: no card (bus floats), a card answering in 1.5 us
#             (after the PIC has sampled), port status never "connected",
#             DATA0 bytes in the wrong order
#
# 2026-12-20, ../README.md. V1_PORT moves the warrens' ports (28300 up).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
FW=$(cd "$HERE/../.." && pwd)                    # firmware-arm
OUT=${1:-$(mktemp -d)}
mkdir -p "$OUT"
BASE=${V1_PORT:-28300}

podman build -q -t nabaztag-v1-card -f "$FW/v1-wifi/emu/Containerfile" "$FW" >/dev/null
podman build -q -t violet-vasm -f "$FW/emulator/tools/violet-vasm/Containerfile" "$FW/.." >/dev/null
podman run --rm violet-vasm Nabaztag_wait.vasm > "$OUT/wait.frame"

# run NAME BINARY FW SECONDS [ENV=V...] -- ARGS...
n=0
run() {
  name=$1 bin=$2 fw=$3 secs=$4; shift 4
  envs=""
  while [ $# -gt 0 ] && [ "$1" != -- ]; do envs="$envs -e $1"; shift; done
  [ $# -gt 0 ] && shift
  n=$((n + 1)); port=$((BASE + n))
  if [ "$fw" = 1.4b ]; then hex="--hex /fw/v1-icsp/dumps/violet-v1-1.4b.hex --flash-chip 081 --pic 6525"
  else hex="--hex /fw/emulator/v1/nabaztag.hex"; fi
  (
    python3 "$FW/emulator/tools/violet-vasm/violet_warren.py" --port $port --frame "$OUT/wait.frame" \
      --ears 5 10 --after 2 > "$OUT/$name.warren" 2>&1 &
    w=$!
    sleep 1
    # shellcheck disable=SC2086
    podman run --rm --network host $envs nabaztag-v1-card $bin $hex --warren 127.0.0.1 --port80 $port \
      --seconds "$secs" "$@" > "$OUT/$name.log" 2>&1 || true
    kill $w 2>/dev/null || true
  ) &
}

run witness-2.0b  nabv1      2.0b 60 --
run witness-1.4b  nabv1      1.4b 60 --
run design-2.0b   nabv1-card 2.0b 60 -- --card-latency 600
run design-1.4b   nabv1-card 1.4b 60 -- --card-latency 600
wait
run edge-2.0b     nabv1-card 2.0b 60 V1CARD_SERVICE_US=2000 V1CARD_JOIN_MS=8000 -- --card-latency 1333
run edge-1.4b     nabv1-card 1.4b 60 V1CARD_SERVICE_US=2000 V1CARD_JOIN_MS=8000 -- --card-latency 1333
run relink-2.0b   nabv1-card 2.0b 100 -- --card-latency 600 --link-down 30 20
run relink-1.4b   nabv1-card 1.4b 100 -- --card-latency 600 --link-down 30 20
wait
run boot-2.0b     nabv1-card 2.0b 60 V1CARD_BOOT_MS=6000 -- --card-latency 600
run boot-1.4b     nabv1-card 1.4b 60 V1CARD_BOOT_MS=6000 -- --card-latency 600
run reinit-2.0b   nabv1-card 2.0b 160 -- --card-latency 600 --link-down 30 70
run reinit-1.4b   nabv1-card 1.4b 160 -- --card-latency 600 --link-down 30 70
run absent-2.0b   nabv1-card 2.0b 60 V1CARD_ABSENT=1 -- --card-latency 600
run late-2.0b     nabv1-card 2.0b 60 -- --card-latency 1500
run late-1.4b     nabv1-card 1.4b 60 -- --card-latency 1500
run nolink-2.0b   nabv1-card 2.0b 60 V1CARD_FAULT=no-link-rid -- --card-latency 600
run baporder-1.4b nabv1-card 1.4b 60 V1CARD_FAULT=bap-order -- --card-latency 600
wait

bad=0
judge() {   # judge NAME EXPECT [--back-ms MS]
  name=$1 want=$2; shift 2
  got=$(python3 "$HERE/card-judge.py" "$OUT/$name.log" "$OUT/$name.warren" "$@" || true)
  case "$got" in "$want"*) mark=ok ;; *) mark=WRONG; bad=1 ;; esac
  printf '%-14s want %-4s got %s  [%s]\n' "$name" "$want" "$got" "$mark"
}
judge witness-2.0b  PASS
judge witness-1.4b  PASS
judge design-2.0b   PASS
judge design-1.4b   PASS
judge edge-2.0b     PASS
judge edge-1.4b     PASS
judge relink-2.0b   PASS --back-ms 50000
judge relink-1.4b   PASS --back-ms 50000
judge reinit-2.0b   PASS --back-ms 100000 --resets 3
judge reinit-1.4b   PASS --back-ms 100000 --resets 3
judge boot-2.0b     PASS
judge boot-1.4b     PASS
judge absent-2.0b   FAIL
judge late-2.0b     FAIL
judge late-1.4b     FAIL
judge nolink-2.0b   FAIL
judge baporder-1.4b FAIL
grep -h "card: .* reads" "$OUT"/design-*.log || true
if [ $bad = 0 ]; then echo "PROOF card: Violet's 2.0b and 1.4b join, take DHCP, resolve and poll through the card's logic; every control fails ($OUT)"
else echo "FAIL: a run did not end as expected ($OUT)"; exit 1; fi
