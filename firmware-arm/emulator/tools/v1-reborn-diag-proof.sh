#!/bin/sh
# A v1 Reborn says how its Wi-Fi is doing (v1-esp32/README.md, "What the
# bridge says of itself"): the bridge's 'S' answer carries twelve bytes of
# its own state since LINK_VERSION 4, and the PIC sends them on to the
# Terrier in its poll, after the signal, as bt= (26 hex digits). In the
# emulator: the native firmware built LINK=esp, the bridge the emulator's
# model (v1/esp.c) around the bridge's own link.c. What bt= should be is
# worked out here from the model's values, not read from the firmware.
#   1. build: LINK=esp for both PICs, and the card's build, which must not
#      grow (it has no room left);
#   2. every poll carries bt=: signal -55 dBm, format 1, bridge 1.2.3,
#      channel 11, no loss, a power-on; after the Wi-Fi was lost for 10 s
#      the losses say 1 and the minutes count;
#   3. bridges of LINK_VERSION 2 and 3 (nine and twelve bytes): no bt=,
#      polls as before;
#   4. the poll after a sound carries every report at once (sp=, va=, sc=,
#      bt=) and the sound's CRC is the file's; eh= goes once, and a sound
#      offered while asleep is left with the Terrier, as with the card
#      (the bridge's build did neither until 2026-12-22);
#   5. a request longer than one payload goes in two writes: the proof's
#      build cuts every request at 100 B (ESP_W_MAX), and the warren reads
#      the same polls, whole; also with an answer lost and one corrupted.
# PASS or FAIL.
#
#   tools/v1-reborn-diag-proof.sh  from firmware-arm/emulator, on a machine with podman
#
# V1_PORT overrides the warren's port (28198).
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28198}
OUT=$(mktemp -d)
NATIVE=$(cd ../v1-native && pwd)
fail() { echo "FAIL: $*"; exit 1; }

echo "== 1. build"
podman build -q -t v1native-toolchain -f "$NATIVE/Containerfile" "$NATIVE" >/dev/null
mkdir -p "$OUT/esp" "$OUT/cut" "$OUT/t"
build() {
  podman run --rm -v "$NATIVE":/src:z -w /src v1native-toolchain sh -c "make clean >/dev/null && make $*" \
    > "$OUT/build.log" 2>&1 || { tail -20 "$OUT/build.log"; fail "make $* does not build"; }
  sed -n '/^app-30:$/,$p' "$OUT/build.log" | grep -E '^flash ' | sed -E 's/^flash ([0-9]+) .*/\1/'
}
CARD=$(build)
[ "$CARD" -le 40964 ] || fail "the card's build grew to $CARD B: it has no room"
E27=$(build DEV=18f6627 LINK=esp)
CUT=$(build LINK=esp APP_DEFS=-DESP_W_MAX=100)
cp "$NATIVE/out/18f6525/full.hex" "$OUT/cut/"
E25=$(build LINK=esp)
cp "$NATIVE/out/18f6525/full.hex" "$OUT/esp/"
echo "   application: LINK=esp $E25 B (18f6525), $E27 B (18f6627), of 40960; the card's $CARD B, unchanged"
podman build -q -t nabaztag-v1-native -f v1/Containerfile .. >/dev/null
cp tools/v1_native_warren.py "$OUT/t/"
python3 tools/violet-vasm/v1-audi.py 16000 1.5 "$OUT/t/tone.audi" >/dev/null
CRC=$(python3 -c 'import binascii, sys; print("%04X" % binascii.crc_hqx(open(sys.argv[1], "rb").read()[16:], 0xFFFF))' "$OUT/t/tone.audi")
WNAME="v1diag-$PORT"
trap 'podman rm -f "$WNAME" >/dev/null 2>&1' EXIT

# run NAME IMAGE SECONDS "WARREN OPTIONS" EMULATOR OPTIONS...
run() {
  name=$1; img=$2; secs=$3; wopt=$4; shift 4
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
  # shellcheck disable=SC2086
  podman run -d --log-driver k8s-file --network host --name "$WNAME" -v "$OUT/t":/t:ro,z \
    docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" $wopt >/dev/null
  sleep 2
  rm -f "$OUT/$img/sf.bin"
  podman run --rm --log-driver none --network host -v "$OUT/$img":/img:z nabaztag-v1-native \
    --hex /img/full.hex --pic 6525 --flash-chip 081 --flash /img/sf.bin --warren 127.0.0.1 --port80 "$PORT" \
    --seconds "$secs" --slider 1 --esp "$@" > "$OUT/$name.log" 2>&1 || true
  podman logs "$WNAME" > "$OUT/$name.warren" 2>&1 || true
  podman rm -f "$WNAME" >/dev/null 2>&1 || true
}
polls() { grep -c 'REQUEST GET /vl/FR/p3.jsp' "$OUT/$1.warren" || true; }
done_() { grep -c 'uart: poll [0-9]* done' "$OUT/$1.log" || true; }
# bt= as the model's bridge gives it: signal, format, 1.2.3, channel 11,
# losses, minutes (2), power-on, then the line's bad CRCs and repeats and
# the failed connections
bt() { printf 'C9010102030B%02X%04X01' "$1" "$2"; }

