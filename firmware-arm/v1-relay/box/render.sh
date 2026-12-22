#!/bin/sh
# The relay's box, printable: the apps' icon traced into logo.svg, then the
# base, the lid and the logo's insert as STLs in out/, and the lid with
# its logo in place as one two-part 3MF for a multi-colour printer (OpenSCAD and potrace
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
for p in base lid logo; do
  openscad -q -D "part=\"$p\"" -o out/relay-$p.stl relay-box.scad 2>&1 | grep -v "^$" || true
done
openscad -D "part=\"base\"" -o /tmp/x.stl relay-box.scad 2>&1 | grep -o "box .* mm" || true
apk add -q python3 >/dev/null
python3 make3mf.py out/relay-lid.stl out/relay-logo.stl out/relay-lid-logo.3mf'
ls -l out | awk 'NR > 1 { print "   " $5 " B  " $9 }'
