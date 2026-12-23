#!/bin/sh
# The native v1 firmware with its Wi-Fi through an ESP32 on the serial
# header J3 (v1-native `make LINK=esp`, ../v1-esp32), in the emulator: the
# card's driver and the IP stack are out of the PIC, a bridge on UART1
# opens the connections. The bridge here is the emulator's model (v1/esp.c)
# around the bridge's own protocol file (../v1-esp32/main/link.c); its
# sockets are this machine's, to the warren.
#   1. the two builds for the 18LF6525, card and bridge: what the bridge
#      build gives back of the flash and the RAM;
#   2. a clean line: the firmware polls the warren through the bridge,
#      fetches a 1.5 s sound and plays it; the next poll's sc= is three
#      times the file's CRC, the OKI's bytes are the file's, the PIC's
#      receiver never overran;
#   3. a bad line: an answer lost, an answer with a bit flipped, a command
#      with a bit flipped, all during the download: same sound, same CRC,
#      and the bridge's counters show the repeats;
#   4. the Wi-Fi gone for 25 s: the polls stop, and come back by themselves;
#   5. the bridge slow (40 ms an answer): still the same sound;
#   6. the PIC's own update through the bridge: the warren offers v31, the
#      image comes over the line, the loader installs it (its 9600 baud
#      on the bridge's line is noise the bridge drops) and v31 polls;
#   7. the witness: the card build, untouched by all this, still polls
#      through the emulator's card and gateway.
# PASS or FAIL.
#
#   tools/v1-esp32-proof.sh  from firmware-arm/emulator, on a machine with podman
#
# V1_PORT overrides the warren's port (28199).
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28199}
OUT=$(mktemp -d)
NATIVE=$(cd ../v1-native && pwd)
fail() { echo "FAIL: $*"; exit 1; }

echo "== 1. build: the card, then the bridge"
podman build -q -t v1native-toolchain -f "$NATIVE/Containerfile" "$NATIVE" >/dev/null
mkdir -p "$OUT/card" "$OUT/esp" "$OUT/t"
podman run --rm -v "$NATIVE":/src:z -w /src v1native-toolchain sh -c 'make clean >/dev/null && make' \
  > "$OUT/build-card.log" 2>&1 || { cat "$OUT/build-card.log"; fail "the card build does not build"; }
cp "$NATIVE/out/18f6525/full.hex" "$OUT/card/"
podman run --rm -v "$NATIVE":/src:z -w /src v1native-toolchain sh -c 'make clean >/dev/null && make LINK=esp && make app image APP_VERSION=31 LINK=esp >/dev/null' \
  > "$OUT/build-esp.log" 2>&1 || { cat "$OUT/build-esp.log"; fail "the bridge build does not build"; }
cp "$NATIVE/out/18f6525/full.hex" "$OUT/esp/"
cp "$NATIVE/out/18f6525/app-31.img" "$OUT/t/"
size_of() { sed -n '/^app-30:$/,$p' "$1" | grep -m1 "^$2 " | sed -E 's/^[a-z]+ ([0-9]+) .*/\1/'; }
CF=$(size_of "$OUT/build-card.log" flash); CR=$(size_of "$OUT/build-card.log" ram)
EF=$(size_of "$OUT/build-esp.log" flash); ER=$(size_of "$OUT/build-esp.log" ram)
# the application's room on the 18LF6525: 0x2000-0xBFFF
echo "   card:   app $CF B of 40960 flash, $CR B RAM"
echo "   bridge: app $EF B of 40960 flash, $ER B RAM: $((CF - EF)) B of flash and $((CR - ER)) B of RAM given back"
[ "$EF" -lt "$CF" ] || fail "the bridge build is not smaller"
podman build -q -t nabaztag-v1-native -f v1/Containerfile .. >/dev/null

cp tools/v1_native_warren.py "$OUT/t/"
python3 tools/violet-vasm/v1-audi.py 16000 1.5 "$OUT/t/tone.audi" >/dev/null
WANT=$(python3 -c 'import binascii, sys; print("%04X" % binascii.crc_hqx(open(sys.argv[1], "rb").read()[16:], 0xFFFF))' "$OUT/t/tone.audi")
WNAME="v1esp-$PORT"
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT

