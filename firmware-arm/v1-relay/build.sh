#!/bin/sh
# Builds the v1's Wi-Fi relay (an ESP32-C3) in its container: ESP-IDF
# v5.4.1 on Rocky (Containerfile, the same as v1-esp32's). Leaves in out/
# the merged image to write at 0x0 (v1-relay-full.bin, what ESP Web Tools or
# flash.sh writes) and the parts beside it.
#   sh firmware-arm/v1-relay/build.sh
set -eu
cd "$(dirname "$0")"
# Built once (about 2.5 GB); remove the image after changing the Containerfile.
podman image exists v1-relay-idf || podman build -q -t v1-relay-idf . >/dev/null
rm -rf out && mkdir -p out
podman run --rm -v "$PWD":/src:z -w /src v1-relay-idf sh -c '
  set -e
  rm -f sdkconfig sdkconfig.old
  idf.py -B /tmp/build build >/tmp/build.log 2>&1 || { grep -E "error|warning: " /tmp/build.log | head -40; tail -30 /tmp/build.log; exit 1; }
  grep -c "warning:" /tmp/build.log | sed "s/^/warnings: /"
  cp /tmp/build/v1-relay.bin /tmp/build/bootloader/bootloader.bin /tmp/build/partition_table/partition-table.bin out/
  cd /tmp/build && esptool.py --chip esp32c3 merge_bin -o /src/out/v1-relay-full.bin @flash_args >/dev/null
  # The guard on the path: ip4_input in lwIP must call it (relay_hooks.h).
  riscv32-esp-elf-objdump -d /tmp/build/v1-relay.elf | awk "/<ip4_input>:/,/^\$/" | grep -q relay_ip4_input \
    || { echo "ip4_input does not call relay_ip4_input: the hook is not compiled in"; exit 1; }
  echo "guard: ip4_input calls relay_ip4_input"
  idf.py -B /tmp/build size 2>/dev/null | grep -iE "total image size|binary size" || true
  rm -f /src/sdkconfig /src/sdkconfig.old'
ls -l out | awk 'NR > 1 { print "   " $5 " B  " $9 }'
