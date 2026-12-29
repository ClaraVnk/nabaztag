#!/bin/sh
# Builds the v1's Wi-Fi bridge (an ESP32-C3) in its container: ESP-IDF
# v5.4.1 on Rocky (Containerfile). Leaves out/v1-bridge.bin (the image to
# write at 0x20000 by USB) with the bootloader, the partition table and
# ota_data beside it, and out/v1-bridge.signed, the one the bridge's own
# page takes (main/ota.c), when the signing keys are given.
# v1-bridge.elf is kept with them: the symbols of that very image, for gdb
# (../emulator/tools/v1_bridge_probe.py).
#
#   ./build.sh                      the rabbit's image, in out/
#   ./build.sh --bench HOST:PORT    the bench's (README.md, "On the bench"),
#                                   in out-bench/: the line on the USB port,
#                                   every connection to HOST:PORT
#   ./build.sh --proof TAG          the proof's (main.c OTA_PROOF), in
#                                   out-proof-TAG/: no Wi-Fi, an image taken
#                                   from UART1 (v1-bridge-sign-proof.sh)
#   ./build.sh --kx-proof HTTP PSK  the adoption key's proof, in out-kxproof/:
#                                   QEMU's Ethernet for the Wi-Fi, the warren's
#                                   two ports (v1-reborn-kx-proof.sh)
#   ./build.sh --kx-proof HTTP PSK VERSION
#                                   the same calling itself VERSION, in
#                                   out-kxproof-VERSION/ (v1-bridge-update-proof.sh)
#
# BRIDGE_PUB: the public keys built in (sign-bridge.py keys), the
# release's ../keys/bridge_pubkey.h by default. BRIDGE_ED and BRIDGE_ML:
# the private keys (PEM) to sign with, never in the repository (the CI's
# secrets for a release). OpenSSL 3.5 or later on this machine.
# REBORN_PUB: the PIC images' public keys (sign-bridge.py keys-pic), a pair
# apart from the bridge's; ../keys/reborn_pubkey.h by default. Without that
# file the bridge is built to refuse every PIC image.
#
# The first flash is by USB (flash.sh); the next ones from the page.
set -eu
cd "$(dirname "$0")"
OUT=out DEFS=""
case "${1:-}" in
  --bench)
    [ -n "${2:-}" ] || { echo "usage: $0 --bench HOST:PORT" >&2; exit 2; }
    OUT=out-bench DEFS="-DBENCH_HOST=${2%:*} -DBENCH_PORT=${2##*:}" ;;
  --proof)
    [ -n "${2:-}" ] || { echo "usage: $0 --proof TAG" >&2; exit 2; }
    OUT=out-proof-$2 DEFS="-DOTA_PROOF=1 -DPROOF_TAG=$2" ;;
  --kx-proof)
    [ -n "${3:-}" ] || { echo "usage: $0 --kx-proof HTTP_PORT PSK_PORT" >&2; exit 2; }
    OUT=out-kxproof DEFS="-DKX_PROOF=1 -DPROOF_HTTP_PORT=$2 -DPROOF_PSK_PORT=$3"
    [ -z "${4:-}" ] || { OUT=out-kxproof-$4; DEFS="$DEFS -DPROOF_VERSION=$4"; } ;;
esac
PUB=${BRIDGE_PUB:-../keys/bridge_pubkey.h}
[ -f "$PUB" ] || { echo "no public key file $PUB (sign-bridge.py keys, RUNBOOK)" >&2; exit 2; }
PICPUB=${REBORN_PUB:-../keys/reborn_pubkey.h}
[ -z "${REBORN_PUB:-}" ] || [ -f "$PICPUB" ] || { echo "no PIC public key file $PICPUB (sign-bridge.py keys-pic, RUNBOOK)" >&2; exit 2; }
podman build -q -t v1-esp32-idf . >/dev/null
rm -rf "$OUT" && mkdir -p "$OUT"
cp "$PUB" "$OUT/bridge_pubkey.h"
DEFS="$DEFS -DBRIDGE_PUBKEY_H=/fw/v1-esp32/$OUT/bridge_pubkey.h"
if [ -f "$PICPUB" ]; then
  cp "$PICPUB" "$OUT/reborn_pubkey.h"
  DEFS="$DEFS -DREBORN_PUBKEY_H=/fw/v1-esp32/$OUT/reborn_pubkey.h"
else
  echo "   no PIC public keys ($PICPUB): this bridge will refuse every PIC image"
fi
# the whole firmware-arm: sig.c builds ../upstream/tweetnacl and ../vendor/mldsa-native
podman run --rm -v "$PWD/..":/fw:z -w /fw/v1-esp32 -e OUT="$OUT" -e DEFS="$DEFS" v1-esp32-idf sh -c '
  set -e
  # a sdkconfig left by a failed build of the other flavour would win over its defaults
  rm -f sdkconfig sdkconfig.old
  idf.py -B /tmp/build $DEFS build >/tmp/build.log 2>&1 || { tail -60 /tmp/build.log; exit 1; }
  cp /tmp/build/v1-bridge.elf /tmp/build/v1-bridge.bin /tmp/build/bootloader/bootloader.bin /tmp/build/partition_table/partition-table.bin /tmp/build/ota_data_initial.bin "$OUT"/
  idf.py -B /tmp/build size 2>/dev/null | grep -i "total image size\|Total sizes\|Flash Code\|DRAM\|binary size" || true
  rm -f sdkconfig sdkconfig.old'
if [ -n "${BRIDGE_ED:-}" ] && [ -n "${BRIDGE_ML:-}" ]; then
  python3 tools/sign-bridge.py sign "$OUT/v1-bridge.bin" "$OUT/v1-bridge.signed" --ed "$BRIDGE_ED" --ml "$BRIDGE_ML"
  python3 tools/sign-bridge.py verify "$OUT/v1-bridge.signed" --pub "$PUB" >/dev/null
else
  echo "   not signed (BRIDGE_ED, BRIDGE_ML): the bridge's page will refuse this image"
fi
ls -l "$OUT" | awk 'NR > 1 { print "   " $5 " B  " $9 }'
