#!/bin/sh
# The v1 Wi-Fi relay in three commands, like the JTAG station (Clara,
# 2026-12-21: "aussi simple que la station JTAG du pi"). On a Mac, a Linux
# PC or a Raspberry Pi, the C3 plugged in by USB:
#
#   sh firmware-arm/v1-relay/relay.sh setup                    # once
#   sh firmware-arm/v1-relay/relay.sh flash                    # writes the relay
#   sh firmware-arm/v1-relay/relay.sh wifi "SSID" "PASSWORD"   # the house's Wi-Fi
#
# and then: status, tx DBM, forget, host NAME (same as the lines of the
# README). No container, no ESP-IDF: setup puts esptool and pyserial in a
# Python venv under ~/.cache/terrier-relay. flash writes out/v1-relay-full.bin
# if a build left one, else the published release, checked against its
# SHA-256 before anything is written.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
VENV=${TERRIER_RELAY_VENV:-$HOME/.cache/terrier-relay/venv}
PY=$VENV/bin/python3
VERSION=0.1.0
REL=https://github.com/ClaraVnk/nabaztag/releases/download/v1-relay-$VERSION

die() { echo "relay.sh: $*" >&2; exit 1; }

need_venv() { [ -x "$PY" ] || die "run 'sh $0 setup' first"; }

# The C3's own USB (USB-Serial-JTAG): ttyACM on Linux, cu.usbmodem on a Mac.
port() {
  [ -n "${PORT:-}" ] && { echo "$PORT"; return; }
  set -- /dev/ttyACM* /dev/cu.usbmodem*
  found=""
  for p; do [ -e "$p" ] && found="$found $p"; done
  # shellcheck disable=SC2086
  set -- $found
  [ $# -eq 1 ] || { [ $# -eq 0 ] && die "no ESP32-C3 found: plug it in (a data cable, not a charging one)"; \
                    die "several ports ($*): choose with PORT=/dev/... sh $0 ..."; }
  echo "$1"
}

sha() { if command -v sha256sum >/dev/null; then sha256sum "$1" | cut -d' ' -f1; else shasum -a 256 "$1" | cut -d' ' -f1; fi; }

image() {
  if [ -f "$HERE/out/v1-relay-full.bin" ]; then
    echo "$HERE/out/v1-relay-full.bin"; return
  fi
  d=$HOME/.cache/terrier-relay/$VERSION
  mkdir -p "$d"
  if [ ! -f "$d/v1-relay-full.bin" ]; then
    curl -fsSL -o "$d/v1-relay-full.bin.part" "$REL/v1-relay-full.bin" \
      || die "could not fetch the release v1-relay-$VERSION (no network, or not published yet)"
    curl -fsSL -o "$d/v1-relay-full.bin.sha256" "$REL/v1-relay-full.bin.sha256" \
      || die "could not fetch the release's SHA-256"
    want=$(cut -d' ' -f1 < "$d/v1-relay-full.bin.sha256")
    [ "$(sha "$d/v1-relay-full.bin.part")" = "$want" ] || { rm -f "$d"/*.part; die "the image does not match its SHA-256: nothing written"; }
    mv "$d/v1-relay-full.bin.part" "$d/v1-relay-full.bin"
  fi
  echo "$d/v1-relay-full.bin"
}

case "${1:-}" in
  setup)
    command -v python3 >/dev/null || die "python3 is missing (Raspberry Pi OS: sudo apt-get install -y python3-venv)"
    python3 -m venv "$VENV" || die "python3 -m venv failed (Raspberry Pi OS: sudo apt-get install -y python3-venv)"
    "$PY" -m pip install -q --disable-pip-version-check esptool==4.8.1 pyserial==3.5
    if [ "$(uname)" = Linux ] && ! id -nG | grep -qwE 'dialout|uucp'; then
      echo "Your user is not in the serial group: sudo usermod -aG dialout $USER, then log out and back in."
    fi
    echo "ready: plug the C3 in, then: sh $0 flash"
    ;;
  flash)
    need_venv
    p=$(port); img=$(image)
    echo "writing $(basename "$img") ($(sha "$img" | cut -c1-12)...) to $p"
    "$PY" -m esptool --chip esp32c3 --port "$p" --baud 460800 write_flash -z 0x0 "$img" \
      || die "esptool failed: hold BOOT while plugging the C3 in, then run this again"
    sleep 4                                     # esptool resets it; the relay starts
    "$PY" "$HERE/tools/relayctl.py" "$p" status || true
    echo "next: sh $0 wifi \"YOUR-WIFI\" \"ITS-PASSWORD\""
    ;;
  wifi)
    need_venv
    [ $# -ge 2 ] || die "usage: sh $0 wifi \"SSID\" [\"PASSWORD\"]"
    "$PY" "$HERE/tools/relayctl.py" "$(port)" wifi "$2" "${3:-}"
    ;;
  status|forget)
    need_venv; "$PY" "$HERE/tools/relayctl.py" "$(port)" "$1" ;;
  tx|host)
    need_venv; [ $# -eq 2 ] || die "usage: sh $0 $1 VALUE"
    "$PY" "$HERE/tools/relayctl.py" "$(port)" "$1" "$2" ;;
  *)
    sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'; exit 1 ;;
esac
