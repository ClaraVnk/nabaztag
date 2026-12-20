#!/bin/sh
# The box's picture: the STLs of render.sh in Blender (Alpine's), rendered
# with EEVEE on the machine's GPU (/dev/dri; Mesa's radeonsi on the dev VM's
# Radeon). Leaves out/relay-preview.png.
#   sh firmware-arm/v1-relay/box/preview.sh
set -eu
cd "$(dirname "$0")"
[ -f out/relay-lid.stl ] || sh render.sh
podman run --rm --device /dev/dri --group-add keep-groups --security-opt label=disable \
  -v "$PWD":/w -w /w docker.io/library/alpine:3.23 sh -ec '
apk add -q blender mesa-dri-gallium mesa-egl mesa-gl mesa-vulkan-ati vulkan-loader >/dev/null
blender -b --python preview.py -- out out/relay-preview.png 2>&1 | grep -E "Saved|Error" || true'
