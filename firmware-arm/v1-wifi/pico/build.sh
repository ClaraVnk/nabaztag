#!/bin/sh
# Build the v1 card's firmware in the SDK container, and check that the bus
# side really sits in SRAM. From the repository root:
#
#   podman build -t v1-card-pico-sdk -f firmware-arm/v1-wifi/pico/Containerfile.sdk firmware-arm/v1-wifi/pico
#   podman run --rm -v "$PWD/firmware-arm/v1-wifi":/src:Z v1-card-pico-sdk sh /src/pico/build.sh
#
# Leaves pico/build/v1card.uf2 (drag it onto the Pico 2 W's RPI-RP2 drive,
# BOOTSEL held), prints the image's size and where each core-1 function is.
set -eu
B=/src/pico/build
cmake -S /src/pico -B $B -G Ninja >/dev/null
cmake --build $B
arm-none-eabi-size $B/v1card.elf
echo "core 1's functions (0x2xxxxxxx = SRAM, 0x1xxxxxxx = flash):"
arm-none-eabi-nm -C $B/v1card.elf | grep -E " (core1_bus|card_io_read|card_io_write|card_attr_read|card_attr_write)$"
bad=$(arm-none-eabi-nm $B/v1card.elf | grep -E " (core1_bus|card_io_read|card_io_write|card_attr_read|card_attr_write)$" | grep -v "^2" || true)
[ -z "$bad" ] || { echo "FAIL: a core-1 function in flash"; exit 1; }
# what core 1 calls, besides those: nothing in flash may be reached
arm-none-eabi-objdump -d $B/v1card.elf --section=.data 2>/dev/null | awk '/<core1_bus>:/,/^$/' | grep -oE "bl?\s+[0-9a-f]+ <[^>]+>" | sort -u
ls -la $B/v1card.uf2
echo "BUILD v1card.uf2 OK"
