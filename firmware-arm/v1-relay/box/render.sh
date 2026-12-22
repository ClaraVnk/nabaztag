#!/bin/sh
# The relay's box, printable: the apps' icon traced into logo.svg, then the
# base, the lid and the logo's insert as STLs in out/, and the lid with
# its logo in place as one two-part 3MF for a multi-colour printer; for a
# bare board (relay-bare-*) and one with its pins down (relay-pins-*) (OpenSCAD and potrace
# in an Alpine container).
#   sh firmware-arm/v1-relay/box/render.sh
set -eu
cd "$(dirname "$0")"
mkdir -p out
podman run --rm -v "$PWD":/w:z -w /w docker.io/library/alpine:3.23 sh -ec '
apk add -q openscad potrace imagemagick >/dev/null
# White rabbit on violet: the rabbit kept, the rest dropped, holes closed.
magick terrier-icon.png -colorspace gray -threshold 80% -negate -morphology Close Disk:3 /tmp/logo.pbm
potrace -s -o logo.svg /tmp/logo.pbm
# Two boxes (Clara, 2026-12-22): a bare board on rails, and one with its
# header pins soldered pointing down, standing on their tips (taller).
for v in bare:0 pins:8.5; do
  name=${v%%:*}; pins=${v#*:}
  for p in base lid logo; do
    openscad -q -D "part=\"$p\"" -D "pins_below=$pins" -o out/relay-$name-$p.stl relay-box.scad 2>&1 | grep -v "^$" || true
  done
  echo "$name: $(openscad -D "part=\"base\"" -D "pins_below=$pins" -o /tmp/x.stl relay-box.scad 2>&1 | grep -o "box .* mm")"
done
apk add -q python3 >/dev/null
for name in bare pins; do
  python3 make3mf.py out/relay-$name-lid.stl out/relay-$name-logo.stl out/relay-$name-lid-logo.3mf
done'
ls -l out | awk 'NR > 1 { print "   " $5 " B  " $9 }'
