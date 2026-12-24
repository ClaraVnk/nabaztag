#!/usr/bin/env bash
# Does tools/mtl_opt.py change what a rabbit does? Every whole-rabbit scenario,
# twice: the bytecodes as built, then the same bytecodes through mtl_opt.py.
#
#   firmware-arm/emulator/tools/mtl-opt-proof.sh --elf <Nab.elf> --mode <naboot-x.y.z.w> \
#       [--hybrid <runtime.hybrid>] [--runtime podman]
#
# --mode is the release the Nab.elf was built as: the emulator is built with
# that mode's steps (tools/emu-steps.py --tree, EMU_TREE=1), so the C under
# the bytecode is that release's.
#
# The bootloader is lifted from the Nab.elf (tools/bootbc.py) and the runtime
# is the warren's .hybrid (nabaztag-violet/bootcode.hybrid by default); both
# go through the optimiser, so the boot VM's scenarios exercise the optimised
# bootloader AND the optimised runtime it downloads from plain_warren.py.
# The verdict: the same PASS/FAIL for every scenario and the same final state,
# in both runs. A scenario that needs a warren this script does not start
# (kx, TLS, a real Terrier) fails in both runs alike: that is the control.
#
# Clara, 2026-12-24: « update du langage métal pour l'améliorer et le
# durcir », step 1 (the optimiser) before step 2 (the VM).
set -euo pipefail
ELF="" ; MODE="" ; HYBRID="" ; RUNTIME=podman
while [ $# -gt 0 ]; do
  case "$1" in
    --elf)     ELF="$2"; shift 2 ;;
    --mode)    MODE="$2"; shift 2 ;;
    --hybrid)  HYBRID="$2"; shift 2 ;;
    --runtime) RUNTIME="$2"; shift 2 ;;
    -h|--help) sed -n '2,15p' "$0"; exit 0 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done
[ -n "$ELF" ] && [ -n "$MODE" ] || { echo "--elf <Nab.elf> and --mode <naboot-...> are required" >&2; exit 2; }
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
HYBRID=${HYBRID:-$ROOT/nabaztag-violet/bootcode.hybrid}
OUT=$(mktemp -d "${TMPDIR:-/tmp}/mtl-opt-proof.XXXXXX")
echo "== work in $OUT"

python3 -I "$HERE/bootbc.py" "$ELF" -o "$OUT/boot.bc"
cp "$HYBRID" "$OUT/runtime.hybrid"
python3 -I "$ROOT/firmware-arm/tools/mtl_opt.py" "$OUT/boot.bc" -o "$OUT/boot-opt.bc" --stats
python3 -I "$ROOT/firmware-arm/tools/mtl_opt.py" "$OUT/runtime.hybrid" -o "$OUT/runtime-opt.hybrid" --stats
for f in boot-opt.bc runtime-opt.hybrid; do
  python3 -I "$ROOT/firmware-arm/tools/mtl_dis.py" --check "$OUT/$f" >/dev/null
done

echo "== building the emulator image"
STEPS=$(python3 -I "$HERE/emu-steps.py" "$MODE" --tree)
"$RUNTIME" build -q --build-arg "MOD_STEPS=$STEPS" --build-arg EMU_TREE=1 -t mtl-opt-proof -f "$ROOT/firmware-arm/emulator/Containerfile" "$ROOT" >/dev/null

cat > "$OUT/inside.sh" <<'EOF'
set -u
cd /build/emulator
make -s NABGCC=/build/nabgcc BYTECODE=/proof/runtime.hybrid vm >/dev/null && cp rabbit-vm /proof/vm
make -s NABGCC=/build/nabgcc BYTECODE=/proof/runtime-opt.hybrid vm >/dev/null && cp rabbit-vm /proof/vm-opt
make -s NABGCC=/build/nabgcc BYTECODE=/proof/boot.bc vm >/dev/null && cp rabbit-vm /proof/vm-boot
make -s NABGCC=/build/nabgcc BYTECODE=/proof/boot-opt.bc vm >/dev/null && cp rabbit-vm /proof/vm-boot-opt
# control twice: what the emulator changes from one run to the next by itself
for run in control control2 opt; do
  sfx=""; [ "$run" = opt ] && sfx="-opt"
  rt=/proof/runtime.hybrid; [ "$run" = opt ] && rt=/proof/runtime-opt.hybrid
  python3 tools/plain_warren.py --port 8080 --bytecode "$rt" >/proof/warren-$run.log 2>&1 &
  w=$!
  sleep 1
  tools/vm-check.sh --vm /proof/vm$sfx --boot-vm /proof/vm-boot$sfx > /proof/check-$run.txt 2>&1
  kill $w 2>/dev/null; wait $w 2>/dev/null
  rm -rf /proof/logs-$run; cp -r obj/logs /proof/logs-$run; rm -rf obj/logs
done
EOF
"$RUNTIME" run --rm -v "$OUT":/proof:Z mtl-opt-proof bash /proof/inside.sh

for r in control control2 opt; do
  echo "== $r: $(grep -c '^PASS' "$OUT/check-$r.txt") PASS, $(grep -c '^FAIL' "$OUT/check-$r.txt") FAIL, $(grep -c '^SKIP' "$OUT/check-$r.txt") SKIP"
done
# Transcripts without their clock (the [ms] stamps) and the gateway's
# ephemeral ports: the same events in the same order, or not.
strip() { sed -E 's/^X?\[ *[0-9]+ ms\] //; s/:[0-9]{4,5}\b/:PORT/g' "$1"; }
alike() {
  local n=0 f
  for f in "$OUT/logs-$1"/*.log; do
    cmp -s <(strip "$f") <(strip "$OUT/logs-$2/$(basename "$f")") && n=$((n + 1))
  done
  echo "$n"
}
total=$(ls "$OUT/logs-control" | wc -l)
echo "== transcripts with the same events: control/control2 $(alike control control2)/$total, control/opt $(alike control opt)/$total"
verdicts() { grep -E '^(PASS|FAIL|SKIP)' "$1"; }
diff <(verdicts "$OUT/check-control.txt") <(verdicts "$OUT/check-control2.txt") >"$OUT/noise.diff" \
  || { echo "== the control does not repeat itself: no verdict can be drawn"; cat "$OUT/noise.diff"; exit 1; }
if diff <(verdicts "$OUT/check-control.txt") <(verdicts "$OUT/check-opt.txt") >"$OUT/verdicts.diff"; then
  echo "== SAME verdict and final state for every scenario"
  exit 0
fi
echo "== DIFFERENT (control < > optimised):"
cat "$OUT/verdicts.diff"
exit 1
