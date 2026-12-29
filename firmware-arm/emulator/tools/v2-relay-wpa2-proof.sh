#!/bin/bash
# A Nabaztag:tag (v2) behind the v1 relay's WPA2 cell (../../v1-relay, the
# option of 2026-12-23: a v2 on Naboot that a TP-Link mesh drops). No
# rabbit, no ESP32, no radio: what an emulator can hold of it, with a
# control for each part.
#
#   tools/v2-relay-wpa2-proof.sh                         part 1 alone, ~3 min
#   tools/v2-relay-wpa2-proof.sh --terrier <image> --bytecode <runtime.hybrid> \
#       --elf <Nab.elf> [--out <dir>] [--base N] [--emulator <image>] [--keep]
#                                                        parts 1 to 3, ~12 min
#
# A C3's radio is not emulated (Espressif's QEMU has no Wi-Fi, and the
# soft-AP's 802.11 is a closed library): there is no v2-to-C3 link to run.
# The nearest thing, each piece the real code of its side:
#
#   1. the handshake. Naboot's 802.11 stack (./rabbit, the 1.2.1.8 tree)
#      against hostapd 2.11's own authenticator (hostapd/hostapd_auth.c:
#      wpa_auth.c and wpa_auth_ie.c, the code ESP-IDF's soft-AP forked),
#      configured as the relay configures its cell: RSN, PSK, CCMP pairwise
#      and group, no PMF, behind an ESP32 soft-AP's b/g beacon. hostapd
#      writes the RSN element, judges the rabbit's association request,
#      checks its MICs with keys it derived alone, wraps the group key.
#      Then the same cell announcing PMF capable (an ESP32 soft-AP's
#      default, should disable_pmf_config be lost one day), and the rabbit
#      put out and back. Control: another key in the rabbit, hostapd must
#      refuse every message 2 and the rabbit never run.
#   2. the way out. A whole rabbit (rabbit-vm, Naboot 1.2.1.8's bootloader,
#      the runtime the Terrier serves) on that cell, its address by DHCP,
#      the Terrier by its name, and the gateway the relay's own guard.c and
#      dnsmsg.c (src/relaygw.c) with the option on; a real Terrier on its
#      real ports. Boot 1: the key exchange and the first XMPP session
#      (5222 or 5223, as the runtime chooses); the owner confirms; boot 2:
#      XMPP over TLS 1.3 PSK on 5223.
#   3. control: the same rabbit, the option off (a v1's relay): the pages
#      pass, XMPP is refused by the guard, and the Terrier never sees a
#      session.
#
# Not shown, and only a C3 beside a v2 will: the closed soft-AP's beacon
# and its answer to the v2's association request; rates, ACKs and range;
# the cell following the house's channel when the mesh moves the relay;
# the NAT under a v2's traffic; the boot over HTTPS (443) through the relay.
#
# The emulator image is built here (Containerfile, then Containerfile.hostapd)
# with Naboot 1.2.1.8's steps, as v2-relay-wpa2-emu, and removed at the end
# unless --keep or --emulator names one already built.
set -u
TERRIER= ; BYTECODE= ; ELF= ; OUT= ; BASE=${BASE:-23700} ; EMU= ; KEEP=
while [ $# -gt 0 ]; do
  case "$1" in
    --terrier) TERRIER=$2; shift 2 ;;
    --bytecode) BYTECODE=$2; shift 2 ;;
    --elf) ELF=$2; shift 2 ;;
    --out) OUT=$2; shift 2 ;;
    --base) BASE=$2; shift 2 ;;
    --emulator) EMU=$2; KEEP=1; shift 2 ;;
    --keep) KEEP=1; shift ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done
