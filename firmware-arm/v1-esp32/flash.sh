#!/bin/sh
# The bridge's first flash, by USB (the next ones go through its page).
#
#   ./flash.sh [out|out-bench] [PORT]     PORT: /dev/ttyACM0 by default
#
# esptool in a container (Alpine); the ESP32-C3's USB port is its own
# USB-Serial-JTAG, so no driver and no button: esptool resets it into its
# ROM loader. If it does not answer, hold BOOT while pressing RESET, then
# run this again. The user needs the port (group dialout, or uucp).
set -eu
cd "$(dirname "$0")"
DIR=${1:-out}
PORT=${2:-/dev/ttyACM0}
[ -f "$DIR/v1-bridge.bin" ] || { echo "no $DIR/v1-bridge.bin: ./build.sh first" >&2; exit 1; }
[ -e "$PORT" ] || { echo "$PORT: not there (is the board plugged in? ls /dev/ttyACM*)" >&2; exit 1; }
podman run --rm --device "$PORT" --group-add keep-groups --security-opt label=disable \
  -v "$PWD/$DIR":/img:ro,z docker.io/library/python:3.13-alpine sh -c "
  pip install -q --root-user-action=ignore esptool==4.8.1 >/tmp/pip.log 2>&1 || { tail -5 /tmp/pip.log; echo 'esptool could not be installed (network?)'; exit 1; }
  esptool.py --chip esp32c3 --port $PORT --baud 460800 write_flash -z \
    0x0 /img/bootloader.bin 0x8000 /img/partition-table.bin 0xf000 /img/ota_data_initial.bin 0x20000 /img/v1-bridge.bin"
