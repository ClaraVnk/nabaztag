#!/bin/sh
# The relay's page photographed before a C3 serves it: main/page.c built
# for the host (test/page_dump.c), each state in French and in English,
# at a phone's width, light and dark, by a headless Chromium in an Alpine
# container. Look at them before merging a change to the page.
#   sh firmware-arm/v1-relay/test/page-shots.sh [OUTDIR]    (default: test/shots)
set -eu
cd "$(dirname "$0")/.."
OUT=${1:-$PWD/test/shots}
mkdir -p "$OUT"
podman run --rm -v "$PWD":/src:Z,ro -v "$OUT":/out:Z -w /src docker.io/library/alpine:3.23 sh -ec '
apk add -q gcc musl-dev chromium font-liberation >/dev/null 2>&1
gcc -std=c11 -Wall -Wextra -Werror -O1 -o /tmp/page_dump test/page_dump.c main/page.c
mkdir /tmp/html && /tmp/page_dump /tmp/html
for f in /tmp/html/*.html; do
  n=$(basename "$f" .html)
  for scheme in dark light; do
    [ $scheme = dark ] && s=0 || s=1
    chromium --headless --no-sandbox --disable-gpu --hide-scrollbars --window-size=390,1500 \
      --blink-settings=preferredColorScheme=$s --screenshot=/out/$n-$scheme.png "file://$f" >/dev/null 2>&1
  done
done
ls /out | wc -l | sed "s/^/shots: /"'
echo "in $OUT"
