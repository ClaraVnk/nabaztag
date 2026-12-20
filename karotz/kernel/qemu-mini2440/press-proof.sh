#!/bin/sh
# Three presses of the head open the setup network: the 6.1 kernel's
# /dev/rabbit_button and Terrier OS's hotspot.sh press, together, in QEMU's
# S3C2440 as the Karotz (nabaztag #302, #304, 2026-12-03). Run where podman
# is (the dev VM), from the repository root:
#
#   karotz/kernel/qemu-mini2440/press-proof.sh <dir>
#
# <dir> holds zImage (size.sh with EXTRA=/k/karotz-6.1-debug.config OUT=...),
# rootfs.cramfs (a Terrier OS package's rootfs.img.gz, gunzipped) and
# hotspot.sh, LapinLibre's with patches/ applied: its lines up to the press
# dispatch are typed into the shell, so the script under test is the one in
# the patches, not the rootfs's. The head (MINI2440_HEAD_PRESSES,
# direct-boot.py), from power-up:
#   82 s    a 5 ms bounce (under PRESS_MIN): nothing;
#   90 s    three taps of 150 ms, 400 ms apart: $RUN/wanted.
# press runs from ~65 s; its CPU (utime+stime and children's, 10 ms ticks)
# is read at 70 s and 88 s, while nobody presses. PASS: wanted written only
# after the three taps, and under 5% of the CPU while waiting.
set -eu
DIR=$(cd "${1:?a directory with zImage, rootfs.cramfs and hotspot.sh}" && pwd)
[ -f "$DIR/hotspot.sh" ] || { echo "no $DIR/hotspot.sh"; exit 1; }
LOG="$DIR/press-proof.log"
n=$(grep -n '^\[ "$1" = press \]' "$DIR/hotspot.sh" | cut -d: -f1)
[ -n "$n" ] || { echo "hotspot.sh has no press dispatch"; exit 1; }
sed -n "1,${n}p" "$DIR/hotspot.sh" > "$DIR/hs-press.sh"
podman run --rm -e MINI2440_MACH=1912 -e MINI2440_HEAD_PRESSES=82000:5,90000:150,90400:150,90800:150 \
    -v "$DIR":/k:ro,Z qemu-mini2440 sh -c '
  dd if=/dev/zero of=/tmp/nand.bin bs=2112 count=65536 2>/dev/null
  (sleep 58; echo
   echo "mount -t proc proc /proc; mount -t devtmpfs dev /dev; mount -t tmpfs tmp /var; mkdir -p /var/run /var/tmp"
   echo "mknod /dev/rabbit_button c 52 0"
   echo "cat > /var/tmp/hs.sh <<'"'"'HS_EOF'"'"'"; cat /k/hs-press.sh; echo HS_EOF
   echo "sh /var/tmp/hs.sh press > /dev/null 2>&1 & p=\$!; echo PRESS-PID-\$p"
   sleep 5; echo "awk '"'"'{print \"CPU1-\" \$14+\$15+\$16+\$17}'"'"' /proc/\$p/stat"
   sleep 18; echo "awk '"'"'{print \"CPU2-\" \$14+\$15+\$16+\$17}'"'"' /proc/\$p/stat"
   echo "ls /var/run/hotspot/wanted 2>/dev/null && echo WANTED-EARLY"
   sleep 10; echo "ls /var/run/hotspot/wanted 2>/dev/null && echo WANTED-YES"
   echo "kill \$p; echo SHELL-OK") |
  timeout 120 ./arm-softmmu/qemu-system-arm -M mini2440 -no-reboot -nographic \
    -mtdblock /tmp/nand.bin -kernel /k/zImage -initrd /k/rootfs.cramfs \
    -append "console=ttySAC0,115200 root=/dev/ram0 rootfstype=cramfs ramdisk_size=8192 init=/bin/sh" 2>&1 |
  tr -d "\r"' > "$LOG" 2>&1 || true
grep -aE "^Linux version|head events|head (pressed|released)|^PRESS-PID|^CPU[12]-|^WANTED-" "$LOG" || true
grep -qx "SHELL-OK" "$LOG" || { echo "FAIL: no shell ($LOG)"; exit 1; }
fails=0
c1=$(sed -n 's/^CPU1-//p' "$LOG" | head -1); c2=$(sed -n 's/^CPU2-//p' "$LOG" | head -1)
[ -n "$c1" ] && [ -n "$c2" ] && [ $((c2 - c1)) -lt 90 ] ||
    { echo "FAIL: press used $((${c2:-0} - ${c1:-0})) ticks in 18 s while waiting (5% is 90)"; fails=$((fails + 1)); }
! grep -aqx "WANTED-EARLY" "$LOG" || { echo "FAIL: wanted before the three taps (the bounce counted)"; fails=$((fails + 1)); }
grep -aqx "WANTED-YES" "$LOG" || { echo "FAIL: three taps gave no wanted"; fails=$((fails + 1)); }
[ $fails -eq 0 ] || exit 1
echo "PASS: three taps opened the setup network, $((c2 - c1)) ticks of CPU in 18 s of waiting ($LOG)"
