#!/usr/bin/env bash
# Two firmware builds, compared by their code rather than their bytes.
#
#   tools/cmp-builds.sh <a/Nab.elf> <b/Nab.elf> [image]
#
# Disassembles both with the image's arm-none-eabi-objdump (default
# nab-firmware-build, any image of firmware-arm/Dockerfile), drops the
# addresses and keeps the symbol names, and compares function by function.
# Written 2026-12-20 for the move from Debian to Rocky + Arm's toolchain:
# main's naboot-1.2.1.8 differs in 829 bytes, all of them the order of the
# linker's ARM/Thumb veneers and the branch offsets to them; this prints the
# byte count, the symbols whose address or size differ, and the functions
# whose code differs (expected: none but veneers).
set -eu
A=$(readlink -f "$1"); B=$(readlink -f "$2"); IMG=${3:-nab-firmware-build}
RUNTIME=${RUNTIME:-podman}
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
cp "$A" "$W/a.elf"; cp "$B" "$W/b.elf"
"$RUNTIME" run --rm -v "$W:/w:Z" "$IMG" sh -c '
  for f in a b; do
    arm-none-eabi-objcopy -O binary /w/$f.elf /w/$f.bin
    arm-none-eabi-nm -S /w/$f.elf | sort > /w/$f.nm
    arm-none-eabi-objdump -d --no-show-raw-insn /w/$f.elf | grep -v "file format" \
      | sed -E "s/^ *[0-9a-f]+:\t//; s/\b[0-9a-f]{7,8} </</g; /^\t\.\.\.$/d; /^$/d" > /w/$f.dis
  done'
echo "bytes: $(wc -c < "$W/a.bin") vs $(wc -c < "$W/b.bin"), $(cmp -l "$W/a.bin" "$W/b.bin" | wc -l) differ"
V='_from_thumb$|_from_arm$|_veneer$'
echo "symbols at another address or size (veneers aside):"
diff <(grep -vE "$V" "$W/a.nm") <(grep -vE "$V" "$W/b.nm") | grep '^[<>]' || echo "  none"
echo "functions whose code differs (veneers aside):"
python3 - "$W/a.dis" "$W/b.dis" "$V" <<'PY'
import re, sys
def blocks(p):
    out, cur = {}, None
    for l in open(p):
        m = re.match(r'^[0-9a-f]* ?<(.+)>:', l)
        if m: cur = m.group(1); out[cur] = []
        elif cur: out[cur].append(l)
    return out
a, b = blocks(sys.argv[1]), blocks(sys.argv[2])
v = re.compile(sys.argv[3])
bad = sorted(k for k in set(a) | set(b) if not v.search(k) and a.get(k) != b.get(k))
print("\n".join("  " + k for k in bad) or "  none")
print("veneers: %d vs %d, same set: %s" % (sum(map(bool, map(v.search, a))), sum(map(bool, map(v.search, b))),
      {k for k in a if v.search(k)} == {k for k in b if v.search(k)}))
sys.exit(1 if bad else 0)
PY
