#!/bin/sh
# The image a real v1 is written with: its Wi-Fi network and its server built
# in, and its own key in the EEPROM. A plain `make` builds neither (the proof's
# defaults): written to Lazare, such an image looks for no network and stays
# blue -- "main does not associate on hardware" (2026-11-26) was that, not the
# code: main built this way is byte for byte the image that works (2026-11-27).
#
#   sh firmware-arm/v1-native/build-rabbit.sh <ssid> <server> <rabbit key> [out.hex]
#
# For a WPA2 network (DESIGN.md section 10), the passphrase in a file, one
# line; the PMK is computed here and goes into the EEPROM with the key:
#
#   DEV=18f6627 WPA2_PASSPHRASE_FILE=~/.nabaztag/wifi.txt sh build-rabbit.sh <ssid> <server> <rabbit key>
#
# DEV=18f6627 for a 2.0b board (or a v1 whose PIC was replaced): WPA2 does
# not fit the PIC18LF6525 beside the rest, and this script says so.
#
# On the dev VM's toolchain image (v1native-toolchain, Containerfile here) for
# the build, then mkimage.py on this machine with the key, which never leaves
# it. Then: ipecmd -E, ipecmd -M -Y -F<out.hex> (firmware-arm/v1-icsp).
set -eu
SSID=${1:?the rabbit\'s Wi-Fi network}
SERVER=${2:?the Terrier, e.g. terrier.cyberloutre.fr}
KEY=${3:?the rabbit\'s own key file}
HERE=$(cd "$(dirname "$0")" && pwd)
DEV=${DEV:-18f6525}
OUT=${4:-$HERE/out/$DEV/full-rabbit.hex}
WPA=
if [ -n "${WPA2_PASSPHRASE_FILE:-}" ]; then
  [ -r "$WPA2_PASSPHRASE_FILE" ] || { echo "cannot read $WPA2_PASSPHRASE_FILE" >&2; exit 2; }
  WPA="WPA2=1"
  # Measured on 2026-12-02: the application with WPA2 is 49 870 B, the
  # 6525 leaves it 40 960. Said here rather than by a link error.
  [ "$DEV" != 18f6525 ] || { echo "WPA2 does not fit the PIC18LF6525 (DESIGN.md 10.4): DEV=18f6627" >&2; exit 2; }
fi
case "$SSID$SERVER" in *[\"\\\']*) echo "no quote or backslash in the network or the server" >&2; exit 2 ;; esac
cd "$HERE"
podman run --rm -v "$HERE:/src:Z" -w /src v1native-toolchain sh -c \
    "make clean >/dev/null && make DEV=$DEV $WPA loader app APP_DEFS='-DSSID=\\\"$SSID\\\" -DSERVER_NAME=\\\"$SERVER\\\" -DNO_EAR_DEMO' >/dev/null && make DEV=$DEV $WPA size"
if [ -n "$WPA" ]; then
  python3 "$HERE/mkimage.py" full --loader "out/$DEV/loader.hex" --app "out/$DEV/app-30.hex" \
      --key "$KEY" --passphrase-file "$WPA2_PASSPHRASE_FILE" --ssid "$SSID" --out "$OUT"
else
  python3 "$HERE/mkimage.py" full --loader "out/$DEV/loader.hex" --app "out/$DEV/app-30.hex" \
      --key "$KEY" --out "$OUT"
fi
echo "$OUT"
