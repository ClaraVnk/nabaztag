#!/bin/sh
# The set-up pages of the v1's Wi-Fi bridge (../../v1-esp32/main/portal.c):
# Naboot's pages for a v1, proven on the bridge's own image in Espressif's
# QEMU for the ESP32-C3 (the build of v1-reborn-kx-proof.sh: its OpenCores
# Ethernet for the Wi-Fi, main/proof_net.c). The pages are asked over HTTP
# through two forwarded ports, the PIC's line is spoken on UART1
# (v1_portal_proof.py), a warren stands for the server (v1_reborn_warren.py)
# and a proxy that writes down all it sees for a house's (v1_portal_proxy.py).
#
# What stands for what, since QEMU has no radio:
#   - "from the access point" is, in this build only, "came in on port 8080"
#     (portal.c, PROOF_AP_PORT); port 80 is the house's side. The real test,
#     the socket's own address being 192.168.4.1, is not run here.
#   - the networks heard are a list of proof_net.c's, not a scan.
#   - the fixed address is set on QEMU's Ethernet by the same settings.c.
#
#   read     the state, the adoption key's state, the log: French or English
#            by Accept-Language, Naboot's style sheet byte for byte
#   form     Naboot's sections in order, the networks with their security,
#            a name escaped, the show button, the upgrade page
#   house    a save, an image, the upgrade page from the house's side: 403
#   wifi     network, passphrase, serial number, HTTPS: kept across a cold start
#   pick     a network picked in the list; an empty passphrase keeps the old
#   bad      malformed forms: 400, nothing saved
#   static   DHCP off: the address set at the next start, pages and a poll
#            through it; on again
#   button   a new server, a proxy: refused until the PIC's 'P' (the head
#            button); then 'N' gives the PIC the server's name
#   proxy    a server with no kx.jsp: the poll through the proxy
#   terrier  a Terrier: kx.jsp, the session on the key, the key's state:
#            never through the proxy; the pages never show key or colours
#   tunnel   HTTPS through the proxy: CONNECT, then a TLS handshake
#   off      the proxy switched off
#   moved    adopted under one serial number, another typed on the page: the
#            Terrier is told inside the new session, with the first key's
#            HMAC, and drops the first rabbit's pending key; said once
#   stays    the same after the owner confirmed: nothing is said
# PASS or FAIL. The pages as served are left in the output directory
# (*.html), for tools/v1-bridge-portal-shots.sh.
#
#   tools/v1-bridge-portal-proof.sh [OUT]      from firmware-arm/emulator, with podman
set -eu
cd "$(dirname "$0")/../../v1-esp32"
TOOLS=$(cd ../emulator/tools && pwd)
PAGES=$(cd ../pages && pwd)
HTTP=28480 PSK=28481 PROXY=28482 W=v1-portal-warren
if [ -n "${1:-}" ]; then mkdir -p "$1"; OUT=$(cd "$1" && pwd); else OUT=$(mktemp -d); fi
chmod 755 "$OUT"
fail() { echo "FAIL: $*"; exit 1; }
cleanup() { podman rm -f $W >/dev/null 2>&1 || true; }
cleanup
trap cleanup EXIT

./build.sh --kx-proof $HTTP $PSK > "$OUT/build.log" 2>&1 || { tail -30 "$OUT/build.log"; fail "build"; }
grep "v1-bridge.bin" "$OUT/build.log" | tail -1 || true

podman run -d --name $W -v "$TOOLS":/t:z,ro docker.io/library/python:3.13-alpine sh -c \
  "pip install -q --root-user-action=ignore cryptography==49.0.0 2>/dev/null && exec python3 /t/v1_reborn_warren.py $HTTP $PSK" >/dev/null
i=0; until podman logs $W 2>&1 | grep -q "^v1_reborn_warren:" || [ $i -ge 90 ]; do sleep 1; i=$((i + 1)); done
podman logs $W 2>&1 | grep -q "^v1_reborn_warren:" || { podman logs $W 2>&1 | tail -5; fail "the warren did not start"; }

R=0
podman run --rm --network container:$W -v "$PWD":/b:z,ro -v "$TOOLS":/t:z,ro -v "$PAGES":/pages:z,ro -v "$OUT":/o:z -w /o v1-esp32-idf sh -c '
  esptool.py --chip esp32c3 merge_bin --fill-flash-size 4MB -o /o/flash-fresh.bin \
    0x0 /b/out-kxproof/bootloader.bin 0x8000 /b/out-kxproof/partition-table.bin \
    0xf000 /b/out-kxproof/ota_data_initial.bin 0x20000 /b/out-kxproof/v1-bridge.bin >/dev/null
  python3 -c "import sys; sys.path.insert(0, \"$IDF_PATH/tools\"); from idf_py_actions.qemu_ext import QEMU_TARGETS; open(\"/o/efuse.bin\", \"wb\").write(QEMU_TARGETS[\"esp32c3\"].default_efuse)"
  rm -f /o/proxy.log
  python3 /t/v1_portal_proxy.py '$PROXY' /o/proxy.log > /o/proxy.out 2>&1 &
  python3 /t/v1_portal_proof.py /o '$HTTP' '$PROXY' /pages' > "$OUT/cases.log" 2>&1 || R=$?
cat "$OUT/cases.log"
podman logs $W > "$OUT/warren.log" 2>&1 || true
[ $R -eq 0 ] || { echo "--- the proxy ---"; tail -10 "$OUT/proxy.log" 2>/dev/null; fail "see above ($OUT)"; }
for c in read form house wifi pick bad static button proxy terrier tunnel off moved stays; do
  grep -q "^ok $c:" "$OUT/cases.log" || fail "$c did not pass ($OUT)"
done
grep -q "kx.jsp\|:$PSK" "$OUT/proxy.log" && fail "the proxy saw the exchange or the session"
echo "PASS v1-bridge-portal: Naboot's pages for a v1 in French and English, every field saved and kept, nothing changed from the house's network, the server and the proxy only after the head button, the proxy never on the Terrier's path, the key and its colours never in a page, a rabbit left pending under a first serial number dropped on the bridge's proof ($OUT)"
