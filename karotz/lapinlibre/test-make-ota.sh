#!/bin/sh
# make-ota.py against a released Terrier OS image, with a throwaway key
# (never the real one): the package is made and signed, --check accepts it,
# and refuses it once one byte of the kernel changed. --verify-img takes the
# image against the package, and refuses a key whose root filesystem changed
# or that carries a file the manifest does not name (Terrier OS review,
# 2026-12-20: the image's own MD5s travel with it).
#
#   podman run --rm -v "$PWD":/w:ro,Z -v <terrier-os-*.img.xz>:/t.img.xz:ro,Z \
#       docker.io/library/alpine:3.22 sh /w/karotz/lapinlibre/test-make-ota.sh
set -eu
apk add -q python3 mtools xz > /dev/null
W=${W:-/w}
python3 -c "import os; open('/tmp/seed', 'wb').write(os.urandom(32))"
python3 - <<'PY'
import sys
sys.path.insert(0, "/w/firmware-arm/signing")
import ed25519
pub = ed25519.secret_to_public(open("/tmp/seed", "rb").read())
open("/tmp/pub.h", "w").write("static const uint8_t k[32] = {" + ", ".join("0x%02x" % b for b in pub) + "};")
PY
python3 "$W/karotz/lapinlibre/make-ota.py" /t.img.xz /tmp/out --priv /tmp/seed
P=$(ls -d /tmp/out/*.ota)
# An update keeps the rabbit's settings: none in the package.
if grep -qE '^[A-Z_]+=.' "$P/lapinlibre.txt"; then
    echo "FAIL: the package sets $(grep -E '^[A-Z_]+=.' "$P/lapinlibre.txt" | cut -d= -f1)"; exit 1
fi
python3 "$W/karotz/lapinlibre/make-ota.py" --check "$P" --pub /tmp/pub.h
python3 "$W/karotz/lapinlibre/make-ota.py" --verify-img /t.img.xz "$P" --pub /tmp/pub.h
python3 "$W/karotz/lapinlibre/make-ota.py" --verify-img /t.img.xz "$P.tar" --pub /tmp/pub.h
xz -dc /t.img.xz > /tmp/t.img && mkdir /tmp/key && mcopy -s -i /tmp/t.img@@1M ::/* /tmp/key/
python3 "$W/karotz/lapinlibre/make-ota.py" --verify-img /tmp/key "$P" --pub /tmp/pub.h
cp -a /tmp/key /tmp/key2 && echo 'reboot' > /tmp/key2/evil.sh
if python3 "$W/karotz/lapinlibre/make-ota.py" --verify-img /tmp/key2 "$P" --pub /tmp/pub.h; then
    echo "FAIL: a key with a file the manifest does not name was taken"; exit 1
fi
printf 'X' | dd of=/tmp/key/rootfs.img.gz bs=1 seek=100 conv=notrunc 2> /dev/null
if python3 "$W/karotz/lapinlibre/make-ota.py" --verify-img /tmp/key "$P" --pub /tmp/pub.h; then
    echo "FAIL: a changed root filesystem was taken for the signed build"; exit 1
fi
printf 'X' | dd of="$P/zImage" bs=1 seek=100 conv=notrunc 2> /dev/null
if python3 "$W/karotz/lapinlibre/make-ota.py" --check "$P" --pub /tmp/pub.h; then
    echo "FAIL: a changed kernel was accepted"; exit 1
fi
echo "PASS: made with no settings, signed, checked, and refused once changed; the image verified, a changed or extra file refused"
