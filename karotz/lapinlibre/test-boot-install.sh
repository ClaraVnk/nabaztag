#!/bin/sh
# Patch 0012 run: the key's boot-install.sh, which init's first line runs once the Terrier's
# client has staged an update from the rabbit's page in /usr/etc/conf/os-update. Its paths point
# into a scratch folder and the install it starts is a stand-in autorun (it can succeed, which
# here ends the script as the reboot would, or stop before or after writing the flash); nothing
# else of it is changed.
#
#   karotz/lapinlibre/test-boot-install.sh
#
# Why (Terrier OS review, 2026-12-20): the page's update was installed while the daemons and the
# client ran, and a live install left Gengar with no Wi-Fi (2026-11-21). The whole boot, with
# the daemons running when the client stages, is firmware-arm/emulator/karotz/ota-live
# (OTA_STAGE=boot).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(sed -n 's/^ARG LL_REPO=//p' "$HERE/Containerfile")
COMMIT=$(sed -n 's/^ARG LL_COMMIT=//p' "$HERE/Containerfile")
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
git clone -q --filter=blob:none "$REPO" "$W/ll" && git -C "$W/ll" checkout -q "$COMMIT"
for p in "$HERE"/patches/*.patch; do git -C "$W/ll" apply "$p"; done
S=$W/ll/image/usbkey/boot-install.sh
fail() { echo "FAIL: $*"; exit 1; }
[ -f "$S" ] || fail "the key has no boot-install.sh"
grep -q 'boot-install.sh resume' "$W/ll/image/core/rootfs/linuxrc" || fail "linuxrc does not resume"
grep -q '"boot-install.sh"' "$W/ll/image/tools/image.py" || fail "image.py does not put it on the key"

T=$W/t
# A rabbit: its build, init's table with the client's line, the package and its autorun.
# fresh BUILD_RUNNING
fresh() {
    rm -rf "$T"; mkdir -p "$T/conf/os-update"
    echo "$1" > "$T/conf/lapinlibre_build_id"
    echo 0123456789abcdef > "$T/conf/os-update/build_id"
    : > "$T/conf/os-update/autorun"
    : > "$T/mounts"
    printf '::sysinit:/bin/sh /usr/etc/conf/os-update/boot-install.sh\n::once:/karotz/scripts/startup.sh\n::respawn:/karotz/bin/power\n' > "$T/inittab"
    sed -e "s#^P=/usr/etc/conf/os-update#P=$T/conf/os-update#" -e "s#^CONF=/usr/etc/conf#CONF=$T/conf#" \
        -e "s#^INITTAB=/usr/etc/inittab#INITTAB=$T/inittab#" -e "s#/proc/mounts#$T/mounts#" \
        -e "s#/dev/console#$T/console#" -e "s#mkdir -p /mnt/usbkey && mount --bind \"\$P\" /mnt/usbkey#true#" \
        -e "s#umount /mnt/usbkey#true#" \
        -e "s#(cd / \&\& /bin/bash /mnt/usbkey/autorun)#(cd / \&\& /bin/sh $T/autorun); [ -f $T/rebooted ] \&\& exit 0#" \
        "$S" > "$T/boot-install.sh"
    grep -q "$T/autorun" "$T/boot-install.sh" || fail "the stand-in autorun is not wired"
}
# The stand-in install: AUTORUN=ok (writes the flash, records the build, reboots),
# early (stops at its checks), late (stops after writing the flash).
autorun() {
    cat > "$T/autorun" <<SH
#!/bin/sh
echo run >> "$T/runs"
L=$T/conf/os-update/install-log.txt
case "$1" in
early) echo "x ERROR: MD5 checksum error: zImage" >> "\$L"; exit 1 ;;
late) echo "x Writing the kernel to mtd1" >> "\$L"; echo "x ERROR: unpacking usr.tar.gz into /usr failed" >> "\$L"; exit 1 ;;
ok) echo "x Writing the kernel to mtd1" >> "\$L"; cp "$T/conf/os-update/build_id" "$T/conf/lapinlibre_build_id"; touch "$T/rebooted"; exit 0 ;;
esac
SH
}
boot() { sh "$T/boot-install.sh" "$@"; rm -f "$T/rebooted"; }
runs() { [ -f "$T/runs" ] && wc -l < "$T/runs" | tr -d ' ' || echo 0; }
res() { cat "$T/conf/os-update/result" 2> /dev/null || echo none; }
line_gone() {
    ! grep -q boot-install "$T/inittab" && grep -q '^::once:/karotz/scripts/startup.sh$' "$T/inittab" &&
        grep -q '^::respawn:/karotz/bin/power$' "$T/inittab"
}

# 1. Staged, the install succeeds and reboots; the next start finds its build running.
fresh fedcba9876543210; autorun ok; touch "$T/conf/os-update/staged"
boot
[ "$(runs)" = 1 ] || fail "staged: the install did not run once"
line_gone || fail "staged: init's line not taken out, or the table damaged: $(cat "$T/inittab")"
[ ! -f "$T/conf/os-update/staged" ] || fail "staged: still staged"
grep -q 'daemons running: \[' "$T/conf/os-update/install-log.txt" || fail "staged: no daemons line"
boot resume
[ "$(res)" = installed ] || fail "after the reboot: $(res)"
[ ! -f "$T/conf/os-update/installing" ] || fail "after the reboot: still installing"
[ "$(runs)" = 1 ] || fail "after the reboot: installed twice"

# 2. Stopped at its checks: no second try.
fresh fedcba9876543210; autorun early; touch "$T/conf/os-update/staged"
boot
[ "$(res)" = "install 1" ] || fail "early: $(res)"
[ ! -f "$T/conf/os-update/installing" ] || fail "early: a second try is armed"
boot resume
[ "$(runs)" = 1 ] || fail "early: tried again"

# 3. Stopped after the flash: linuxrc tries once more, then gives up.
fresh fedcba9876543210; autorun late; touch "$T/conf/os-update/staged"
boot
[ "$(cat "$T/conf/os-update/installing")" = 1 ] || fail "late: no second try armed"
boot resume
[ "$(runs)" = 2 ] || fail "late: not tried again"
boot resume
[ "$(runs)" = 2 ] && [ "$(res)" = "gave up" ] || fail "late: $(runs) tries, $(res)"
[ ! -f "$T/conf/os-update/installing" ] || fail "late: still installing"

# 4. A USB stick at the start: its own install ran in linuxrc; the package waits.
fresh fedcba9876543210; autorun ok; touch "$T/conf/os-update/staged"
echo "/dev/uba1 /mnt/usbkey vfat rw 0 0" > "$T/mounts"
boot
[ "$(runs)" = 0 ] && [ "$(res)" = usbkey ] || fail "usbkey: $(runs) runs, $(res)"

# 5. Nothing staged (a power cut before the client wrote it): init's line goes, nothing runs.
fresh fedcba9876543210; autorun ok
boot
[ "$(runs)" = 0 ] || fail "unstaged: the install ran"
line_gone || fail "unstaged: init's line not taken out"

echo "PASS: staged -> installed once, init's line out, the table kept; a stop at the checks is not retried;" \
     "a stop after the flash is retried once by linuxrc; a stick or nothing staged installs nothing"
