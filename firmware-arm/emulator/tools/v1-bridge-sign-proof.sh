#!/bin/sh
# The v1 bridge's own updates take only images signed twice, Ed25519 and
# ML-DSA-65 (../../v1-esp32/main/sig.c, ota.c; 2026-12-21). In Espressif's
# QEMU for the ESP32-C3 (no Wi-Fi there): the bridge built as the proof's
# (build.sh --proof), image A running; a candidate offered on UART1 goes
# through ota.c, the path the bridge's page uses.
#   witness  B signed with the built-in keys: taken, and B runs
#   unsigned B as the build leaves it (what the page took until now): refused
#   other    B signed with other keys: refused
#   flipped  B signed, one byte of the image changed after: refused
#   ed-only  a good Ed25519 signature, ML-DSA-65's from other keys: refused
#   ml-only  a good ML-DSA-65 signature, Ed25519's from other keys: refused
# After each, the power cut and back (QEMU cold on the same flash): B runs
# after the witness, A after every refusal. PASS or FAIL.
#
#   tools/v1-bridge-sign-proof.sh      from firmware-arm/emulator, with podman
#                                      and OpenSSL 3.5 or later
set -eu
cd "$(dirname "$0")/../../v1-esp32"
OUT=$(mktemp -d)
fail() { echo "FAIL: $*"; exit 1; }
SIGN=tools/sign-bridge.py

python3 $SIGN keys "$OUT/k" >/dev/null && python3 $SIGN keys "$OUT/k2" >/dev/null
for t in A B; do
  BRIDGE_PUB="$OUT/k/bridge_pubkey.h" ./build.sh --proof $t > "$OUT/build-$t.log" 2>&1 \
    || { tail -30 "$OUT/build-$t.log"; fail "build $t"; }
done
grep -i "total image size\|binary size\|DRAM" "$OUT/build-A.log" | head -3 || true
B=out-proof-B/v1-bridge.bin
python3 $SIGN sign $B "$OUT/witness" --ed "$OUT/k/ed25519.pem" --ml "$OUT/k/mldsa65.pem"
cp $B "$OUT/unsigned"
python3 $SIGN sign $B "$OUT/other" --ed "$OUT/k2/ed25519.pem" --ml "$OUT/k2/mldsa65.pem"
cp "$OUT/witness" "$OUT/flipped"
python3 - "$OUT" <<'PY'
import sys
d = sys.argv[1]
f = bytearray(open(f"{d}/flipped", "rb").read()); f[-5000] ^= 1; open(f"{d}/flipped", "wb").write(f)
w = open(f"{d}/witness", "rb").read(); o = open(f"{d}/other", "rb").read()
open(f"{d}/ed-only", "wb").write(w[:72] + o[72:72 + 3309] + w[72 + 3309:])
open(f"{d}/ml-only", "wb").write(w[:8] + o[8:72] + w[72:])
PY

podman run --rm -v "$PWD":/b:z,ro -v "$OUT":/o:z -w /o v1-esp32-idf sh -c '
  esptool.py --chip esp32c3 merge_bin --fill-flash-size 4MB -o /o/flash-A.bin \
    0x0 /b/out-proof-A/bootloader.bin 0x8000 /b/out-proof-A/partition-table.bin \
    0xf000 /b/out-proof-A/ota_data_initial.bin 0x20000 /b/out-proof-A/v1-bridge.bin >/dev/null
  # the IDF'"'"'s own eFuses for QEMU: chip revision 0.3, the least this IDF builds for
  python3 -c "import sys; sys.path.insert(0, \"$IDF_PATH/tools\"); from idf_py_actions.qemu_ext import QEMU_TARGETS; open(\"/o/efuse.bin\", \"wb\").write(QEMU_TARGETS[\"esp32c3\"].default_efuse)"
  for c in witness unsigned other flipped ed-only ml-only; do
    cp /o/flash-A.bin /o/flash.bin; rm -f /o/u1.sock
    qemu-system-riscv32 -machine esp32c3 -display none -monitor none \
      -drive file=/o/flash.bin,if=mtd,format=raw \
      -drive file=/o/efuse.bin,if=none,format=raw,id=efuse \
      -global driver=nvram.esp32c3.efuse,property=drive,value=efuse \
      -global driver=timer.esp32c3.timg,property=wdt_disable,value=true \
      -global driver=esp32c3.gpio,property=strap_mode,value=0x08 \
      -serial file:/o/$c.log -serial unix:/o/u1.sock,server=on,wait=off & Q=$!
    python3 - /o $c <<"PY"
