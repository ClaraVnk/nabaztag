#!/usr/bin/env bash
# Does apply-mods' vm_verify refuse a broken runtime, and only a broken one?
#
#   firmware-arm/emulator/tools/vm-verify-proof.sh --elf <Nab.elf> --mode <naboot-x.y.z.w> \
#       [--hybrid <runtime.hybrid>] [--runtime podman]
#
# Two emulators of the same release (--mode, as mtl-opt-proof.sh): its steps
# without vm_verify (control) and with it (fix), both running the bootloader
# lifted from the Nab.elf. A mode that carries the step has it taken out of
# the control (naboot-1.2.1.9, 2026-12-29).
#   1. every whole-rabbit scenario, the real runtime: the same verdict and
#      final state under both (vm_verify refuses nothing that runs today);
#   2. scenarios/vm/boot-open.txt once for each bytecode tools/mtl_mutate.py
#      breaks (one rule each), served by plain_warren.py: the fix must
#      restart with reason 7 before the runtime runs; what the control does
#      with the same bytes is printed beside it;
#   3. the same boot with every other runtime this repository ships or
#      vendors (the TLS and HTTPS ones a Naboot is served, OpenJabNab's,
#      Violet's): never refused, the same final state as the control. A
#      stable image meets them all (2026-12-29).
#
# Clara, 2026-12-24: « update du langage métal pour l'améliorer et le
# durcir », step 2.
set -euo pipefail
ELF="" ; MODE="" ; HYBRID="" ; RUNTIME=podman
while [ $# -gt 0 ]; do
  case "$1" in
    --elf)     ELF="$2"; shift 2 ;;
    --mode)    MODE="$2"; shift 2 ;;
    --hybrid)  HYBRID="$2"; shift 2 ;;
    --runtime) RUNTIME="$2"; shift 2 ;;
    -h|--help) sed -n '2,24p' "$0"; exit 0 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done
[ -n "$ELF" ] && [ -n "$MODE" ] || { echo "--elf <Nab.elf> and --mode <naboot-...> are required" >&2; exit 2; }
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
HYBRID=${HYBRID:-$ROOT/nabaztag-violet/bootcode.hybrid}
OUT=$(mktemp -d "${TMPDIR:-/tmp}/vm-verify-proof.XXXXXX")
echo "== work in $OUT"
python3 -I "$HERE/bootbc.py" "$ELF" -o "$OUT/boot.bc"
cp "$HYBRID" "$OUT/runtime.hybrid"
python3 -I "$HERE/mtl_mutate.py" "$OUT/runtime.hybrid" "$OUT/broken"
mkdir -p "$OUT/shipped"
for f in nabaztag-violet/bootcode.tls nabaztag-violet/bootcode.https firmware/bootcode_hybrid.bin \
         nabaztag-violet/vendor/openjabnab/bootcode.ojn nabaztag-violet/vendor/openjabnab/bootcode.violet; do
  cp "$ROOT/$f" "$OUT/shipped/$(basename "$f" .bin).hybrid"
done

STEPS=$(python3 -I "$HERE/emu-steps.py" "$MODE" --tree | sed 's/,vm_verify//')
echo "== building the two emulator images"
for img in control fix; do
  steps=$STEPS; [ "$img" = fix ] && steps="$STEPS,vm_verify"
  "$RUNTIME" build -q --build-arg "MOD_STEPS=$steps" --build-arg EMU_TREE=1 -t "vm-verify-$img" \
    -f "$ROOT/firmware-arm/emulator/Containerfile" "$ROOT" >/dev/null
done

