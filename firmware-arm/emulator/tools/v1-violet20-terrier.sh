#!/bin/sh
# A v1 on Violet's own firmware served by the Terrier's real code, through a
# morning like the one an owner reported (2026-12-01, firmware 2.0): Violet's
# wait program, then four services' sounds in a row (the clock's two, the
# Advent tune, its line), then to sleep and awake. What the rabbit does is
# printed, not judged: for each sound the OKI's volume registers (63, 39,
# 45) and how much of it went out; the programs the rabbit says it runs
# (tc); every start (st=00), reset, watchdog or halt; the LEDs at the end.
#
#   tools/v1-violet20-terrier.sh --terrier <Terrier checkout> [OUTDIR]
#
# from firmware-arm/emulator, on a machine with podman. V1_FW=1.4b runs
# Lazare's firmware on its AT45DB081B instead of the 2.0b; V1_NIBBLES sets
# the rabbit's coding (adpcm2); V1_SLIDER the sound switch (0 silent,
# 1 normal, 2 loud: the default); V1_SECONDS the run's length (420), in
# real seconds (--realtime: the Terrier times its sounds);
# V1_ASLEEP / V1_AWAKE the polls it is put to sleep and woken at (22, 28);
# V1_PORT the warren's port (28175). V1_EMU_ARGS more emulator options
# (--stall 1: an ear that never turns, Lazare's, 2026-12-20). V1_NOSOUND=1 queues no sound; V1_EARS="R L"
# orders the ears at the second poll (the day's place, before the night's
# 0 0); V1_FAST=1 runs as fast as the emulator goes (no sound to time). The Terrier's tools/v1_warren.py takes
# --service, --asleep-at, --awake-at for this.
set -eu
cd "$(dirname "$0")/.."
[ "${1:-}" = --terrier ] || { echo "usage: $0 --terrier <Terrier checkout> [OUTDIR]"; exit 2; }
TERRIER=$(cd "$2" && pwd)
OUT=${3:-$(mktemp -d)}; mkdir -p "$OUT"
PORT=${V1_PORT:-28175}
SECS=${V1_SECONDS:-420}

podman build -q -t nabaztag-v1 -f v1/Containerfile .. >/dev/null
FW=; FWARGS=
if [ "${V1_FW:-2.0b}" = 1.4b ]; then
  FW="-v $(cd ../v1-icsp/dumps && pwd):/d:ro,z"
  FWARGS="--hex /d/violet-v1-1.4b.hex --flash-chip 081"
fi
# The four sounds, as WAV: two short ones, a 15 s tune (the Terrier cuts
# it), a 5 s line. Tones at half scale.
python3 - "$OUT" <<'PYEOF'
import math, struct, sys, wave
for name, secs, hz in (("clock1", 1.5, 880), ("clock2", 2.5, 660), ("tune", 15.0, 523), ("line", 5.0, 392)):
    with wave.open(f"{sys.argv[1]}/{name}.wav", "wb") as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(16000)
        w.writeframes(b"".join(struct.pack("<h", int(16000 * math.sin(2 * math.pi * hz * k / 16000)))
                               for k in range(int(secs * 16000))))
PYEOF
SOUNDS="--service /snd/clock1.wav --service /snd/clock2.wav --service /snd/tune.wav --service /snd/line.wav --service-at 4"
[ -z "${V1_NOSOUND:-}" ] || SOUNDS=
EARS="--after 999"
[ -z "${V1_EARS:-}" ] || EARS="--ears $V1_EARS --after 2"
RT=--realtime
[ -z "${V1_FAST:-}" ] || RT=
WNAME="v1v20-$PORT"
podman rm -f "$WNAME" >/dev/null 2>&1 || true
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT
podman run -d --rm --log-driver k8s-file --network host --name "$WNAME" -v "$TERRIER":/t:ro,z -v "$OUT":/snd:ro,z -w /t \
  docker.io/library/python:3.13-slim sh -c "pip install -q -r requirements.txt >/dev/null 2>&1; \
  python3 tools/v1_warren.py --port $PORT --violet-cold 0019db00beef $EARS \
  $SOUNDS \
  --asleep-at ${V1_ASLEEP:-22} --awake-at ${V1_AWAKE:-28} ${V1_NIBBLES:+--nibbles $V1_NIBBLES}" >/dev/null
