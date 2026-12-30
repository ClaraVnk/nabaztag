#!/bin/sh
# The relay's box, printable: the apps' icon traced into logo.svg, then the
# base, the lid and the logo's insert as STLs in out/, and the lid with
# its logo in place as one two-part 3MF for a multi-colour printer (OpenSCAD and potrace
# in an Alpine container).
#   sh firmware-arm/v1-relay/box/render.sh                  the SuperMini's: out/relay-*.stl
#   BOARD=xiao sh firmware-arm/v1-relay/box/render.sh       the XIAO's, its antenna inside: out/relay-xiao-*.stl
#   BOARD=xiao ANTENNA=slot sh .../render.sh                the XIAO's, its antenna outside: out/relay-xiao-slot-*.stl
set -eu
cd "$(dirname "$0")"
BOARD=${BOARD:-supermini} ANTENNA=${ANTENNA:-inside}
case "$BOARD-$ANTENNA" in
  supermini-*) N=relay ;;
  xiao-inside) N=relay-xiao ;;
  xiao-slot)   N=relay-xiao-slot ;;
  *) echo "BOARD=supermini or xiao; ANTENNA=inside or slot" >&2; exit 2 ;;
esac
mkdir -p out
podman run --rm -v "$PWD":/w:z -w /w -e N="$N" -e BOARD="$BOARD" -e ANTENNA="$ANTENNA" docker.io/library/alpine:3.23 sh -ec '
apk add -q openscad potrace imagemagick >/dev/null
# White rabbit on violet: the rabbit kept, the rest dropped, holes closed.
magick terrier-icon.png -colorspace gray -threshold 80% -negate -morphology Close Disk:3 /tmp/logo.pbm
potrace -s -o logo.svg /tmp/logo.pbm
D="-D board=\"$BOARD\" -D antenna=\"$ANTENNA\""
for p in base lid logo; do
  openscad -q $D -D "part=\"$p\"" -o out/$N-$p.stl relay-box.scad 2>&1 | grep -v "^$" || true
done
openscad $D -D "part=\"base\"" -o /tmp/x.stl relay-box.scad 2>&1 | grep -o "box .* mm" || true
apk add -q python3 >/dev/null
python3 make3mf.py out/$N-lid.stl out/$N-logo.stl out/$N-lid-logo.3mf'
ls -l out | awk -v n="$N-" 'NR > 1 && index($9, n) == 1 { print "   " $5 " B  " $9 }'