HERE="$(cd "$(dirname "$0")/.." && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"; OUT="$(cd "$OUT" && pwd)"
DOMAIN=terrier.warren.test
SSID=terrier-ab12
PSK=carotte-secrete
fails=0
pass() { echo "PASS $*"; }
fail() { echo "FAIL $*"; fails=$((fails + 1)); }
# check FILE PATTERN WHAT: the line must be in the log.
check() { if grep -aqE -- "$2" "$1"; then pass "$3"; else fail "$3 (no \"$2\" in $(basename "$1"))"; fi; }
# never FILE PATTERN WHAT: it must not.
never() { if grep -aqE -- "$2" "$1"; then fail "$3 (\"$2\" in $(basename "$1"))"; else pass "$3"; fi; }

if [ -z "$EMU" ]; then
  EMU=v2-relay-wpa2-emu
  echo "== building the emulator (Naboot 1.2.1.8's steps) and hostapd's authenticator"
  STEPS=$(python3 "$HERE/tools/emu-steps.py" naboot-1.2.1.8) || exit 2
  podman build -q -f "$HERE/Containerfile" --build-arg "MOD_STEPS=$STEPS" -t $EMU-base "$ROOT" > "$OUT/build.log" 2>&1 \
    && podman build -q -f "$HERE/Containerfile.hostapd" --build-arg BASE=localhost/$EMU-base -t $EMU "$HERE" >> "$OUT/build.log" 2>&1 \
    || { echo "FAIL the emulator image did not build: $OUT/build.log"; exit 1; }
fi

echo "== 1. the handshake: Naboot's 802.11 against hostapd's authenticator"
podman run --rm --network none -v "$HERE:/r:z,ro" -v "$OUT:/out:z" --entrypoint sh "$EMU" -c '
  cd /build/emulator
  for s in relay-wpa2 relay-wpa2-mfpc relay-wpa2-comes-back relay-wpa2-wrong-key; do
    ./rabbit /r/scenarios/hostapd/$s.txt > /out/$s.log 2>&1; echo $? > /out/$s.rc
  done'
for s in relay-wpa2 relay-wpa2-mfpc relay-wpa2-comes-back; do
  [ "$(cat "$OUT/$s.rc" 2>/dev/null)" = 0 ] && pass "$s: every assertion of the scenario" \
    || fail "$s: the scenario failed ($OUT/$s.log)"
done
L=$OUT/relay-wpa2.log
check "$L" "hostapd accepts the association request's RSN element" "hostapd takes the v2's association request (CCMP, PSK, no MFPC)"
check "$L" "hostapd: the four-way handshake is complete" "hostapd verified the MICs of messages 2 and 4: the port is open"
check "$L" "the group key is the one hostapd wrapped" "the rabbit unwrapped hostapd's group key"
check "$L" "^reached RUN +yes" "the rabbit is in RUN on the WPA2 cell"
L=$OUT/relay-wpa2-mfpc.log
check "$L" "hostapd: the four-way handshake is complete" "PMF announced capable (an ESP32's default): the v2 joins all the same"
check "$L" "the group key is the one hostapd wrapped" "PMF capable: the group key, past the IGTK in message 3"
check "$OUT/relay-wpa2-comes-back.log" "^handshakes done +2" "deauthenticated, the rabbit comes back: a second handshake, new keys"
L=$OUT/relay-wpa2-wrong-key.log
[ "$(cat "$OUT/relay-wpa2-wrong-key.rc" 2>/dev/null)" != 0 ] && pass "control: with another key the scenario fails" \
  || fail "control: the scenario passed with a wrong key"
check "$L" "hostapd: invalid MIC in msg 2/4" "control: hostapd refuses the MIC of message 2"
never "$L" "the four-way handshake is complete" "control: no handshake ever completes with a wrong key"
check "$L" "^reached RUN +no" "control: the rabbit never runs"

