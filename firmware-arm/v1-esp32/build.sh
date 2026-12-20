#!/bin/sh
# Builds the v1's Wi-Fi bridge (an ESP32-C3) in its container: ESP-IDF
# v5.4.1 on Rocky (Containerfile). Leaves out/v1-bridge.bin (the image the
# bridge's own page takes, and the one to write at 0x20000) with the
# bootloader, the partition table and ota_data beside it.
#
#   ./build.sh                      the rabbit's image, in out/
#   ./build.sh --bench HOST:PORT    the bench's (README.md, "On the bench"),
#                                   in out-bench/: the line on the USB port,
#                                   every connection to HOST:PORT
#
# The first flash is by USB (flash.sh); the next ones from the page.
set -eu
cd "$(dirname "$0")"
OUT=out DEFS=""
if [ "${1:-}" = "--bench" ]; then
  [ -n "${2:-}" ] || { echo "usage: $0 --bench HOST:PORT" >&2; exit 2; }
  OUT=out-bench DEFS="-DBENCH_HOST=${2%:*} -DBENCH_PORT=${2##*:}"
fi
podman build -q -t v1-esp32-idf . >/dev/null
rm -rf "$OUT" && mkdir -p "$OUT"
podman run --rm -v "$PWD":/src:z -w /src -e OUT="$OUT" -e DEFS="$DEFS" v1-esp32-idf sh -c '
  set -e
  # a sdkconfig left by a failed build of the other flavour would win over its defaults
  rm -f sdkconfig sdkconfig.old
  idf.py -B /tmp/build $DEFS build >/tmp/build.log 2>&1 || { tail -60 /tmp/build.log; exit 1; }
  cp /tmp/build/v1-bridge.bin /tmp/build/bootloader/bootloader.bin /tmp/build/partition_table/partition-table.bin /tmp/build/ota_data_initial.bin "$OUT"/
  idf.py -B /tmp/build size 2>/dev/null | grep -i "total image size\|Total sizes\|Flash Code\|DRAM\|binary size" || true
  rm -f sdkconfig sdkconfig.old'
ls -l "$OUT" | awk 'NR > 1 { print "   " $5 " B  " $9 }'
