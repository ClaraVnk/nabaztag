#!/usr/bin/env bash
# A network picked from the setup page's list is the one the rabbit joins.
#
#   tools/config-wifi-pick.sh <Nab.elf | boot.bc>
#
# A user, 2026-12-27: after a flash, picking his network in the list did
# nothing; he had to type its name. The "or type the SSID" field comes up
# holding the SSID already stored, it is sent after the list, and Violet's
# useparam takes the last one. Here: a rabbit that knows a network "Ancien"
# (mkconf.py) is put in config mode beside the access point "Terrier"; the
# page and /v.js it serves go to jsdom, which runs the page's script, picks
# "Terrier" and sends the form in page order; the rabbit gets that query
# and must join "Terrier" (RUN, managed mode).
# Same environment as config-pages.sh: RUNTIME, STEPS, TAG, NO_BUILD.
set -euo pipefail

RUNTIME=${RUNTIME:-podman}
TAG=${TAG:-nabaztag-emulator}
DEFAULT_STEPS=$(sed -n 's/^STEPS=//p' "$(dirname "$0")/../run.sh")
STEPS=${STEPS:-$DEFAULT_STEPS}
JSDOM_TAG=${JSDOM_TAG:-nabaztag-jsdom}

if [ $# -lt 1 ]; then sed -n '2,15p' "$0"; exit 2; fi
IMAGE=$1; shift

HERE="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"
trap '[ -n "${KEEP:-}" ] && cp -r "$WORK"/. "$KEEP"/; rm -rf "$WORK"' EXIT   # KEEP=<dir>: the pages and logs kept
mkdir -p "$WORK/out"

case "$IMAGE" in
  *.elf|*.ELF|*/Nab.elf) python3 "$HERE/tools/bootbc.py" "$IMAGE" -o "$WORK/boot.bc" ;;
  *) cp "$IMAGE" "$WORK/boot.bc" ;;
esac
python3 "$HERE/mkconf.py" --ssid Ancien --security open -o "$WORK/conf.eeprom"

if [ -z "${NO_BUILD:-}" ]; then
  ( cd "$HERE/../.." && "$RUNTIME" build --build-arg "MOD_STEPS=$STEPS" \
      -t "$TAG" -f firmware-arm/emulator/Containerfile . )
fi
"$RUNTIME" build -q -t "$JSDOM_TAG" "$HERE/tools/jsdom" >/dev/null

vm() {   # vm <scenario>: the bootloader on the conf page, answers saved
  cp "$1" "$WORK/scenario.txt"
  "$RUNTIME" run --rm -v "$WORK:/work:Z" "$TAG" sh -c \
    "make -s NABGCC=/build/nabgcc BYTECODE=/work/boot.bc vm >/dev/null \
     && ./rabbit-vm /work/scenario.txt --eeprom /work/conf.eeprom --save-dir /work/out" 2>&1 || true
}

echo "== the setup page of a rabbit that knows \"Ancien\""
cat > "$WORK/s1.txt" <<'S'
config-mode
ap 02:00:5e:10:00:01 Terrier 6 open -52
tick 50
stop 8000
at 5000 get /a.htm
at 5000 get /v.js
S
vm "$WORK/s1.txt" > "$WORK/run1.log"
python3 - "$WORK/out/a.htm" "$WORK/a.html" <<'P'
import gzip, sys
head, _, body = open(sys.argv[1], "rb").read().partition(b"\r\n\r\n")
open(sys.argv[2], "wb").write(gzip.decompress(body) if b"gzip" in head else body)
P
python3 -c 'import sys; d=open(sys.argv[1],"rb").read(); open(sys.argv[2],"wb").write(d.partition(b"\r\n\r\n")[2])' \
  "$WORK/out/v.js" "$WORK/v.js"

echo "== jsdom: \"Terrier\" picked in the list, the form sent"
Q=$("$RUNTIME" run --rm -v "$WORK:/w:Z" -v "$HERE/tools/config-wifi-pick.js:/p.js:ro,Z" "$JSDOM_TAG" \
      node /p.js /w/a.html /w/v.js Terrier)
echo "   b.htm?$Q"

echo "== the rabbit gets it"
cat > "$WORK/s2.txt" <<S
config-mode
ap 02:00:5e:10:00:01 Terrier 6 open -52
tick 50
stop 90000
at 5000 get /b.htm?$Q&z=1
at 85000 expect RUN
at 85000 expect-mode managed
S
vm "$WORK/s2.txt" | tee "$WORK/run2.log" | grep -E "FAIL|PASS|ok  |expect" || true
if grep -q FAIL "$WORK/run2.log" || ! grep -q -E "PASS|ok " "$WORK/run2.log"; then
  echo "FAIL  the picked network was not the one joined"; exit 1
fi
echo "PASS  the rabbit joined the network picked in the list"