import os, re, socket, struct, sys, time
d, c = sys.argv[1:]
log = f"{d}/{c}.log"
def seen(pat):
    return os.path.exists(log) and re.search(pat, open(log, errors="replace").read())
def wait(pat, t):
    end = time.time() + t
    while time.time() < end:
        if seen(pat): return True
        time.sleep(0.2)
    return False
if not wait("proof: running A", 60): print(c, "A never ran"); sys.exit()
img = open(f"{d}/{c}", "rb").read()
s = socket.socket(socket.AF_UNIX); s.connect(f"{d}/u1.sock")
# a refused head stops the reading: the rest of the image is not waited for
s.settimeout(20)
try:
    s.sendall(struct.pack(">I", len(img)) + img)
except socket.timeout:
    pass
wait("proof: (?!running)", 120)
time.sleep(1)
PY
    kill $Q 2>/dev/null; wait $Q 2>/dev/null || true
    # Then the power cut and back: QEMU started cold on the same flash
    # (the proof build does not restart itself: QEMU'"'"'s warm restart
    # crashed B in early start-up, 2026-12-21, and the bootloader rolled
    # back to A; a real C3 restarting is to be seen on the bench).
    qemu-system-riscv32 -machine esp32c3 -display none -monitor none \
      -drive file=/o/flash.bin,if=mtd,format=raw \
      -drive file=/o/efuse.bin,if=none,format=raw,id=efuse \
      -global driver=nvram.esp32c3.efuse,property=drive,value=efuse \
      -global driver=timer.esp32c3.timg,property=wdt_disable,value=true \
      -global driver=esp32c3.gpio,property=strap_mode,value=0x08 \
      -serial file:/o/$c-cold.log & Q=$!
    i=0; until grep -aq "proof: running" /o/$c-cold.log 2>/dev/null || [ $i -ge 60 ]; do sleep 1; i=$((i + 1)); done
    kill $Q 2>/dev/null; wait $Q 2>/dev/null || true
  done'

for c in witness unsigned other flipped ed-only ml-only; do
  L="$OUT/$c.log"
  R=$(grep -a -o "proof: [a-zéèà' ]*" "$L" | grep -v running | head -1 || true)
  echo "== $c: ${R:-nothing}"; grep -a "sig:" "$L" | head -1 | sed 's/^/   /' || true
done
grep -aq "proof: taken" "$OUT/witness.log" || fail "witness: the signed image was not taken ($OUT)"
grep -aq "proof: running B" "$OUT/witness-cold.log" || fail "witness: B did not run after its update"
for c in unsigned other flipped ed-only ml-only; do
  grep -aq "proof: taken" "$OUT/$c.log" && fail "$c: taken"
  grep -aqE "proof: (ce fichier|signature refusée)" "$OUT/$c.log" || fail "$c: no refusal said ($OUT)"
  grep -aq "proof: running A" "$OUT/$c-cold.log" || fail "$c: A does not run after the refusal"
done
grep -a "Ed25519 good, ML-DSA-65 BAD" "$OUT/ed-only.log" >/dev/null || fail "ed-only: not refused by ML-DSA-65"
grep -a "Ed25519 BAD, ML-DSA-65 good" "$OUT/ml-only.log" >/dev/null || fail "ml-only: not refused by Ed25519"
echo "PASS v1-bridge-sign: signed image taken and run; unsigned, other keys, a byte changed, either signature alone refused ($OUT)"
