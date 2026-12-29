#!/bin/sh
# A blocked ear on the native firmware, on a 1.4b (brown-out reset on),
# served by the Terrier's real code with sounds queued (Lazare, 2026-12-20:
# its right ear's gears out of place; the stall current restarts a 1.4b in
# about 200 ms).
#
#   tools/v1-native-blocked-ear-proof.sh --terrier <Terrier checkout> [OUTDIR]
#
# from firmware-arm/emulator, on a machine with podman. The image is built
# as build-rabbit.sh builds Lazare's (NO_EAR_DEMO, its own network and
# server) with the throwaway test key. The Terrier (tools/v1_warren.py via
# v1_terrier_snd.py, which adds the site's GET /vl/v1/snd) queues three
# sounds at the first poll and the ears at right 5, left 3; the emulator's
# right ear (0) does not turn (--stall 0 --brownout 200) and its serial
# flash takes 20 ms a page (--flash-busy 20, the AT45DB's tEP).
#
# PASS: no brown-out restart; the right ear given up as blocked, no push of
# its motor longer than 150 ms; eb=01 in the polls; the left ear at 3; every
# sound fetched played to the end (the Terrier drops a sound when it serves
# it: a restart in between loses it), three at least; the rabbit still
# polling at the end. Control: V1_FW_REF=97d5095 (the firmware before this) must FAIL.
#
# V1_FW_REF builds that git ref instead of the working tree; V1_SECONDS (150),
# V1_PORT (28191).
set -eu
cd "$(dirname "$0")/.."
[ "${1:-}" = --terrier ] || { echo "usage: $0 --terrier <Terrier checkout> [OUTDIR]"; exit 2; }
TERRIER=$(cd "$2" && pwd)
OUT=${3:-$(mktemp -d)}; mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd)
PORT=${V1_PORT:-28191}
SECS=${V1_SECONDS:-150}
EMU=$(pwd)
fail() { echo "FAIL: $*"; echo "logs in $OUT"; exit 1; }

echo "== build ${V1_FW_REF:-working tree}"
SRC="$OUT/src"; rm -rf "$SRC"; mkdir -p "$SRC"
if [ -n "${V1_FW_REF:-}" ]; then
  git -C .. archive "$V1_FW_REF" v1-native | tar -x -C "$SRC" --strip-components=1
else
  (cd ../v1-native && tar -c --exclude=out .) | tar -x -C "$SRC"
fi
podman build -q -t v1native-toolchain -f "$SRC/Containerfile" "$SRC" >/dev/null
podman run --rm -v "$SRC":/src:Z -w /src v1native-toolchain sh -c \
  "make clean >/dev/null && make loader app full APP_DEFS='-DSSID=\\\"Nabaztag\\\" -DSERVER_NAME=\\\"terrier.example.com\\\" -DNO_EAR_DEMO' && make size" \
  > "$OUT/build.log" 2>&1 || { tail -5 "$OUT/build.log"; fail "the firmware does not build"; }
grep -A2 '^app-30:' "$OUT/build.log" | tail -2
podman build -q -t nabaztag-v1 -f v1/Containerfile .. >/dev/null

mkdir -p "$OUT/fw" "$OUT/w"
cp "$SRC/out/18f6525/full.hex" "$OUT/fw/"
cp "$SRC/keys/test-rabbit.key" "$OUT/w/key"
cp tools/v1_terrier_snd.py "$OUT/w/"
# three seconds of a warbling tone, the kind of length the adoption code's
# sounds have (each a few seconds)
python3 - "$OUT/w/a.wav" <<'PY'
import math, struct, sys, wave
w = wave.open(sys.argv[1], "wb"); w.setnchannels(1); w.setsampwidth(2); w.setframerate(16000)
w.writeframes(b"".join(struct.pack("<h", int(12000 * math.sin(2 * math.pi * (300 + 200 * math.sin(i / 3000)) * i / 16000)))
                       for i in range(16000 * 3)))
PY

WNAME="v1be-$PORT"
podman rm -f "$WNAME" >/dev/null 2>&1 || true
trap 'podman rm -f "$WNAME" >/dev/null 2>&1 || true' EXIT
podman run -d --log-driver k8s-file --network host --name "$WNAME" -v "$TERRIER":/t:ro,z -v "$OUT/w":/w:z -w /t \
  docker.io/library/python:3.13-alpine sh -c "pip install -q -r requirements.txt >/dev/null 2>&1; \
  python3 -u /w/v1_terrier_snd.py /t --port $PORT --native 0019db00beef 25 /w/key \
  --service /w/a.wav --service /w/a.wav --service /w/a.wav --service-at 1 --ears 5 3 --after 2" >/dev/null
for _ in $(seq 1 90); do podman logs "$WNAME" 2>&1 | grep -q "serving the Terrier" && break; sleep 2; done
podman run --rm --log-driver none --network host -v "$OUT/fw":/img:z nabaztag-v1 --hex /img/full.hex --pic 6525 \
  --flash-chip 081 --flash /img/sf.bin --warren 127.0.0.1 --port80 "$PORT" --ssid Nabaztag \
  --seconds "$SECS" --oki-fifo 256 --flash-busy 20 --stall 0 --brownout 200 > "$OUT/emu.log" 2>&1 || true
podman logs "$WNAME" > "$OUT/warren.log" 2>&1 || true

L="$OUT/emu.log"; W="$OUT/warren.log"
resets=$(grep -ac 'brown-out:' "$L" || true)
starts=$(grep -ac 'p3.jsp.*st=00' "$W" || true)
longest=$(grep -a 'ear 0: motor stopped' "$L" | sed -E 's/.*after ([0-9]+) ms.*/\1/' | sort -n | tail -1)
pushes=$(grep -ac 'ear 0: motor forward' "$L" || true)
fetched=$(grep -ac 'snd /vl/v1/snd.* -> 200' "$W" || true)
played=$(grep -ac 'uart: oki: done' "$L" || true)
last=$(grep -a 'uart: poll [0-9]* done' "$L" | tail -1 | sed -E 's/^\[ *([0-9]+) ms\].*/\1/')
grep -a 'brown-out:\|uart: ear\|uart: ears' "$L" | head -8 | sed -E 's/^/   /'
echo "   brown-out restarts $resets, starts (st=00) $starts; right ear: $pushes pushes, longest ${longest:-none} ms;" \
     "sounds fetched $fetched, played to the end $played; last poll at ${last:-never} ms of ${SECS} s"
[ "$resets" = 0 ] || fail "the blocked ear restarted the rabbit $resets times"
grep -aq 'uart: ear 0 blocked' "$L" || fail "the right ear was never given up as blocked"
[ "${longest:-999}" -le 150 ] || fail "a push of the blocked ear lasted ${longest} ms"
grep -aq 'p3.jsp.*&eb=01' "$W" || fail "no poll said eb=01"
grep -aq 'uart: ear 1 done at 3' "$L" || fail "the left ear did not reach 3"
[ "$fetched" -ge 3 ] && [ "$played" = "$fetched" ] || fail "$fetched sounds fetched (each taken out of the Terrier's queue), $played played to the end"
[ -n "$last" ] && [ "$last" -ge $(( (SECS - 30) * 1000 )) ] || fail "the rabbit stopped polling (last poll at ${last:-never} ms)"
echo "PASS v1-native-blocked-ear: no restart, the right ear left alone after $pushes pushes of at most ${longest} ms, all $played sounds fetched played, polling on ($OUT)"
