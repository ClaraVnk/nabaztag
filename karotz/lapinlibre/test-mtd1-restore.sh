#!/bin/sh
# Patch 0011 run: LapinLibre's own install-lib.sh (with Terrier OS's patches)
# writes the kernel into mtd1 and reads it back; when the read-back differs
# twice it puts back what mtd1 held and stops the install. write_partition
# runs against a 3 MiB file standing for mtd1; erase and nandwrite are stubs
# (an erase fills it with 0xFF, a write copies over its start, or writes
# garbage when told to fail); nothing else of it is changed.
#
#   karotz/lapinlibre/test-mtd1-restore.sh
#
# Why (Terrier OS review, 2026-12-20): twice different was logged and the
# install carried on, and the bootloader runs whatever mtd1 holds, with no
# checksum and no fallback: a rabbit that never boots again without a key.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(sed -n 's/^ARG LL_REPO=//p' "$HERE/Containerfile")
COMMIT=$(sed -n 's/^ARG LL_COMMIT=//p' "$HERE/Containerfile")
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
git clone -q --filter=blob:none "$REPO" "$W/ll" && git -C "$W/ll" checkout -q "$COMMIT"
for p in "$HERE"/patches/*.patch; do git -C "$W/ll" apply "$p"; done
grep -q 'write_partition /dev/mtd1 /tmp/zImage zImage keep' "$W/ll/image/usbkey/autorun" ||
    { echo "FAIL: autorun does not keep mtd1"; exit 1; }

# run NAME bad|good -> what the install said, and mtd1 afterwards in $W/NAME/mtd1
run() {
    T=$W/$1; mkdir -p "$T"
    head -c 3145728 /dev/zero | tr '\0' '\377' > "$T/mtd1"
    printf 'OLD KERNEL' | dd of="$T/mtd1" conv=notrunc 2> /dev/null
    head -c 100000 /dev/urandom > "$T/zImage"
    cat > "$T/nandwrite" <<SH
#!/bin/sh
# nandwrite -pm DEVICE FILE
if [ "$2" = bad ] && [ "\$3" = "$T/zImage" ]; then head -c 100000 /dev/urandom > "$T/junk"; f="$T/junk"; else f=\$3; fi
dd if="\$f" of="\$2" conv=notrunc 2> /dev/null
SH
    chmod +x "$T/nandwrite"
    sed -e "s#/sbin/nandwrite#$T/nandwrite#g" -e "s#/tmp/old-#$T/old-#g" \
        "$W/ll/image/usbkey/install-lib.sh" > "$T/lib.sh"
    bash -c "
        . '$T/lib.sh' > /dev/null 2>&1 || true
        LOG() { echo \"LOG: \$*\"; }
        ERROR() { echo \"ERROR: \$*\"; exit 3; }
        erase_partition() { head -c 3145728 /dev/zero | tr '\\\\0' '\\\\377' > \"\$1\"; }
        write_partition '$T/mtd1' '$T/zImage' zImage keep
        echo 'carried on'
    " 2>&1 || true
}
fail() { echo "FAIL: $*"; exit 1; }
good=$(run good good)
echo "$good" | grep -q 'read back from mtd1, identical' || fail "good: no identical read-back ($good)"
cmp -s -n 100000 "$W/good/zImage" "$W/good/mtd1" || fail "good: mtd1 is not the new kernel"
bad=$(run bad bad)
echo "$bad" | grep -q 'the previous one is back' || fail "bad: the old kernel was not put back ($bad)"
echo "$bad" | grep -q 'carried on' && fail "bad: the install carried on"
[ "$(head -c 10 "$W/bad/mtd1")" = "OLD KERNEL" ] || fail "bad: mtd1 does not hold the old kernel"
echo "PASS: a good write reads back identical; twice different puts the old kernel back and stops"
