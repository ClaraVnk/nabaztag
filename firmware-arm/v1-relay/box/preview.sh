#!/bin/sh
# The box's picture: the STLs of render.sh in Blender (Alpine's), rendered
# with EEVEE on the machine's GPU (/dev/dri; Mesa's radeonsi on the dev VM's
# Radeon). Leaves out/relay-preview.png (BOARD=xiao: out/relay-xiao-preview.png;
# with ANTENNA=slot: out/relay-xiao-slot-preview.png).
#   sh firmware-arm/v1-relay/box/preview.sh
set -eu
cd "$(dirname "$0")"
BOARD=${BOARD:-supermini} ANTENNA=${ANTENNA:-inside}
case "$BOARD-$ANTENNA" in
  supermini-*) N=relay ;;
  xiao-inside) N=relay-xiao ;;
  xiao-slot)   N=relay-xiao-slot ;;
  *) echo "BOARD=supermini or xiao; ANTENNA=inside or slot" >&2; exit 2 ;;
esac
[ -f out/$N-lid.stl ] || BOARD=$BOARD ANTENNA=$ANTENNA sh render.sh
podman run --rm --device /dev/dri --group-add keep-groups --security-opt label=disable \
  -v "$PWD":/w -w /w -e N="$N" docker.io/library/alpine:3.23 sh -ec '
apk add -q blender mesa-dri-gallium mesa-egl mesa-gl mesa-vulkan-ati vulkan-loader >/dev/null
blender -b --python preview.py -- out out/$N-preview.png $N 2>&1 | grep -E "Saved|Error" || true'
