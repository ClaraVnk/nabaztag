#!/bin/sh
# Patch 0010 run: LapinLibre's own S40lapinlibre (with Terrier OS's patches)
# draws the rabbit's mpd admin password once, writes it into mpd.conf's admin
# line and keeps it; MPD_PASSWORD reaches the network line exactly, a / or &
# in it included; a second start changes nothing. mpd_network() runs alone,
# its paths moved to a scratch directory; nothing else of it is changed.
#
#   karotz/lapinlibre/test-mpd-password.sh
#
# Why (Terrier OS review, 2026-12-20): the admin password was the public
# "karotz_admin", and with MPD_PASSWORD mpd listens on the network, where it
# gave anyone every right; and an & in MPD_PASSWORD became the matched text.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(sed -n 's/^ARG LL_REPO=//p' "$HERE/Containerfile")
COMMIT=$(sed -n 's/^ARG LL_COMMIT=//p' "$HERE/Containerfile")
W=$(mktemp -d)
[ -n "${KEEP:-}" ] || trap 'rm -rf "$W"' EXIT
git clone -q --filter=blob:none "$REPO" "$W/ll" && git -C "$W/ll" checkout -q "$COMMIT"
for p in "$HERE"/patches/*.patch; do git -C "$W/ll" apply "$p"; done
S40=$W/ll/image/core/usr/etc/init.d/S40lapinlibre
fail() { echo "FAIL: $*"; exit 1; }

# run NAME [MPD_PASSWORD]: mpd_network() on a fresh copy of mpd.conf
run() {
    T=$W/$1; mkdir -p "$T"
    cp "$W/ll/image/core/usr/etc/mpd/mpd.conf" "$T/mpd.conf"
    [ $# -gt 1 ] && printf '%s\n' "$2" > "$T/mpd_password"
    { sed -n '/^sed_escape()/p' "$S40"; sed -n '/^mpd_network() {/,/^}/p' "$S40"; } |
        sed -e "s#\\\$MPD_CONF#$T/mpd.conf#g" -e "s#\\\$MPD_ADMIN#$T/mpd_admin_password#g" \
            -e "s#\\\$MPD_PASSWORD#$T/mpd_password#g" > "$T/f.sh"
    grep -q 'mpd_admin_password' "$T/f.sh" || fail "S40lapinlibre has no admin password step"
    sh -c ". '$T/f.sh'; mpd_network; mpd_network"
}

run plain
apw=$(head -n 1 "$W/plain/mpd_admin_password")
echo "$apw" | grep -qE '^[0-9a-f]{32}$' || fail "no 32-digit admin password drawn ($apw)"
[ "$(stat -c %a "$W/plain/mpd_admin_password")" = 600 ] || fail "the admin password file is readable by others"
grep -q "^password *\"$apw@read,add,control,admin\"\$" "$W/plain/mpd.conf" || fail "mpd.conf's admin line is not the drawn password"
grep -q 'karotz_admin' "$W/plain/mpd.conf" && fail "karotz_admin is still in mpd.conf"
grep -q '^bind_to_address *"127.0.0.1" *# network$' "$W/plain/mpd.conf" || fail "without MPD_PASSWORD mpd left 127.0.0.1"
grep -q 'mpd_admin_password' "$W/ll/userland/src/usr/multimedia-daemon/multimedia-daemon.c" || fail "the daemon does not read the drawn password"

PW='a/b&c|d-e.f'
run open "$PW"
grep -qF "password                \"$PW@read,add,control\"   # network" "$W/open/mpd.conf" || fail "MPD_PASSWORD did not reach the network line as given"
grep -q '^bind_to_address *"any" *# network$' "$W/open/mpd.conf" || fail "with MPD_PASSWORD mpd is not on the network"
cp "$W/open/mpd.conf" "$W/open/before"; sh -c ". '$W/open/f.sh'; mpd_network"
cmp -s "$W/open/before" "$W/open/mpd.conf" || fail "a second start changed mpd.conf"
echo "PASS: admin password drawn (32 hex, 0600) and in mpd.conf, karotz_admin gone; '$PW' reaches the network line as given; a second start writes nothing"