if [ -n "$TERRIER" ] && [ -n "$BYTECODE" ] && [ -n "$ELF" ]; then
  run() {  # run <dir> <xmpp-tls-proof arguments...>
    local d=$1; shift
    bash "$HERE/tools/xmpp-tls-proof.sh" --terrier "$TERRIER" --bytecode "$BYTECODE" --emulator "$EMU" --elf "$ELF" \
      --out "$OUT/$d" --base "$BASE" --domain $DOMAIN --private-net \
      --wifi "--ssid $SSID --psk $PSK --security wpa2" \
      --scenario1 scenarios/vm/relay-wpa2.txt --scenario scenarios/vm/relay-wpa2.txt "$@" > "$OUT/$d.out" 2>&1
  }
  RELAY="--relay $DOMAIN --gateway-ip 192.168.4.1 --lease-ip 192.168.4.2"

  echo "== 2. a whole v2 through the relay's guard, the option on (two boots, ~6 min)"
  run v2 --vm-args "$RELAY"
  V1=$OUT/v2/vm-1-pending.log; V2=$OUT/v2/vm-2-confirmed.log; T=$OUT/v2/terrier.log
  check "$V1" "hostapd: the four-way handshake is complete" "boot 1: on the WPA2 cell, by hostapd's handshake"
  check "$V1" "gw: DHCP acknowledge" "boot 1: an address by DHCP, under the pairwise and group keys"
  check "$V1" "relay: DNS $DOMAIN type 1: the Terrier's address" "boot 1: the relay's DNS answers the Terrier's name"
  check "$V1" "relay: TCP to 203\.0\.113\.80 port 80: passed" "boot 1: the guard passes the Terrier's pages (80)"
  check "$V1" "relay: TCP to 203\.0\.113\.80 port 522[23]: passed" "boot 1: the guard passes XMPP (5222 or 5223, as the runtime chooses)"
  check "$T" "kx: [0-9a-f]+ agreed" "boot 1: the key exchange reached the Terrier"
  check "$V2" "relay: TCP to 203\.0\.113\.80 port 5223: passed" "boot 2: the guard passes XMPP over TLS (5223)"
  check "$T" "TLS TLSv1\.3.*PSK identity" "boot 2: the Terrier took the rabbit's TLS 1.3 PSK session"
  check "$T" "bound and idle" "the rabbit bound its XMPP session on the Terrier"
  never "$V1" "relay: TCP to 203\.0\.113\.80 port [0-9]+: refused" "boot 1: nothing the v2 asks of the Terrier is refused"
  never "$V2" "relay: TCP to 203\.0\.113\.80 port [0-9]+: refused" "boot 2: nothing the v2 asks of the Terrier is refused"
  grep -ah "relay: .* packets passed" "$V1" "$V2" | sed 's/^\[ *[0-9]* ms\] /   /'
  echo "   refused on the way, and rightly (not the Terrier's):"
  grep -aoh "relay: [A-Z]* to .* port [0-9]*: refused$\|relay: DNS .*NXDOMAIN$" "$V1" "$V2" | sort | uniq -c | sed 's/^/   /' | head -8

  echo "== 3. control: the same v2, the option off (a v1's relay; one boot, ~3 min)"
  run v1guard --vm-args "$RELAY --relay-v1" --one-boot
  V1=$OUT/v1guard/vm-1-pending.log; T=$OUT/v1guard/terrier.log
  check "$V1" "relay: TCP to 203\.0\.113\.80 port 80: passed" "control: the pages still pass (80)"
  check "$V1" "relay: TCP to 203\.0\.113\.80 port 522[23]: refused" "control: the guard refuses XMPP with the option off"
  never "$V1" "relay: TCP to 203\.0\.113\.80 port 522[23]: passed" "control: no XMPP packet passes"
  never "$T" "bound and idle" "control: the Terrier never sees the rabbit's session"
else
  echo "== 2 and 3 skipped: they need --terrier, --bytecode and --elf (a whole rabbit against a real Terrier)"
fi

[ -z "$KEEP" ] && podman rmi -f $EMU $EMU-base >/dev/null 2>&1
echo "logs in $OUT"
if [ $fails -eq 0 ]; then echo "PASS v2-relay-wpa2"; else echo "FAIL v2-relay-wpa2: $fails check(s)"; exit 1; fi