# run NAME DIR SECONDS [emulator options]: a fresh warren (WARREN: what it
# offers), one run
WARREN="--sound /t/tone.audi"
run() {
  name=$1; dir=$2; secs=$3; shift 3
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
  podman run -d --rm --log-driver k8s-file --network host --name "$WNAME" -v "$OUT/t":/t:ro,z \
    docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" $WARREN >/dev/null
  sleep 2
  rm -f "$OUT/$dir/sf.bin"
  podman run --rm --log-driver none --network host -v "$OUT/$dir":/img:z nabaztag-v1-native \
    --hex /img/full.hex --pic 6525 --flash-chip 081 --flash /img/sf.bin --warren 127.0.0.1 --port80 "$PORT" \
    --seconds "$secs" --slider 1 --mssp-strict --trace-oki --oki-fifo 256 "$@" > "$OUT/$name.log" 2>&1 || true
  podman logs "$WNAME" > "$OUT/$name-warren.log" 2>&1 || true
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
}

# sound NAME: the sound of that run was the file's, at every step
sound() {
  grep -q 'uart: oki: done' "$OUT/$1.log" || { grep 'uart:\|esp:' "$OUT/$1.log" | tail -20; fail "$1: the sound was not played ($OUT)"; }
  SC=$(grep -ao '&sc=[0-9A-F]*' "$OUT/$1-warren.log" | head -1 | cut -c5-)
  [ "$SC" = "$WANT$WANT$WANT" ] || fail "$1: sc=$SC, wanted three times $WANT"
  grep 'oki: reg 01 <- ' "$OUT/$1.log" | sed -E 's/.*bytes //' | tr -d '\n' > "$OUT/$1-oki.hex"
  python3 -c 'import sys; sys.exit(0 if bytes.fromhex(open(sys.argv[2]).read()) == open(sys.argv[1], "rb").read()[16:] else 1)' \
    "$OUT/t/tone.audi" "$OUT/$1-oki.hex" || fail "$1: the OKI's bytes are not the file's ($OUT)"
  grep -q 'receive overruns on the PIC 0$' "$OUT/$1.log" || fail "$1: the PIC's receiver overran"
  grep 'esp: .* frames from the PIC\|esp: .* connections' "$OUT/$1.log" | sed -E 's/^\[ *[0-9]+ ms\] /   /'
}
polls() { grep -c 'uart: poll [0-9]* done' "$OUT/$1.log" || true; }
at_ms() { grep -m1 "$2" "$OUT/$1.log" | sed -E 's/^\[ *([0-9]+) ms\].*/\1/'; }

echo "== 2. a clean line"
run clean esp 60 --esp
grep -q 'uart: esp: up, sn 0019db00beef' "$OUT/clean.log" || { grep 'uart:' "$OUT/clean.log" | tail; fail "the firmware never heard the bridge"; }
sound clean
grep -q ' 0 with a wrong CRC, 0 abandoned, 0 repeated' "$OUT/clean.log" || fail "clean: repeats on a clean line"
T0=$(at_ms clean 'uart: http: sound'); T1=$(at_ms clean 'uart: sound: in')
echo "   $(polls clean) polls answered; the sound ($(($(wc -c < "$OUT/t/tone.audi"))) B) in $((T1 - T0)) ms, serial flash included; sc=$SC"
[ "$(polls clean)" -ge 4 ] || fail "clean: fewer than 4 polls in 60 s"

