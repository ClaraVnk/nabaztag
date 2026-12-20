#!/bin/sh
# Patch 0007 run: LapinLibre's own applysettings.sh (with Terrier OS's
# patches) keeps the web password when lapinlibre.txt leaves it empty, as an
# update does (make-ota.py empties every setting), and removes it on none.
# applysettings.sh runs in a scratch directory, its paths moved there, the
# install's LOG and ERROR stubbed; nothing else of it is changed.
#
#   karotz/lapinlibre/test-keep-web-password.sh
#
# Why (Terrier OS review, 2026-12-20): an empty WEB_PASSWORD removed the
# hash and web_local_only, so after each update from the rabbit's page its
# web API (ears, camera, speaker) answered the whole local network without
# a login.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(sed -n 's/^ARG LL_REPO=//p' "$HERE/Containerfile")
COMMIT=$(sed -n 's/^ARG LL_COMMIT=//p' "$HERE/Containerfile")
W=$(mktemp -d)
[ -n "${KEEP:-}" ] || trap 'rm -rf "$W"' EXIT
git clone -q "$REPO" "$W/ll" && git -C "$W/ll" checkout -q "$COMMIT"
for p in "$HERE"/patches/*.patch; do git -C "$W/ll" apply "$p"; done
EMPTY="WIFI_SSID= WIFI_PASSWORD= IP= NETMASK= GATEWAY= DNS= SSH_PUBKEY= TELNET= WEB_PASSWORD= MPD_PASSWORD= SERVER= TTS_SERVER= ASR_SERVER= LANGUAGE= HOSTNAME= TERRIER="
CLIENT="SERVER=terrier.example.com
EXTRA='--ok http://admin:abababababababababababababababab@127.0.0.1'"

# run NAME SETTINGS: a rabbit with a drawn password (hash, web_local_only, the
# client's settings), then applysettings.sh with SETTINGS as lapinlibre.txt
run() {
    T=$W/$1; mkdir -p "$T/key" "$T/conf/terrier"
    printf '%s\n' $2 > "$T/key/lapinlibre.txt"
    printf 'LOG() { echo "$*" >> %s/log; }\nERROR() { echo "ERROR $*" >> %s/log; exit 1; }\n' "$T" "$T" > "$T/key/install-lib.sh"
    echo '$6$abcdefghijklmnop$AAAA' > "$T/conf/web_password.hash"
    : > "$T/conf/web_local_only"
    printf 'network={\n  ssid="house"\n}\n' > "$T/conf/wpa.conf"      # a rabbit with its Wi-Fi
    printf '%s\n' "$CLIENT" > "$T/conf/terrier/settings"
    sed -e "s#/mnt/usbkey#$T/key#g" -e "s#/usr/etc/conf#$T/conf#g" \
        "$W/ll/image/usbkey/applysettings.sh" > "$T/applysettings.sh"
    bash "$T/applysettings.sh" > /dev/null 2>&1 || true
}
fail() { echo "FAIL: $*"; exit 1; }

run update "$EMPTY"
[ -f "$W/update/conf/web_password.hash" ] || fail "update: the password's hash is gone"
[ -f "$W/update/conf/web_local_only" ] || fail "update: web_local_only is gone (the API open to the network)"
[ "$(cat "$W/update/conf/terrier/settings")" = "$CLIENT" ] || fail "update: the client's settings changed"
grep -q "the web password kept" "$W/update/log" || fail "update: not logged as kept"

run none "$EMPTY WEB_PASSWORD=none"
[ ! -e "$W/none/conf/web_password.hash" ] || fail "none: the hash is still there"
[ ! -e "$W/none/conf/web_local_only" ] || fail "none: web_local_only is still there"

run none-client "$EMPTY WEB_PASSWORD=none TERRIER=terrier.example.com"
grep -q "the Terrier client needs a web password" "$W/none-client/log" || fail "none with a client: not refused"
[ -f "$W/none-client/conf/web_password.hash" ] || fail "none with a client: the hash was removed anyway"

run given "$EMPTY WEB_PASSWORD=givenpass9 TERRIER=terrier.example.com"
[ "$(cat "$W/given/conf/web_password")" = givenpass9 ] || fail "given: not written"
[ ! -e "$W/given/conf/web_local_only" ] || fail "given: the owner's password left the API closed to the network"

echo "PASS: an update (every setting empty) keeps the hash and web_local_only; none removes them, refused with a client; a given password is written and opens the API to the local network"
