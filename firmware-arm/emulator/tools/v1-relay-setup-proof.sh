#!/bin/sh
# The relay sets a Nabaztag v1 up by itself (../../v1-relay, Clara,
# 2026-12-22: "le but c'est que les gens n'utilisent que le C3"): the
# relay's own code (main/ibss.c, main/v1setup.c, built for the host) against
# Violet's own firmware in setup mode, in the v1 emulator, its ad hoc cell
# as 802.11 frames (v1/air.c). No rabbit, no ESP32, no radio.
#
#   tools/v1-relay-setup-proof.sh          from firmware-arm/emulator, ~3 min
#
# Shown, on the 2.0b (Newbaztag's dump) and on the 1.4b (Lazare's):
#   1. the head held at power-on, the rabbit opens nabaztagXX; the relay
#      finds it, reads its page, writes its server and its network, reads
#      them back, starts it; the rabbit restarts on the relay's cell, takes
#      an address and asks for the Terrier's name; after a power cut too
#   2. the same with one frame in five lost and one in five repeated
#   3. control: the relay's frames with ToDS set (a station's to an access
#      point) are dropped by the card, and the rabbit keeps its settings
#   4. control: a rabbit that is not in setup mode is sent nothing
#
# Not shown: a radio. That esp_wifi_80211_tx puts these frames in the air
# and that a Prism card takes them is for a real C3 beside a real rabbit.
set -eu
cd "$(dirname "$0")/.."
OUT=$(mktemp -d)
podman build -q -t nabaztag-v1 -f v1/Containerfile .. >/dev/null

# run NAME "EMULATOR ARGS" "CFLAGS" HARNESS ARGS...: the emulator and the
# relay's set-up side by side in one container; leaves NAME.emu, NAME.relay
# and NAME.rc in $OUT.
run() {
  name=$1 emu=$2 cflags=$3; shift 3
  podman run --rm --network none -v "$(cd .. && pwd)":/w:ro,z -v "$OUT":/out:z --entrypoint sh nabaztag-v1 -c '
    name=$1 emu=$2 cflags=$3; shift 3
    gcc -std=gnu11 -Wall -Wextra -Werror -O1 $cflags -o /tmp/setup_air \
        /w/v1-relay/test/setup_air.c /w/v1-relay/main/ibss.c /w/v1-relay/main/v1setup.c || exit 1
    ./nabv1 $emu --air 47001 47002 > /out/$name.emu 2>&1 &
    sleep 0.5
    rc=0; /tmp/setup_air "$@" > /out/$name.relay 2>&1 || rc=$?
    echo $rc > /out/$name.rc
    wait' sh "$name" "$emu" "$cflags" "$@"
}
fail() { echo "FAIL: $*"; echo "   logs in $OUT"; exit 1; }
has() { grep -aq -- "$2" "$OUT/$1" || fail "$1: no \"$2\""; }
hasnot() { ! grep -aq -- "$2" "$OUT/$1" || fail "$1: \"$2\" should not be there"; }

for fw in 2.0b 1.4b; do
  HEX="--hex nabaztag.hex"
  [ $fw = 2.0b ] || HEX="--hex /w/v1-icsp/dumps/violet-v1-1.4b.hex --flash-chip 081"

  # 1. the set-up, then a power cut at 25 s: the settings are in its flash
  n=setup-$fw
  run $n "$HEX --press 0 1 --seconds 40 --power-cut 25" "" --find 20
  grep -a -E '^\+|^result|^air' "$OUT/$n.relay" | sed 's/^/   /'
  [ "$(cat "$OUT/$n.rc")" = 0 ] || fail "$n: the set-up ended $(cat "$OUT/$n.rc")"
  has $n.relay "page: Nabaztag $fw"
  has $n.relay 'read back: server terrier.cyberloutre.fr:80, network "terrier-ab12", open, DHCP: as written'
  has $n.relay 'the setup cell is gone'
  has $n.emu 'enable, port type 0 (IBSS), SSID "nabaztagEF"'
  [ "$(grep -ac 'enable, port type 1 (BSS), SSID "terrier-ab12"' "$OUT/$n.emu")" -ge 2 ] \
    || fail "$n: the rabbit did not join terrier-ab12 before and after the power cut"
  has $n.emu 'gw: DHCP acknowledge'
  has $n.emu 'gw: DNS terrier.cyberloutre.fr'
  hasnot $n.emu 'air: dropped'
  hasnot $n.emu 'watchdog'
  echo "PASS $fw: found, read, written, read back, started; the rabbit joins terrier-ab12 and asks for the Terrier"

  # 2. a bad air: one frame in five lost, one in five heard twice
  n=lossy-$fw
  run $n "$HEX --press 0 1 --seconds 75" "" --find 20 --lose 20 --repeat 20 --seed 7
  grep -a -E '^\+.*(end:|resent)|^air' "$OUT/$n.relay" | sed 's/^/   /'
  [ "$(cat "$OUT/$n.rc")" = 0 ] || fail "$n: the set-up ended $(cat "$OUT/$n.rc")"
  has $n.emu 'enable, port type 1 (BSS), SSID "terrier-ab12"'
  has $n.emu 'gw: DNS terrier.cyberloutre.fr'
  echo "PASS $fw: the same with 20 % of the frames lost and 20 % repeated"
done

# 3. control: a wrong 802.11 header must not pass
n=control-tods
run $n "--hex nabaztag.hex --press 0 1 --seconds 45" "-DIBSS_CONTROL_TODS" --find 20
[ "$(cat "$OUT/$n.rc")" != 0 ] || fail "$n: the set-up passed with ToDS set: the card's side checks nothing"
has $n.emu 'air: dropped, ToDS or FromDS set'
hasnot $n.emu 'SSID "terrier-ab12"'
echo "control OK: frames with ToDS set are dropped by the card ($(grep -a '^+.*end:' "$OUT/$n.relay" | sed 's/.*end: //; s/\. .*//'))"

# 4. control: no head held, no setup cell, nothing sent
n=control-no-setup
run $n "--hex nabaztag.hex --seconds 14" "" --find 8
[ "$(cat "$OUT/$n.rc")" = 11 ] || fail "$n: expected 'no rabbit in setup mode', got $(cat "$OUT/$n.rc")"
has $n.relay 'air: 0 frames sent'
hasnot $n.emu 'air: probe request'
echo "control OK: a rabbit that is not in setup mode is sent nothing"

echo "PROOF: the relay's own IBSS, ARP, TCP and set-up against Violet's 2.0b and 1.4b ($OUT)"
