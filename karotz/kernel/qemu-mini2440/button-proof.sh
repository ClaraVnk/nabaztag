#!/bin/sh
# The head button gives an interrupt under 6.1, and the RT73 does PMF in
# software (nabaztag #302 and #301, 2026-12-03), in QEMU's S3C2440 as the
# Karotz. Run where podman is (the dev VM), from the repository root:
#
#   karotz/kernel/qemu-mini2440/button-proof.sh <dir>
#
# <dir> holds zImage (size.sh with EXTRA=/k/karotz-6.1-debug.config OUT=...)
# and rootfs.cramfs, as boot.sh. The head is held from power-up
# (MINI2440_HEAD_HELD, direct-boot.py) and released at 75 s: one rising edge
# on GPF0. The emulator's GPIO raises EINT0 only when GPFCON has the pin in
# EINT mode (bits 1:0 = 10), as the chip does; a pin left a plain input (00)
# by gpio-keys gives nothing, as on the rabbits of #302 (the flash kernel has
# no /dev/mem to read GPFCON: the count is the proof). PASS: no key_enter on
# GPF0's line, the release counted, nohwcrypt=Y. The kernel from before the
# fix (the witness, 2026-12-03) failed all three: "rabbit_button, key_enter",
# 0 -> 0, N.
set -eu
DIR=$(cd "${1:?a directory with zImage and rootfs.cramfs}" && pwd)
LOG="$DIR/button-proof.log"
podman run --rm -e MINI2440_MACH=1912 -e MINI2440_HEAD_HELD=75000 -v "$DIR":/k:ro,Z qemu-mini2440 sh -c '
  dd if=/dev/zero of=/tmp/nand.bin bs=2112 count=65536 2>/dev/null
  (sleep 60; echo; echo "mount -t proc proc /proc; mount -t sysfs sys /sys"
   echo "grep -E \"rabbit_button|key_enter\" /proc/interrupts | sed s/^/BEFORE-/"
   echo "cat /sys/module/rt73usb/parameters/nohwcrypt | sed s/^/NOHWCRYPT-/"
   sleep 25
   echo "grep -E \"rabbit_button|key_enter\" /proc/interrupts | sed s/^/AFTER-/"
   echo echo SHELL-OK) |
  timeout 110 ./arm-softmmu/qemu-system-arm -M mini2440 -no-reboot -nographic \
    -mtdblock /tmp/nand.bin -kernel /k/zImage -initrd /k/rootfs.cramfs \
    -append "console=ttySAC0,115200 root=/dev/ram0 rootfstype=cramfs ramdisk_size=8192 init=/bin/sh" 2>&1 |
  tr -d "\r"' > "$LOG" 2>&1 || true
grep -aE "^Linux version|head button|^BEFORE-|^AFTER-|^NOHWCRYPT-" "$LOG" || true
grep -qx "SHELL-OK" "$LOG" || { echo "FAIL: no shell ($LOG)"; exit 1; }
fails=0
! grep -aE "^(BEFORE|AFTER)-" "$LOG" | grep -q key_enter || { echo "FAIL: gpio-keys on GPF0's line"; fails=$((fails + 1)); }
b=$(sed -n 's/^BEFORE- *[0-9]*: *\([0-9]*\).*/\1/p' "$LOG" | head -1)
a=$(sed -n 's/^AFTER- *[0-9]*: *\([0-9]*\).*/\1/p' "$LOG" | head -1)
[ -n "$a" ] && [ "${a:-0}" -gt "${b:-0}" ] || { echo "FAIL: the release gave no interrupt ($b -> $a)"; fails=$((fails + 1)); }
grep -aqx "NOHWCRYPT-Y" "$LOG" || { echo "FAIL: rt73usb nohwcrypt not Y"; fails=$((fails + 1)); }
[ $fails -eq 0 ] || exit 1
echo "PASS: the head button's interrupt ($b -> $a), PMF in software ($LOG)"
