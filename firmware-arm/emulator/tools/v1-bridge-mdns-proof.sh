#!/bin/sh
# mDNS on the v1's Wi-Fi bridge (../../v1-esp32/main/mdns.c), proven on the
# bridge's own image in Espressif's QEMU for the ESP32-C3 (the build of
# v1-reborn-kx-proof.sh: its OpenCores Ethernet for the Wi-Fi).
#
#   announce  "nabaztag-xxxx.local" said to 224.0.0.251:5353 unasked, as
#             Naboot says "naboot.local"
#   asked     a resolver's question for that name answered; another name not
#   resolve   a server named "ha-addon.local" (a Home Assistant add-on's):
#             asked of the group, answered by the house's responder
#             (v1_mdns_house.py), then the adoption exchange, the session on
#             the key and the poll go to it
#   unknown   a .local name nobody has: the connection fails, said to the PIC
#   other     a name that is not .local is never asked of the group
#
# What stands for what: QEMU's user network carries nothing to or from a
# multicast group (measured: the bridge's announcement to 224.0.0.251 never
# left it). In this build only, the group is the machine QEMU runs on
# (10.0.2.2: ../../v1-esp32/CMakeLists.txt for lwIP's question, mdns.c for
# the bridge's own name), where the house's responder listens on 5353; the
# question of "asked" goes straight to the bridge's port 5353, forwarded.
# So the messages, their answers and what the bridge does with them are the
# real ones; the multicast itself, on a real Wi-Fi (an access point may
# hold it back), is not run here.
# PASS or FAIL.
#
#   tools/v1-bridge-mdns-proof.sh [OUT]      from firmware-arm/emulator, with podman
set -eu
cd "$(dirname "$0")/../../v1-esp32"
TOOLS=$(cd ../emulator/tools && pwd)
HTTP=28483 PSK=28484 W=v1-mdns-warren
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
podman run --rm --network container:$W -v "$PWD":/b:z,ro -v "$TOOLS":/t:z,ro -v "$OUT":/o:z -w /o v1-esp32-idf sh -c '
  esptool.py --chip esp32c3 merge_bin --fill-flash-size 4MB -o /o/flash-fresh.bin \
    0x0 /b/out-kxproof/bootloader.bin 0x8000 /b/out-kxproof/partition-table.bin \
    0xf000 /b/out-kxproof/ota_data_initial.bin 0x20000 /b/out-kxproof/v1-bridge.bin >/dev/null
  python3 -c "import sys; sys.path.insert(0, \"$IDF_PATH/tools\"); from idf_py_actions.qemu_ext import QEMU_TARGETS; open(\"/o/efuse.bin\", \"wb\").write(QEMU_TARGETS[\"esp32c3\"].default_efuse)"
  rm -f /o/house.log
  python3 /t/v1_mdns_house.py /o/house.log ha-addon.local=10.0.2.2 > /o/house.out 2>&1 &
  sleep 1
  python3 /t/v1_mdns_proof.py /o '$HTTP' /o/house.log' > "$OUT/cases.log" 2>&1 || R=$?
cat "$OUT/cases.log"
podman logs $W > "$OUT/warren.log" 2>&1 || true
[ $R -eq 0 ] || { echo "--- the house ---"; cat "$OUT/house.out" 2>/dev/null | tail -3; tail -5 "$OUT/house.log" 2>/dev/null; fail "see above ($OUT)"; }
for c in announce asked resolve unknown other; do
  grep -q "^ok $c:" "$OUT/cases.log" || fail "$c did not pass ($OUT)"
done
echo "PASS v1-bridge-mdns: the bridge's own name said and answered, a .local server found on the house's network and polled on the adoption key, no other name asked there ($OUT)"
