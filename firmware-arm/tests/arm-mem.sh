#!/bin/sh
# crypto/nab_mem.s (apply-mods step small_mem) run on an ARM7TDMI model:
# test_arm_mem.c's checks, then instructions executed against newlib's
# functions for the same workloads. Runs inside the cost harness's image
# (qemu-arm, arm-none-eabi-gcc and newlib; tools/cost/Containerfile):
#
#   podman run --rm -v $PWD/firmware-arm:/fw:Z -w /fw/tests localhost/nab-qemu sh arm-mem.sh
#
# CONTROL=1 breaks one instruction of a copy of the file first (memcpy's
# word loop counts 4 where it moves 8): the checks must then fail.
set -e
OUT=${OUT:-/tmp/arm-mem}; mkdir -p $OUT
F="-O1 -mthumb -mthumb-interwork -mcpu=arm7tdmi -ffreestanding -fno-builtin -Wall -Wextra -Werror"
ASM=../crypto/nab_mem.s
if [ -n "$CONTROL" ]; then
  awk '!done && /subs    r2, r2, #8/ { sub(/#8/, "#4"); done = 1 } { print }' $ASM > $OUT/broken.s
  cmp -s $ASM $OUT/broken.s && { echo "control: nothing was broken"; exit 2; }
  ASM=$OUT/broken.s
fi
arm-none-eabi-gcc $F -x assembler-with-cpp -c $ASM -o $OUT/nab_mem.o
arm-none-eabi-gcc $F -c test_arm_mem.c -o $OUT/test.o
arm-none-eabi-gcc $F -nostdlib -static -Wl,-e,_start -o $OUT/test.elf $OUT/test.o $OUT/nab_mem.o -lgcc
echo "== nab_mem.s on qemu-arm (arm7tdmi)$([ -n "$CONTROL" ] && echo ', broken on purpose')"
arm-none-eabi-size -A $OUT/nab_mem.o | awk '/^\.text\./ {printf "  %-8s %4d bytes\n", substr($1, 7), $2; t += $2} END {printf "  %-8s %4d bytes\n", "total", t}'
qemu-arm $OUT/test.elf
[ -n "$CONTROL" ] && exit 0

# Instructions, ours against newlib's (ARM state, as the image linked it:
# no -mthumb on the link line). 100 calls each; the loop around them is the
# same in both.
echo "== instructions for 100 calls, nab_mem.s / newlib"
n=1
for what in "memcpy 240 bytes, on words" "memcpy 240 bytes, off a word" "memcpy 16 bytes" \
            "memcmp 6 bytes, equal" "memset 240 bytes" "memmove 200 bytes up by 8" "memcpy 6 bytes, off a word"; do
  arm-none-eabi-gcc $F -Wno-unused -DCOUNT=$n -c test_arm_mem.c -o $OUT/count.o
  arm-none-eabi-gcc $F -nostdlib -static -Wl,-e,_start -o $OUT/ours.elf $OUT/count.o $OUT/nab_mem.o -lgcc
  arm-none-eabi-gcc -mcpu=arm7tdmi -mthumb-interwork -nostartfiles -static -Wl,-e,_start -o $OUT/newlib.elf $OUT/count.o -lc -lgcc
  a=$(qemu-arm -d in_asm,exec,nochain -D /dev/stderr $OUT/ours.elf 2>&1 >/dev/null | python3 ../tools/cost/count.py | sed -n 's/.*instructions \([0-9]*\).*/\1/p')
  b=$(qemu-arm -d in_asm,exec,nochain -D /dev/stderr $OUT/newlib.elf 2>&1 >/dev/null | python3 ../tools/cost/count.py | sed -n 's/.*instructions \([0-9]*\).*/\1/p')
  printf "  %-30s %8s / %8s\n" "$what" "$a" "$b"
  n=$((n + 1))
done
