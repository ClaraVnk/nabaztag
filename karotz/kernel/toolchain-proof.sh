#!/bin/sh
# Proves that karotz/kernel/Containerfile, with its toolchain from the release
# (not from Alpine), still builds the flash kernel byte for byte.
#   sh karotz/kernel/toolchain-proof.sh <zImage sha256> [toolchain tarball]
# With a tarball, the image takes it from a local server (before it is
# published); without, from the release. The zImage of Terrier OS 1.0.1 is
# 4e9c5954123cc967... (its .ota.tar). One heavy job at a time: the kernel
# build waits on ~/heavy.lock.
set -eu
WANT=$1; TC=${2:-}
HERE=$(cd "$(dirname "$0")" && pwd)
W=$(mktemp -d); trap 'rm -rf "$W"; [ -n "${SRV:-}" ] && kill "$SRV" 2>/dev/null; true' EXIT
ARGS=
if [ -n "$TC" ]; then
    cp "$TC" "$W/"; PORT=$((20000 + $$ % 10000))
    (cd "$W" && exec python3 -m http.server "$PORT" --bind 0.0.0.0 >/dev/null 2>&1) & SRV=$!
    sleep 1
    ARGS="--build-arg TOOLCHAIN_URL=http://host.containers.internal:$PORT/$(basename "$TC")"
fi
# --no-cache: the proof is the Containerfile as written, not a cached layer.
podman build --no-cache $ARGS -t karotz-kernel61-proof -f "$HERE/Containerfile" "$HERE"
mkdir -p "$W/out"
flock -o "$HOME/heavy.lock" podman run --rm -e OUT=/out -v "$W/out:/out:Z" karotz-kernel61-proof > "$W/build.log" 2>&1 || {
    tail -n 40 "$W/build.log"; echo "FAIL: the kernel did not build"; exit 1; }
grep -E "^== |FITS|TOO BIG" "$W/build.log" || true
GOT=$(sha256sum "$W/out/zImage" | cut -d' ' -f1)
podman rmi karotz-kernel61-proof >/dev/null
case "$GOT" in
    "$WANT"*) echo "PASS: zImage $GOT" ;;
    *) echo "FAIL: zImage $GOT, want $WANT"; exit 1 ;;
esac
