#!/bin/sh
# A Nabaztag v1's ESP32-C3 in three commands, like the JTAG station (Clara,
# 2026-12-21: "aussi simple que la station JTAG du pi"). Two modes, after the
# firmware the rabbit runs (Clara, same day: "il faut 2 modes"):
#
#   violet   Violet's own firmware (1.4b, 2.0b), nothing flashed in the
#            rabbit: the C3 sits beside it, a relay (../v1-relay)
#   reborn   our native v1 firmware: the C3 on J3 in place of the Wi-Fi
#            card, a bridge (../v1-esp32)
#
# On a Mac, a Linux PC or a Raspberry Pi, the C3 plugged in by USB:
#
#   sh firmware-arm/v1-c3/c3.sh setup                          # once
#   sh firmware-arm/v1-c3/c3.sh flash violet|reborn            # writes the C3
#   sh firmware-arm/v1-c3/c3.sh wifi "SSID" "PASSWORD"         # violet: the house's Wi-Fi
#   sh firmware-arm/v1-c3/c3.sh rabbit                         # violet: the relay sets the rabbit up
#
# Before "rabbit": unplug the rabbit, plug it back in with its head held
# down (its belly blinks blue), the C3 beside it. reborn takes its Wi-Fi
# from a phone instead: join the Nabaztag-xxxx network it opens, its page
# asks. Then, violet: status, tx DBM, forget, host NAME; and, an option,
# cell wpa2 "KEY": the relay's cell on WPA2 for a Nabaztag:tag (v2) that the
# house's mesh drops -- a v1 cannot join it; cell open goes back.
#
# The board is an ESP32-C3 SuperMini unless told: BOARD=xiao before "flash
# violet" writes the relay built for Seeed's XIAO ESP32C3 (../v1-relay
# README, "Which board"); nothing else changes, the other commands are the
# same on both. Its antenna goes on first.
# No container, no ESP-IDF: setup puts esptool and pyserial in a Python
# venv under ~/.cache/terrier-c3. flash writes what a local build left in
# the mode's out/, else the published release, checked against its SHA-256
# before anything is written.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
FW=$(dirname "$HERE")
CACHE=$HOME/.cache/terrier-c3
VENV=${TERRIER_C3_VENV:-$CACHE/venv}
PY=$VENV/bin/python3
RELEASES=https://github.com/ClaraVnk/nabaztag/releases/download
RELAY_VER=0.3.0
BRIDGE_VER=0.4.0
BOARD=${BOARD:-supermini}
case "$BOARD" in supermini|xiao) ;; *) echo "c3.sh: BOARD=$BOARD: supermini or xiao" >&2; exit 1 ;; esac

die() { echo "c3.sh: $*" >&2; exit 1; }

need_venv() { [ -x "$PY" ] || die "run 'sh $0 setup' first"; }