echo "== 2. bt= on every poll"
run tel esp 100 "" --esp-wifi-down 62 10
N=$(polls tel); B=$(grep -c 'p3.jsp.*&bt=[0-9A-F]\{26\}[& ]' "$OUT/tel.warren" || true)
[ "$N" -ge 6 ] && [ "$N" -eq "$B" ] || { tail -5 "$OUT/tel.warren"; fail "tel: $B of $N polls carry bt="; }
grep -q "p3.jsp.*st=00.*&bt=$(bt 0 0)000000[& ]" "$OUT/tel.warren" \
  || { grep -m2 REQUEST "$OUT/tel.warren"; fail "tel: the first poll's bt= is not $(bt 0 0)000000"; }
LAST=$(grep 'p3.jsp' "$OUT/tel.warren" | tail -1 | sed -E 's/.*&bt=([0-9A-F]+).*/\1/')
[ "$(echo "$LAST" | cut -c1-20)" = "$(bt 1 1)" ] || fail "tel: after the Wi-Fi was lost, the last bt= is $LAST, wanted $(bt 1 1) then the line's counters"
echo "   $N polls, all with bt=; first $(bt 0 0)000000, last $LAST (one loss, one minute)"

E=$(grep -c 'p3.jsp.*&eh=[0-9A-F]\{12\}' "$OUT/tel.warren" || true)
[ "$E" -ge 1 ] && [ "$E" -le 2 ] || { grep REQUEST "$OUT/tel.warren" | head -6; fail "tel: eh= in $E polls: it goes once, until a poll that carried it is answered"; }
echo "   eh= (the ears' homes) in $E of them, not in every one as before"

echo "== 3. older bridges"
for old in old-s s3; do
  run "$old" esp 45 "" "--esp-$old"
  [ "$(polls "$old")" -ge 3 ] && [ "$(done_ "$old")" -ge 3 ] || fail "$old: the polls were not answered"
  grep -q '&bt=' "$OUT/$old.warren" && fail "$old: bt= from a bridge that says nothing of itself"
  echo "   --esp-$old: $(polls "$old") polls, no bt="
done

echo "== 4. the poll after a sound"
run sound esp 60 "--sound /t/tone.audi"
L=$(grep -m1 'p3.jsp.*&sp=01' "$OUT/sound.warren" || true)
echo "$L" | grep -q "&va=[0-9A-F]\{2\}&sc=$CRC$CRC$CRC " && echo "$L" | grep -q '&bt=[0-9A-F]\{26\}&.*&sp=01' \
  || { grep REQUEST "$OUT/sound.warren" | tail -4; fail "sound: the poll after the sound does not carry bt=, sp=, va= and sc=$CRC three times"; }
echo "   ${L#REQUEST } ($(( $(printf %s "${L#REQUEST }" | wc -c) )) B)"

echo "== 4b. asleep: the sound offered is left with the Terrier"
run asleep esp 60 "--sound /t/tone.audi --asleep-polls 1 9"
grep -q 'uart: sound: held, asleep' "$OUT/asleep.log" || { grep 'uart: sound\|uart: frame' "$OUT/asleep.log" | tail; fail "asleep: the sound was not held"; }
grep -q '/vl/v1/snd' "$OUT/asleep.warren" && fail "asleep: the sound was fetched in the night"
grep -q 'uart: sound: playing' "$OUT/asleep.log" && fail "asleep: the sound was played in the night"
echo "   held, not fetched, not played (the bridge's build fetched and played it until now)"

echo "== 5. every request in two writes (ESP_W_MAX=100)"
run cut cut 60 "--sound /t/tone.audi" --esp-lose 30 --esp-corrupt 45
grep 'esp: answer .* lost\|esp: answer .* flipped' "$OUT/cut.log" | sed -E 's/^\[ *[0-9]+ ms\] /   /'
[ "$(polls cut)" -ge 4 ] && [ "$(polls cut)" -eq "$(grep -c 'p3.jsp.*&bt=[0-9A-F]\{26\}.* HTTP/1.0$' "$OUT/cut.warren")" ] \
  || { tail -5 "$OUT/cut.warren"; fail "cut: a poll did not reach the warren whole"; }
grep -q "p3.jsp.*&sp=01.*&sc=$CRC$CRC$CRC HTTP/1.0" "$OUT/cut.warren" || fail "cut: the sound's poll is not the one-write build's"
grep -q 'REQUEST GET /vl/v1/snd?sn=0019DB00BEEF&i=01 HTTP/1.0' "$OUT/cut.warren" || fail "cut: the sound's request"
[ "$(done_ cut)" -ge 4 ] || fail "cut: the polls were not answered"
echo "   $(polls cut) polls whole at the warren, the sound fetched and its CRC $CRC three times"
echo "PASS v1-reborn-diag: the bridge's state in every poll (bt=), none from an older bridge, every report in the poll after a sound, a long request in two writes; LINK=esp $E25 B, the card's build unchanged ($OUT)"
