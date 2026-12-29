#!/bin/sh
# A v1 Reborn's PIC, once, from the published release: the rabbit's own key
# made here, a copy of what the PIC runs kept first, then erase and write,
# verified. The PICkit 3 on J2, the rabbit on its own adapter.
#
#   sh firmware-arm/v1-icsp/reborn.sh [PIC18LF6525|PIC18LF6627]
#
# PIC18LF6525 is the 1.4b board (Lazare), PIC18LF6627 the 2.0b (built,
# never run on a rabbit yet). Files it leaves in your home, to keep:
#   ~/nabaztag-v1-original.hex  what the PIC ran: the only way back
#   ~/nabaztag-v1.key           the rabbit's own key (the PIC gives it to its
#                               bridge 0.4.0 at each start; nobody else has it)
# The way back: ipecmd -E, then ipecmd -M -Y -F~/nabaztag-v1-original.hex.
#
# Lazare, 2026-12-24: these ipecmd steps (copy, erase, write, "Verify
# Succeeded") brought it back as firmware 31 at once, ears home, from an
# image built by hand (v1-native/build-rabbit.sh, the key the Terrier held);
# the release's loader is the same byte for byte. IPECMD=<a stub> runs this
# without a PICkit.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
FW=$(dirname "$HERE")
VER=${V1_REBORN_VER:-31}
DEV=${1:-PIC18LF6525}
DEV=${DEV#PIC}
case "$DEV" in
  18LF6525) B=25 ;;
  18LF6627|18F6627) B=27 ;;
  *) echo "reborn.sh: PIC18LF6525 (1.4b) or PIC18LF6627 (2.0b)" >&2; exit 2 ;;
esac
IPECMD=${IPECMD:-/Applications/microchip/mplabx/v6.20/mplab_platform/mplab_ipe/bin/ipecmd.sh}
[ -x "$IPECMD" ] || { echo "reborn.sh: no ipecmd at $IPECMD (MPLAB X 6.20; IPECMD=... otherwise)" >&2; exit 2; }
KEY=$HOME/nabaztag-v1.key
ORIG=$HOME/nabaztag-v1-original.hex
D=$HOME/.cache/terrier-v1/v1-reborn-$VER
URL=https://github.com/ClaraVnk/nabaztag/releases/download/v1-reborn-$VER

sha() { if command -v sha256sum >/dev/null; then sha256sum "$1" | cut -d' ' -f1; else shasum -a 256 "$1" | cut -d' ' -f1; fi; }

mkdir -p "$D"
curl -fsSL -o "$D/SHA256SUMS" "$URL/SHA256SUMS" || { echo "reborn.sh: no release v1-reborn-$VER" >&2; exit 1; }
for f in "loader-$B.hex" "app-$B-$VER.hex"; do
  [ -f "$D/$f" ] || curl -fsSL -o "$D/$f" "$URL/$f"
  want=$(awk -v f="$f" '$2 == f { print $1 }' "$D/SHA256SUMS")
  [ -n "$want" ] && [ "$(sha "$D/$f")" = "$want" ] \
    || { rm -f "$D/$f"; echo "reborn.sh: $f does not match the release: nothing written" >&2; exit 1; }
done

if [ ! -f "$ORIG" ]; then
  echo "== a copy of what the PIC runs: $ORIG"
  "$IPECMD" -P"$DEV" -TPPK3 -GF"$ORIG" 2>&1 | tail -2
  [ -s "$ORIG" ] || { echo "reborn.sh: the copy failed: nothing written" >&2; exit 1; }
fi
if [ ! -f "$KEY" ]; then
  (umask 077; openssl rand -hex 32 > "$KEY")
  echo "== the rabbit's key made: $KEY (keep it)"
fi

umask 077
IMG=$(mktemp "${TMPDIR:-/tmp}/v1-reborn.XXXXXX")
trap 'rm -f "$IMG"' EXIT
python3 "$FW/v1-native/mkimage.py" full --loader "$D/loader-$B.hex" --app "$D/app-$B-$VER.hex" \
    --key "$KEY" --out "$IMG" >/dev/null
echo "== erase, then write firmware $VER (verified)"
# ipecmd says how it went, not always by its exit status: read its words
ipe() { out=$("$IPECMD" -P"$DEV" -TPPK3 "$@" 2>&1) || true; echo "$out" | tail -1; echo "$out"; }
ipe -E | grep -q "Erase successful" || { echo "reborn.sh: the erase failed (is the rabbit on its adapter?)" >&2; exit 1; }
ipe -M -Y -F"$IMG" | grep -q "Verify Succeeded" \
  || { echo "reborn.sh: the write did not verify: run it again, or put the copy back" >&2; exit 1; }
echo "done: unplug the PICkit's USB, then the bridge (sh firmware-arm/v1-c3/c3.sh flash reborn)"