# The C3's own USB (USB-Serial-JTAG): ttyACM on Linux, cu.usbmodem on a Mac.
port() {
  [ -n "${PORT:-}" ] && { echo "$PORT"; return; }
  found=""
  for p in /dev/ttyACM* /dev/cu.usbmodem*; do [ -e "$p" ] && found="$found $p"; done
  # shellcheck disable=SC2086
  set -- $found
  [ $# -eq 0 ] && die "no ESP32-C3 found: plug it in (a data cable, not a charging one)"
  [ $# -gt 1 ] && die "several ports ($*): choose with PORT=/dev/... sh $0 ..."
  echo "$1"
}

sha() { if command -v sha256sum >/dev/null; then sha256sum "$1" | cut -d' ' -f1; else shasum -a 256 "$1" | cut -d' ' -f1; fi; }

# fetch TAG FILE...: the release's files into the cache, each checked
# against the release's SHA256SUMS; prints the directory.
fetch() {
  tag=$1; shift
  d=$CACHE/$tag
  mkdir -p "$d"
  curl -fsSL -o "$d/SHA256SUMS" "$RELEASES/$tag/SHA256SUMS" \
    || die "could not fetch the release $tag (no network, or not published yet)"
  for f; do
    if [ ! -f "$d/$f" ]; then
      curl -fsSL -o "$d/$f.part" "$RELEASES/$tag/$f" || die "could not fetch $f from $tag"
      want=$(awk -v f="$f" '$2 == f { print $1 }' "$d/SHA256SUMS")
      [ -n "$want" ] && [ "$(sha "$d/$f.part")" = "$want" ] \
        || { rm -f "$d/$f.part"; die "$f does not match the release's SHA-256: nothing written"; }
      mv "$d/$f.part" "$d/$f"
    fi
  done
  echo "$d"
}

# The esptool arguments: address and file, for each mode.
images() {
  case "$1" in
    violet)
      # The relay's image is the board's: v1-relay-full.bin in out/ for the
      # SuperMini, v1-relay-xiao-full.bin in out-xiao/ for the XIAO.
      if [ "$BOARD" = xiao ]; then f=v1-relay-xiao-full.bin; o=$FW/v1-relay/out-xiao
      else f=v1-relay-full.bin; o=$FW/v1-relay/out; fi
      if [ -f "$o/$f" ]; then d=$o
      else d=$(fetch "v1-relay-$RELAY_VER" "$f") || {
             [ "$BOARD" = xiao ] && echo "c3.sh: the XIAO's image is in no release yet: build it, BOARD=xiao sh $FW/v1-relay/build.sh" >&2
             exit 1; }
      fi
      echo "0x0 $d/$f" ;;
    reborn)
      [ "$BOARD" = supermini ] || die "BOARD=$BOARD is for the relay (flash violet); the bridge is the SuperMini's"
      if [ -f "$FW/v1-esp32/out/v1-bridge.bin" ]; then d=$FW/v1-esp32/out; app=v1-bridge.bin
      else app=v1-bridge-$BRIDGE_VER.bin
           d=$(fetch "v1-bridge-$BRIDGE_VER" bootloader.bin partition-table.bin ota_data_initial.bin "$app") || exit 1; fi
      echo "0x0 $d/bootloader.bin 0x8000 $d/partition-table.bin 0xf000 $d/ota_data_initial.bin 0x20000 $d/$app" ;;
    *) die "which mode? 'violet' (Violet's firmware in the rabbit) or 'reborn' (ours)" ;;
  esac
}

case "${1:-}" in
  setup)
    command -v python3 >/dev/null || die "python3 is missing (Raspberry Pi OS: sudo apt-get install -y python3-venv)"
    python3 -m venv "$VENV" || die "python3 -m venv failed (Raspberry Pi OS: sudo apt-get install -y python3-venv)"
    "$PY" -m pip install -q --disable-pip-version-check esptool==4.8.1 pyserial==3.5
    if [ "$(uname)" = Linux ] && ! id -nG | grep -qwE 'dialout|uucp'; then
      echo "Your user is not in the serial group: sudo usermod -aG dialout $USER, then log out and back in."
    fi
    echo "ready: plug the C3 in, then: sh $0 flash violet   (or reborn)"
    ;;
  flash)
    need_venv
    mode=${2:-}
    p=$(port) || exit 1
    args=$(images "$mode") || exit 1
    echo "writing the $mode image ($BOARD) to $p"
    # shellcheck disable=SC2086
    "$PY" -m esptool --chip esp32c3 --port "$p" --baud 460800 write_flash -z $args \
      || die "esptool failed: hold BOOT while plugging the C3 in, then run this again"
    if [ "$mode" = violet ]; then
      sleep 4                                   # esptool resets it; the relay starts
      "$PY" "$HERE/c3ctl.py" "$p" status || true
      echo "next: sh $0 wifi \"YOUR-WIFI\" \"ITS-PASSWORD\", then: sh $0 rabbit"
    else
      echo "next: on a phone, join the Wi-Fi Nabaztag-xxxx it opens; its page asks for your network"
    fi
    ;;
  wifi)
    need_venv
    [ $# -ge 2 ] || die "usage: sh $0 wifi \"SSID\" [\"PASSWORD\"]"
    p=$(port) || exit 1
    "$PY" "$HERE/c3ctl.py" "$p" wifi "$2" "${3:-}"
    ;;
  status|forget|rabbit)
    need_venv; p=$(port) || exit 1; "$PY" "$HERE/c3ctl.py" "$p" "$1" ;;
  tx|host)
    need_venv; [ $# -eq 2 ] || die "usage: sh $0 $1 VALUE"
    p=$(port) || exit 1; "$PY" "$HERE/c3ctl.py" "$p" "$1" "$2" ;;
  cell)
    need_venv
    case "${2:-}:$#" in open:2|wpa2:3) ;; *) die "usage: sh $0 cell open | sh $0 cell wpa2 \"KEY\" (8 to 63 characters, no space; a Nabaztag:tag only, a v1 cannot join it)" ;; esac
    p=$(port) || exit 1; shift; "$PY" "$HERE/c3ctl.py" "$p" cell "$@" ;;
  *)
    sed -n '2,32p' "$0" | sed 's/^# \{0,1\}//'; exit 1 ;;
esac