sleep 30
echo "== $(date +%H:%M:%S) the rabbit starts"
# shellcheck disable=SC2086
podman run --rm --network host $FW nabaztag-v1 --warren 127.0.0.1 --port80 "$PORT" $FWARGS \
  --seconds "$SECS" $RT ${V1_EMU_ARGS:-} --slider-live --slider "${V1_SLIDER:-2}" --trace-oki --oki-fifo 256 > "$OUT/emu.log" 2>&1 || true
podman logs "$WNAME" > "$OUT/warren.log" 2>&1 || true
podman rm -f "$WNAME" >/dev/null 2>&1 || true

echo "== the polls and what the Terrier did"
grep -a 'v1-warren: \(poll\|service\|0019\)\|program .* sent\|asleep\|awake\|Violet' "$OUT/warren.log" | sed -E 's/^v1-warren: //; s#/vl/[A-Za-z]*/p3.jsp\?sn=[0-9A-F]*&##' | cut -c1-150
echo "== each answer's bytes (191: the interval and the parameters; 3 781: Violet's wait program without its clip)"
grep -a 'port 80 closed by the warren' "$OUT/emu.log" | sed -E 's/^\[ *([0-9]+) ms\].* ([0-9]+) bytes down/\1ms:\2/' | tr '\n' ' '; echo
echo "== the sounds: the volume registers when each starts, and what went out"
grep 'oki: reg \(63\|39\|45\|35\|33\) <- \|oki: fifo of' "$OUT/emu.log" | grep -v 'reg 35 <- 03' | cut -c1-170
if [ -n "$SOUNDS" ]; then
  echo "== what an ADPCM2 decoder (the v1's chip: Lazare, 2026-11-30) makes of the first sound's bytes"
  awk 'f && /oki: reg 33 <- 00/ { exit } /oki: reg 33 <- 01/ { f = 1 } f' "$OUT/emu.log" | grep 'oki: reg 01 <- ' | sed -E 's/.*bytes //' | tr -d '\n' > "$OUT/first.hex"
  python3 - "$TERRIER" "$OUT/first.hex" "$OUT/clock1.wav" <<'PYEOF'
import math, struct, sys, wave
sys.path.insert(0, sys.argv[1])
from terrier import nabv1
got = nabv1.adpcm2_decode(bytes.fromhex(open(sys.argv[2]).read()))
with wave.open(sys.argv[3]) as w:
    src = struct.unpack("<%dh" % w.getnframes(), w.readframes(w.getnframes()))
m = min(len(got), len(src))
if not m:
    print("   no bytes went to the OKI"); sys.exit(0)
ma, mb = sum(got[:m]) / m, sum(src[:m]) / m
num = sum((a - ma) * (b - mb) for a, b in zip(got, src))
da = math.sqrt(sum((a - ma) ** 2 for a in got[:m])); db = math.sqrt(sum((b - mb) ** 2 for b in src[:m]))
print("   %d samples; likeness to the WAV served %.2f (1 = the same sound); mean level %d of +-16384 (0 = centred)"
      % (m, num / (da * db) if da and db else 0, ma))
PYEOF
fi
echo "== starts, resets, the ears"
grep -a 'watchdog\|reset\|halted\|ear [01]: motor \(stopped\|forward\|backward\)' "$OUT/emu.log" | cut -c1-140 | tail -40
echo "   polls with st=00: $(grep -ac 'poll .*st=00' "$OUT/warren.log")"
echo "== the last LEDs"
grep 'leds' "$OUT/emu.log" | tail -4
echo "== the last poll: $(grep -a 'v1-warren: poll' "$OUT/warren.log" | tail -1 | cut -c1-140)"
echo "logs: $OUT"
