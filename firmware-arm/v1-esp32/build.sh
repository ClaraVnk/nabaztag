#!/bin/sh
# Builds the v1's Wi-Fi bridge (an ESP32-C3) in its container: ESP-IDF
# v5.4.1 on Rocky (Containerfile). Leaves out/v1-bridge.bin (the image the
# bridge's own page takes, and the one to write at 0x20000) with the
# bootloader, the partition table and ota_data beside it.
#
#   ./build.sh            from firmware-arm/v1-esp32, on a machine with podman
#
# The first flash is by USB (README.md); the next ones from the page.
set -eu
cd "$(dirname "$0")"
podman build -q -t v1-esp32-idf . >/dev/null
rm -rf out && mkdir -p out
podman run --rm -v "$PWD":/src:z -w /src v1-esp32-idf sh -c '
  set -e
  idf.py -B /tmp/build build >/tmp/build.log 2>&1 || { tail -60 /tmp/build.log; exit 1; }
  cp /tmp/build/v1-bridge.bin /tmp/build/bootloader/bootloader.bin /tmp/build/partition_table/partition-table.bin /tmp/build/ota_data_initial.bin out/
  idf.py -B /tmp/build size 2>/dev/null | grep -i "total image size\|Total sizes\|Flash Code\|DRAM\|binary size" || true
  rm -f sdkconfig sdkconfig.old'
ls -l out | awk 'NR > 1 { print "   " $5 " B  " $9 }'