cat > "$OUT/inside.sh" <<'EOF'
set -u
img=$1
cd /build/emulator
grep -c loaderCheck /build/nabgcc/src/vm/vinterp.c > /proof/$img-has-check.txt || true
make -s NABGCC=/build/nabgcc BYTECODE=/proof/runtime.hybrid vm >/dev/null && cp rabbit-vm /proof/vm-$img
make -s NABGCC=/build/nabgcc BYTECODE=/proof/boot.bc vm >/dev/null && cp rabbit-vm /proof/vm-boot-$img
python3 tools/plain_warren.py --port 8080 --bytecode /proof/runtime.hybrid >/proof/warren-$img.log 2>&1 &
w=$!; sleep 1
tools/vm-check.sh --vm /proof/vm-$img --boot-vm /proof/vm-boot-$img > /proof/check-$img.txt 2>&1
kill $w 2>/dev/null; wait $w 2>/dev/null
rm -rf /proof/logs-$img; cp -r obj/logs /proof/logs-$img; rm -rf obj/logs
python3 mkconf.py --ssid Terrier --security open --server 127.0.0.1:8080/vl --ip 10.0.0.42 \
  --gateway 10.0.0.1 --dns 10.0.0.1 --login rabbit --password secret --xmpp-password nabaztagpass \
  -o /tmp/open.eeprom >/dev/null
mkdir -p /proof/broken-$img /proof/shipped-$img
for b in /proof/broken/*.hybrid /proof/shipped/*.hybrid; do
  n=$(basename "$b" .hybrid); d=$(basename "$(dirname "$b")")-$img
  python3 tools/plain_warren.py --port 8080 --bytecode "$b" >/dev/null 2>&1 &
  w=$!; sleep 1
  timeout 300 /proof/vm-boot-$img scenarios/vm/boot-open.txt --eeprom /tmp/open.eeprom \
    --warren 127.0.0.1 > /proof/$d/$n.log 2>&1
  echo "exit=$?" >> /proof/$d/$n.log
  kill $w 2>/dev/null; wait $w 2>/dev/null
done
exit 0    # the last wait is the warren's TERM (143), not a failure
EOF
for img in control fix; do
  "$RUNTIME" run --rm -v "$OUT":/proof:Z "vm-verify-$img" bash /proof/inside.sh "$img"
done

ok=1
echo "== vm_verify in the fix's interpreter: $(cat "$OUT/fix-has-check.txt"), in the control's: $(cat "$OUT/control-has-check.txt")"
verdicts() { grep -E '^(PASS|FAIL|SKIP)' "$1"; }
for img in control fix; do
  echo "== $img, real runtime: $(grep -c '^PASS' "$OUT/check-$img.txt") PASS, $(grep -c '^FAIL' "$OUT/check-$img.txt") FAIL"
done
if diff <(verdicts "$OUT/check-control.txt") <(verdicts "$OUT/check-fix.txt") >"$OUT/verdicts.diff"; then
  echo "== real runtime: SAME verdict and final state for every scenario"
else
  echo "== real runtime: DIFFERENT (control < > fix):"; cat "$OUT/verdicts.diff"; ok=0
fi
echo "== broken runtimes (fix | control):"
for f in "$OUT"/broken-fix/*.log; do
  n=$(basename "$f" .log); c="$OUT/broken-control/$n.log"
  what() {
    if grep -q 'processor reset (reason 7' "$1"; then echo "refused, restart (reason 7)"
    else echo "$(sed -n 's/^final state *//p' "$1" | head -1) $(grep -o 'processor reset (reason [0-9]*' "$1" | head -1) $(tail -1 "$1")"; fi
  }
  printf '  %-10s %-32s | %s\n' "$n" "$(what "$f")" "$(what "$c")"
  grep -q 'processor reset (reason 7' "$f" || ok=0
  if grep -q 'processor reset (reason 7' "$c"; then ok=0; fi
done
echo "== the other runtimes a rabbit is served (fix | control):"
for f in "$OUT"/shipped-fix/*.log; do
  n=$(basename "$f" .log); c="$OUT/shipped-control/$n.log"
  printf '  %-16s %-32s | %s\n' "$n" "$(what "$f")" "$(what "$c")"
  [ "$(what "$f")" = "$(what "$c")" ] || ok=0
  # a run that never fetched its runtime proves nothing about the check
  grep -q 'final state' "$c" || ok=0
  if grep -q 'processor reset (reason 7' "$f"; then ok=0; fi
done
[ "$ok" = 1 ] && { echo "== PASS"; exit 0; }
echo "== FAIL"; exit 1
