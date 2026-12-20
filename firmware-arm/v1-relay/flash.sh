#!/bin/sh
# Writes the relay to an ESP32-C3 by USB: the merged image at 0x0.
#
#   sh firmware-arm/v1-relay/flash.sh [PORT]     PORT: /dev/ttyACM0 by default
#
# esptool in a container (Alpine). The C3's USB port is its own
# USB-Serial-JTAG: no driver, no button, esptool resets it into its ROM
# loader. If it does not answer, hold BOOT while plugging it in, then run
# this again. The user needs the port (group dialout, or uucp).
set -eu
cd "$(dirname "$0")"
PORT=${1:-/dev/ttyACM0}
[ -f out/v1-relay-full.bin ] || { echo "no out/v1-relay-full.bin: sh build.sh first" >&2; exit 1; }
[ -e "$PORT" ] || { echo "$PORT: not there (is the board plugged in? ls /dev/ttyACM*)" >&2; exit 1; }
podman run --rm --device "$PORT" --group-add keep-groups --security-opt label=disable \
  -v "$PWD/out":/img:ro,z docker.io/library/python:3.13-alpine sh -c "
  pip install -q --root-user-action=ignore esptool==4.8.1 >/tmp/pip.log 2>&1 || { tail -5 /tmp/pip.log; exit 1; }
  esptool.py --chip esp32c3 --port $PORT --baud 460800 write_flash -z 0x0 /img/v1-relay-full.bin"
