#!/bin/sh
# What a power cut leaves in the flash, at every step of the install's two writes, in the order
# autorun has (the kernel, mtd1, then the root filesystem, mtd2) and in the other one (a reviewer's
# suggestion, Terrier OS review 2026-12-20: mtd2 first, so that a cut leaves the old kernel).
#
#   karotz/lapinlibre/test-flash-order.sh
#
# LapinLibre's own install-lib.sh (with Terrier OS's patches) runs autorun's two write_partition
# lines against two files standing for mtd1 and mtd2; erase and nandwrite are stand-ins that,
# at the step chosen, stop halfway (the power cut). Each cut leaves mtd1 and mtd2 each "old",
# "new" or "torn" (erased or half written). Whether the rabbit then starts:
#   - a torn partition never starts (the bootloader has no checksum and no fallback,
#     karotz/kernel/FLASH-PLAN.md);
#   - 1.0.x to 1.0.y (Linux 6.1 both): old and new kernels boot either root filesystem;
#   - 0.x to 1.0 (2.6.32 to 6.1): 6.1 panics on the old ramdisk (karotz/kexec/flash-kernel,
#     "6.1 boots from the BIOS only on step 2's ramdisk"); 2.6.32 boots step 2's (FLASH-PLAN
#     step 2, kexec-proof.sh).
# It also runs the one stop the install makes on its own between the two writes: the kernel that
# does not read back twice, put back (patch 0011).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(sed -n 's/^ARG LL_REPO=//p' "$HERE/Containerfile")
COMMIT=$(sed -n 's/^ARG LL_COMMIT=//p' "$HERE/Containerfile")
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
git clone -q --filter=blob:none "$REPO" "$W/ll" && git -C "$W/ll" checkout -q "$COMMIT"
for p in "$HERE"/patches/*.patch; do git -C "$W/ll" apply "$p"; done
A=$W/ll/image/usbkey/autorun
L1=$(grep -n '^write_partition /dev/mtd1 ' "$A" | cut -d: -f1)
L2=$(grep -n '^write_partition /dev/mtd2 ' "$A" | cut -d: -f1)
[ -n "$L1" ] && [ -n "$L2" ] || { echo "FAIL: autorun's two writes not found"; exit 1; }
[ "$L1" -lt "$L2" ] && SHIPPED="mtd1 mtd2" || SHIPPED="mtd2 mtd1"
W1=$(sed -n "${L1}p" "$A" | sed -e 's#/tmp/zImage#$T/k.new#' -e 's#/dev/mtd1#$T/mtd1#')
W2=$(sed -n "${L2}p" "$A" | sed -e 's#/tmp/rootfs.img.gz#$T/r.new#' -e 's#/dev/mtd2#$T/mtd2#')

# run ORDER CUT [badk] -> "mtd1 mtd2 how" after a cut at step CUT (0: none). Steps: each erase
# and each write is two, a cut just before it and one halfway; badk: the kernel never reads back
# (0011's stop).
run() {
    T=$W/r; rm -rf "$T"; mkdir -p "$T"
    head -c 300000 /dev/urandom > "$T/k.old"; head -c 300000 /dev/urandom > "$T/k.new"
    head -c 500000 /dev/urandom > "$T/r.old"; head -c 500000 /dev/urandom > "$T/r.new"
    for m in 1 2; do head -c 600000 /dev/zero | tr '\0' '\377' > "$T/mtd$m"; done
    dd if="$T/k.old" of="$T/mtd1" conv=notrunc 2> /dev/null; dd if="$T/r.old" of="$T/mtd2" conv=notrunc 2> /dev/null
    sed -e "s#/sbin/nandwrite#nw#g" -e "s#/tmp/old-#$T/old-#g" "$W/ll/image/usbkey/install-lib.sh" > "$T/lib.sh"
    if [ "$1" = "mtd1 mtd2" ]; then first=$W1; second=$W2; else first=$W2; second=$W1; fi
    T=$T CUT=$2 BADK=${3:-} bash -c "
        . '$T/lib.sh' > /dev/null 2>&1 || true
        n=0
        LOG() { :; }
        ERROR() { echo stopped; exit 3; }
        step() { n=\$((n + 1)); [ \"\$n\" = \"\$CUT\" ]; }
        dev() { echo \"\$T/\${1##*/}\"; }
        erase_partition() {
            local d; d=\$(dev \"\$1\")
            if step; then echo cut; exit 9; fi
            if step; then head -c 300000 /dev/zero | tr '\\\\0' '\\\\377' | dd of=\"\$d\" conv=notrunc 2> /dev/null; echo cut; exit 9; fi
            head -c 600000 /dev/zero | tr '\\\\0' '\\\\377' > \"\$d\"
        }
        nw() { # -pm DEVICE FILE
            local d f; d=\$(dev \"\$2\"); f=\$3
            if [ -n \"\$BADK\" ] && [ \"\$f\" = \"\$T/k.new\" ]; then head -c 300000 /dev/urandom > \"\$T/junk\"; f=\$T/junk; fi
            if step; then echo cut; exit 9; fi
            if step; then head -c 100000 \"\$f\" | dd of=\"\$d\" conv=notrunc 2> /dev/null; echo cut; exit 9; fi
            dd if=\"\$f\" of=\"\$d\" conv=notrunc 2> /dev/null
        }
        read_back_ok() { cmp -s -n \"\$(wc -c < \"\$2\")\" \"\$2\" \"\$(dev \"\$1\")\"; }
        $first
        $second
        echo done
    " > "$T/how" 2>&1 || true
    s() { if cmp -s -n "$(wc -c < "$T/$2.old")" "$T/$2.old" "$T/$1"; then echo old
          elif cmp -s -n "$(wc -c < "$T/$2.new")" "$T/$2.new" "$T/$1"; then echo new; else echo torn; fi; }
    echo "$(s mtd1 k) $(s mtd2 r) $(tail -n 1 "$T/how")"
}
# starts K R TRANSITION -> yes/no
starts() {
    case "$1 $2" in *torn*) echo no; return ;; esac
    [ "$3" = 6.1-to-6.1 ] && { echo yes; return; }
    [ "$1 $2" = "new old" ] && echo no || echo yes
}
rows=; dead_s=; dead_o=
for order in "mtd1 mtd2" "mtd2 mtd1"; do
    dead61=0; dead0=0; cut=1
    while :; do
        r=$(run "$order" $cut); set -- $r
        [ "$3" = cut ] || break
        a=$(starts "$1" "$2" 6.1-to-6.1); b=$(starts "$1" "$2" 2632-to-6.1)
        [ "$a" = no ] && dead61=$((dead61 + 1)); [ "$b" = no ] && dead0=$((dead0 + 1))
        rows="$rows
  $order  cut at step $cut: mtd1 $1, mtd2 $2 -> starts: 1.0.x->1.0.y $a, 0.x->1.0 $b"
        cut=$((cut + 1))
    done
    set -- $(run "$order" 0 badk)
    rows="$rows
  $order  kernel never reads back (0011): mtd1 $1, mtd2 $2, install $3
  $order  cuts that leave a rabbit that never starts: $dead61 of $((cut - 1)) (1.0.x->1.0.y), $dead0 (0.x->1.0)"
    [ "$order" = "$SHIPPED" ] && { dead_s="$dead61 $dead0"; stop_s="$1 $2"; } || { dead_o="$dead61 $dead0"; stop_o="$1 $2"; }
done
echo "autorun writes: $SHIPPED$rows"
set -- $dead_s; s61=$1; s0=$2; set -- $dead_o; o61=$1; o0=$2
echo "shipped order: dead after $s61 (1.0.x->1.0.y) / $s0 (0.x->1.0) cuts, 0011's stop leaves: $stop_s"
echo "other order:   dead after $o61 (1.0.x->1.0.y) / $o0 (0.x->1.0) cuts, 0011's stop leaves: $stop_o"
# The verdict the README states: the same dead cuts for 1.0.x->1.0.y; the shipped order loses
# one more only between the writes of a 0.x->1.0 update; 0011's stop leaves the rabbit as it was.
[ "$s61" = "$o61" ] && [ "$stop_s" = "old old" ] || { echo "FAIL: not what patches/README.md says"; exit 1; }
echo "PASS: the order changes nothing on 1.0.x->1.0.y; the kernel's stop (0011) leaves old+old only in the shipped order"
