#!/bin/sh
# Builds the v1's Wi-Fi relay (an ESP32-C3) in its container: ESP-IDF
# v5.4.1 on Rocky (Containerfile, the same as v1-esp32's). Leaves in out/
# the merged image to write at 0x0 (v1-relay-full.bin, what ESP Web Tools or
# flash.sh writes) and the parts beside it.
#   sh firmware-arm/v1-relay/build.sh               the ESP32-C3 SuperMini
#   BOARD=xiao sh firmware-arm/v1-relay/build.sh    Seeed's XIAO ESP32C3, in
#                                                   out-xiao/ (v1-relay-xiao-full.bin)
# What a board changes is main/board.h, no more: the light's pin. Either
# image starts on the other board (same chip, same flash, same BOOT pin);
# it only blinks a pin that has no LED there.
set -eu
cd "$(dirname "$0")"
BOARD=${BOARD:-supermini}
case "$BOARD" in
  supermini) OUT=out NAME=v1-relay ;;
  xiao)      OUT=out-xiao NAME=v1-relay-xiao ;;
  *) echo "BOARD=$BOARD: supermini or xiao" >&2; exit 2 ;;
esac
# Built once (about 2.5 GB); remove the image after changing the Containerfile.
podman image exists v1-relay-idf || podman build -q -t v1-relay-idf . >/dev/null
rm -rf "$OUT" && mkdir -p "$OUT"
podman run --rm -v "$PWD":/src:z -w /src -e OUT="$OUT" -e NAME="$NAME" -e BOARD="$BOARD" v1-relay-idf sh -c '
  set -e
  rm -f sdkconfig sdkconfig.old
  idf.py -B /tmp/build -DRELAY_BOARD=$BOARD build >/tmp/build.log 2>&1 || { grep -E "error|warning: " /tmp/build.log | head -40; tail -30 /tmp/build.log; exit 1; }
  grep -c "warning:" /tmp/build.log | sed "s/^/warnings: /"
  cp /tmp/build/v1-relay.bin $OUT/$NAME.bin
  cp /tmp/build/bootloader/bootloader.bin /tmp/build/partition_table/partition-table.bin $OUT/
  # The ELF, for the symbols (../emulator/tools/v1-relay-board-proof.sh).
  cp /tmp/build/v1-relay.elf $OUT/$NAME.elf
  cd /tmp/build && esptool.py --chip esp32c3 merge_bin -o /src/$OUT/$NAME-full.bin @flash_args >/dev/null
  # The guard on the path: ip4_input in lwIP must call it (relay_hooks.h).
  riscv32-esp-elf-objdump -d /tmp/build/v1-relay.elf | awk "/<ip4_input>:/,/^\$/" | grep -q relay_ip4_input \
    || { echo "ip4_input does not call relay_ip4_input: the hook is not compiled in"; exit 1; }
  echo "guard: ip4_input calls relay_ip4_input"
  # The board asked for is the board built: its name is in the image, the
  # other one is not (a stale sdkconfig or a lost -D would build the default).
  for b in supermini xiao; do
    if [ $b = $BOARD ]; then strings /tmp/build/v1-relay.bin | grep -qx $b || { echo "the image does not say board $b"; exit 1; }
    else ! strings /tmp/build/v1-relay.bin | grep -qx $b || { echo "the image says board $b, $BOARD was asked"; exit 1; }; fi
  done
  echo "board: $BOARD"
  idf.py -B /tmp/build size 2>/dev/null | grep -iE "total image size|binary size" || true
  rm -f /src/sdkconfig /src/sdkconfig.old'
ls -l "$OUT" | awk 'NR > 1 { print "   " $5 " B  " $9 }'