echo "== 3. a bad line: an answer lost, one corrupted, a command corrupted"
run bad esp 60 --esp --esp-lose 30 --esp-corrupt 45 --esp-garble 60
grep 'esp: answer .* lost\|esp: answer .* flipped\|esp: a bit of' "$OUT/bad.log" | sed -E 's/^\[ *[0-9]+ ms\] /   /'
[ "$(grep -c 'esp: answer .* lost\|esp: answer .* flipped\|esp: a bit of' "$OUT/bad.log")" = 3 ] || fail "bad: the three faults were not all made"
S0=$(at_ms bad 'uart: http: sound'); S1=$(at_ms bad 'uart: sound: in'); F=$(at_ms bad 'esp: answer .* lost')
[ "$F" -gt "$S0" ] && [ "$(at_ms bad 'esp: a bit of')" -lt "$S1" ] || fail "bad: the faults did not fall in the download ($S0..$S1 ms)"
sound bad
grep -q ' 1 with a wrong CRC, .* 2 repeated and answered from memory' "$OUT/bad.log" || fail "bad: wanted 1 wrong CRC at the bridge and 2 answers repeated"
[ "$(polls bad)" -ge 4 ] || fail "bad: fewer than 4 polls in 60 s"

echo "== 4. the Wi-Fi gone from 25 s to 50 s"
run down esp 90 --esp --esp-wifi-down 25 25
BEFORE=$(grep 'uart: poll [0-9]* done' "$OUT/down.log" | awk -F'[][]' '{ split($2, a, " "); if(a[1] < 25000) n++ } END { print n + 0 }')
DURING=$(grep 'uart: poll [0-9]* done' "$OUT/down.log" | awk -F'[][]' '{ split($2, a, " "); if(a[1] >= 27000 && a[1] < 50000) n++ } END { print n + 0 }')
AFTER=$(grep 'uart: poll [0-9]* done' "$OUT/down.log" | awk -F'[][]' '{ split($2, a, " "); if(a[1] >= 50000) n++ } END { print n + 0 }')
echo "   polls answered: $BEFORE before, $DURING during, $AFTER after; the bridge heard again $(grep -c 'uart: esp: up' "$OUT/down.log") times"
[ "$BEFORE" -ge 1 ] && [ "$DURING" = 0 ] && [ "$AFTER" -ge 2 ] || fail "down: the polls did not stop and come back"

echo "== 5. a slow bridge, 40 ms an answer"
run slow esp 70 --esp --esp-latency 40
sound slow
grep -q ' 0 with a wrong CRC, 0 abandoned, 0 repeated' "$OUT/slow.log" || fail "slow: the firmware gave up on answers that were coming"

echo "== 6. the PIC's own update, through the bridge"
WARREN="--offer 31 --image /t/app-31.img"
run update esp 120 --esp
WARREN="--sound /t/tone.audi"
grep -q 'uart: update: v31 offered' "$OUT/update.log" || { grep 'uart:' "$OUT/update.log" | tail; fail "update: v31 was not offered"; }
grep -q 'uart: nabv1 native 31' "$OUT/update.log" || { grep 'uart:' "$OUT/update.log" | tail -20; fail "update: v31 never ran ($OUT)"; }
U0=$(at_ms update 'uart: update: v31 offered'); U1=$(at_ms update 'uart: update: written'); U2=$(at_ms update 'uart: nabv1 native 31')
AFTER31=$(sed -n '/uart: nabv1 native 31/,$p' "$OUT/update.log" | grep -c 'uart: poll [0-9]* done' || true)
echo "   v31 offered at $U0 ms, in the serial flash at $U1 ms ($(wc -c < "$OUT/t/app-31.img") B in $((U1 - U0)) ms), running at $U2 ms; $AFTER31 polls answered by v31"
[ "$AFTER31" -ge 2 ] || fail "update: v31 does not poll through the bridge"
grep -q 'receive overruns on the PIC 0$' "$OUT/update.log" || fail "update: the PIC's receiver overran"

echo "== 7. the witness: the card build"
run card card 45
[ "$(polls card)" -ge 2 ] || { grep 'uart:' "$OUT/card.log" | tail; fail "the card build does not poll any more"; }
echo "   $(polls card) polls answered through the card and the gateway"
echo "PASS v1-esp32: $((CF - EF)) B of flash given back ($EF of 40960); polls and a sound through the bridge, sc=$WANT three times, clean, bad and slow line; Wi-Fi loss recovered; the PIC updated to v31 through it ($OUT)"
