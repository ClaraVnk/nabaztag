#!/bin/sh
# A v1 with a dead ear on brown-out reset, served by the Terrier's real code
# (Lazare, 2026-12-20): its right ear motor stalls, the supply sags, the
# 1.4b's brown-out reset restarts it. The Terrier's homing turn at every
# start (2026-12-15) drove that ear again at each boot: a restart every ten
# seconds. Passes when the rabbit restarts at most twice in the run.
#
#   tools/v1-home-brownout-proof.sh --terrier <Terrier checkout> [OUTDIR]
#
# from firmware-arm/emulator, on a machine with podman. Control: a Terrier
# checkout before its fix (terrier #745) must FAIL. V1_SECONDS the run (120),
# V1_STALL the dead ear (0: the right one, as Lazare's), V1_BROWNOUT_MS how
# long the stalled motor runs before the reset (200), V1_PORT (28190).
set -eu
cd "$(dirname "$0")/.."
[ "${1:-}" = --terrier ] || { echo "usage: $0 --terrier <Terrier checkout> [OUTDIR]"; exit 2; }
TERRIER=$(cd "$2" && pwd)
OUT=${3:-$(mktemp -d)}; mkdir -p "$OUT"
PORT=${V1_PORT:-28190}
podman build -q -t nabaztag-v1 -f v1/Containerfile .. >/dev/null
WNAME="v1hb-$PORT"
podman rm -f "$WNAME" >/dev/null 2>&1 || true
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT
podman run -d --rm --log-driver k8s-file --network host --name "$WNAME" -v "$TERRIER":/t:ro,z -w /t \
  docker.io/library/python:3.13-slim sh -c "pip install -q -r requirements.txt >/dev/null 2>&1; \
  python3 tools/v1_warren.py --port $PORT --after 999" >/dev/null
sleep 30
podman run --rm --log-driver none --network host -v "$(cd ../v1-icsp/dumps && pwd):/d:ro,z" nabaztag-v1 \
  --warren 127.0.0.1 --port80 "$PORT" --hex /d/violet-v1-1.4b.hex --flash-chip 081 \
  --seconds "${V1_SECONDS:-120}" --stall "${V1_STALL:-0}" --brownout "${V1_BROWNOUT_MS:-200}" \
  > "$OUT/emu.log" 2>&1 || true
podman logs "$WNAME" > "$OUT/warren.log" 2>&1 || true
starts=$(grep -ac 'st=00' "$OUT/warren.log" || true)
resets=$(grep -ac 'brown-out:' "$OUT/emu.log" || true)
polls=$(grep -ac 'v1-warren: poll' "$OUT/warren.log" || true)
grep -a 'brown-out:\|ear [01]: motor' "$OUT/emu.log" | head -12
echo "starts (st=00) $starts, brown-out resets $resets, polls $polls ($OUT)"
[ "$starts" -ge 1 ] || { echo "FAIL: the rabbit never reached the Terrier"; exit 1; }
[ "$starts" -le 2 ] || { echo "FAIL: restarted $starts times: the homing drives the dead ear at every boot"; exit 1; }
echo "PASS: one homing, one restart at most, then it polls on"
