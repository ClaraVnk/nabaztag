#!/bin/sh
# Patch 0008 run: LapinLibre's own web.sh (with Terrier OS's patches) takes a
# request only when its Host is an address, the rabbit's name, that name under
# .local or localhost, or absent; any other name is refused. host_ok() runs
# from web.sh as the CGI programs source it.
#
#   karotz/lapinlibre/test-web-host.sh
#
# Why (Terrier OS review, 2026-12-20): a page on another site can point its
# own name at the rabbit (DNS rebinding); the browser then sends that name as
# Host and as Origin, same_origin() passed, and the page drove the web API.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(sed -n 's/^ARG LL_REPO=//p' "$HERE/Containerfile")
COMMIT=$(sed -n 's/^ARG LL_COMMIT=//p' "$HERE/Containerfile")
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
git clone -q --filter=blob:none "$REPO" "$W/ll" && git -C "$W/ll" checkout -q "$COMMIT"
for p in "$HERE"/patches/*.patch; do git -C "$W/ll" apply "$p"; done
WEB=$W/ll/image/core/usr/share/lapinlibre/web.sh
grep -q '^host_ok()' "$WEB" || { echo "FAIL: web.sh has no host_ok"; exit 1; }
NAME=$(cat /proc/sys/kernel/hostname)
# ok HOST -> 0 when host_ok takes it (a subshell per Host: web.sh sets globals)
ok() { HTTP_HOST=$1 sh -c ". '$WEB' >/dev/null 2>&1; host_ok"; }
for h in 192.168.1.20 192.168.1.20:80 "[fe80::1]:80" "$NAME" "$NAME.local:80" localhost ""; do
    ok "$h" || { echo "FAIL: '$h' refused"; exit 1; }
done
for h in evil.example evil.example:80 "$NAME.evil.example" "x$NAME.local"; do
    ok "$h" && { echo "FAIL: '$h' taken"; exit 1; }
done
grep -q 'host_ok || web_refuse' "$WEB" || { echo "FAIL: web_begin does not call host_ok"; exit 1; }
echo "PASS: addresses, '$NAME', '$NAME.local', localhost and no Host taken; other names refused"
