#!/bin/sh
# What .github/workflows/release-v1-reborn.yml publishes, made here with
# keys of the proof's own: both boards' PIC images built LINK=esp, without
# a rabbit's key (`mkimage.py raw`), each signed Ed25519 + ML-DSA-65 under
# the PIC's domain with the PIC images' own pair (sign-bridge.py keys-pic,
# sign-pic), verified; other keys, the bridge's keys, a byte changed, a
# bridge-domain signature and a file that is no image refused.
# With --terrier <checkout>, the Terrier's own releases.py takes that
# release from a GitHub played by files (no network) with its own reader of
# the PIC images' key (v1reborn.pic_pubkey), keeps the images, and refuses
# other keys, the bridge's keys and a changed image. PASS or FAIL. About two minutes.
#
#   tools/v1-reborn-release-proof.sh [--terrier <checkout>]   from firmware-arm/emulator, with podman
#                                                             and OpenSSL 3.5 or later
set -eu
cd "$(dirname "$0")/../../v1-native"
SIGN=../v1-esp32/tools/sign-bridge.py
V=31 TAG=v1-reborn-31
OUT=$(mktemp -d)
chmod 755 "$OUT"
fail() { echo "FAIL: $*"; exit 1; }
TERRIER=""
if [ "${1:-}" = --terrier ]; then
  [ -f "${2:-}/terrier/v1reborn.py" ] || fail "no Terrier checkout with v1reborn.py at ${2:-}"
  TERRIER=$(cd "$2" && pwd)
fi
podman image exists v1native-toolchain || podman build -q -t v1native-toolchain -f Containerfile . >/dev/null

echo "== build: boards 25 and 27, LINK=esp, version $V"
mkdir "$OUT/dist"
for DEV in 18f6525 18f6627; do
  podman run --rm -v "$PWD":/src:Z -w /src v1native-toolchain sh -c \
    "make DEV=$DEV LINK=esp clean >/dev/null && make DEV=$DEV LINK=esp loader app APP_VERSION=$V >/dev/null && make DEV=$DEV LINK=esp size APP_VERSION=$V" \
    | sed 's/^/   /' || fail "build $DEV"
  B=25; [ $DEV = 18f6525 ] || B=27
  python3 mkimage.py raw --app out/$DEV/app-$V.hex --out "$OUT/dist/app-$B-$V.bin" | sed 's/^/   /'
done

echo "== each image signed twice"
# k the PIC images' pair, k2 another, kb a bridge's
python3 $SIGN keys-pic "$OUT/k" >/dev/null && python3 $SIGN keys-pic "$OUT/k2" >/dev/null && python3 $SIGN keys "$OUT/kb" >/dev/null
[ "$(stat -c %a "$OUT/k/ed25519.pem" "$OUT/k/mldsa65.pem" | sort -u)" = 600 ] || fail "a private key others can read"
python3 $SIGN keys-pic "$OUT/k" >/dev/null 2>&1 && fail "keys written over"
PUB="$OUT/k/reborn_pubkey.h"
mkdir "$OUT/other" "$OUT/spoilt" "$OUT/bridgekeys"
for B in 25 27; do
  f=app-$B-$V
  python3 $SIGN sign-pic "$OUT/dist/$f.bin" "$OUT/dist/$f.signed" --ed "$OUT/k/ed25519.pem" --ml "$OUT/k/mldsa65.pem"
  python3 $SIGN verify-pic "$OUT/dist/$f.signed" --pub "$PUB" | sed "s/^/   board $B /"
  python3 $SIGN verify-pic "$OUT/dist/$f.signed" --pub "$PUB" >/dev/null || fail "$f does not verify"
  python3 $SIGN verify-pic "$OUT/dist/$f.signed" --pub "$OUT/k2/reborn_pubkey.h" >/dev/null && fail "other keys verify $f"
  python3 $SIGN verify-pic "$OUT/dist/$f.signed" --pub "$OUT/kb/bridge_pubkey.h" >/dev/null && fail "$f verifies under a bridge's public keys"
  python3 $SIGN verify "$OUT/dist/$f.signed" --pub "$OUT/kb/bridge_pubkey.h" >/dev/null && fail "$f verifies as a bridge image"
  # the bridge's keys sign no PIC image: signed as the release would with them, refused
  python3 $SIGN sign-pic "$OUT/dist/$f.bin" "$OUT/bridgekeys/$f.signed" --ed "$OUT/kb/ed25519.pem" --ml "$OUT/kb/mldsa65.pem"
  python3 $SIGN verify-pic "$OUT/bridgekeys/$f.signed" --pub "$PUB" >/dev/null && fail "the bridge's keys verify $f"
  # nor the PIC's keys a bridge image
  python3 $SIGN sign "$OUT/dist/$f.bin" "$OUT/$f.asbridge" --ed "$OUT/k/ed25519.pem" --ml "$OUT/k/mldsa65.pem"
  python3 $SIGN verify "$OUT/$f.asbridge" --pub "$OUT/kb/bridge_pubkey.h" >/dev/null && fail "the PIC's keys verify a bridge image"
  python3 $SIGN sign-pic "$OUT/dist/$f.bin" "$OUT/other/$f.signed" --ed "$OUT/k2/ed25519.pem" --ml "$OUT/k2/mldsa65.pem"
  cp "$OUT/dist/$f.signed" "$OUT/spoilt/$f.signed"
done
printf '\001' | dd of="$OUT/spoilt/app-25-$V.signed" bs=1 seek=9000 conv=notrunc 2>/dev/null
python3 $SIGN verify-pic "$OUT/spoilt/app-25-$V.signed" --pub "$PUB" >/dev/null && fail "a changed image verifies"
python3 $SIGN sign-pic "$PUB" "$OUT/x.signed" --ed "$OUT/k/ed25519.pem" --ml "$OUT/k/mldsa65.pem" 2>/dev/null && fail "a file that is no image was signed"
rm -f "$OUT"/k*/ed25519.pem "$OUT"/k*/mldsa65.pem "$OUT"/dist/*.bin
echo "   good with the PIC images' keys; other keys, the bridge's keys, a byte changed, the bridge's domain: refused"

if [ -n "$TERRIER" ]; then
  echo "== the Terrier's releases.py takes it"
  cat > "$OUT/take.py" <<'PY'
import json, os, sys
from pathlib import Path
sys.path.insert(0, "/terrier")
from terrier import outbound, releases, v1native, v1reborn
out, tag = Path(sys.argv[1]), sys.argv[2]
# The Terrier's own reader of the PIC images' key (its v1reborn.pic_pubkey):
# a bridge's header in its place is no key, and no file is no key.
os.environ["TERRIER_V1_REBORN_PUBKEY"] = str(out / "kb/bridge_pubkey.h")
assert v1reborn.pic_pubkey() is None, "the Terrier reads a bridge's header as the PIC images' key"
os.environ["TERRIER_V1_REBORN_PUBKEY"] = str(out / "none.h")
assert v1reborn.pic_pubkey() is None
os.environ["TERRIER_V1_REBORN_PUBKEY"] = str(out / "k/reborn_pubkey.h")
pub = v1reborn.pic_pubkey()
assert pub and len(pub) == 32

class R:
    def __init__(self, b): self.b = b
    def read(self, n): return self.b[:n]
    def __enter__(self): return self
    def __exit__(self, *a): return False

def release(d):
    return [{"tag_name": tag, "assets": [{"name": p.name, "browser_download_url": str(p)} for p in sorted((out / d).iterdir())]}]

outbound.open_stream = lambda url, **kw: R(Path(url).read_bytes())    # GitHub, played by the files
def take(d, key, ota):
    try:
        return releases.sync_v1_reborn(str(out / ota), key, release(d))
    except releases.Failed as e:
        return f"refused ({e})"

got = take("dist", pub, "ota")
kept = {b: sorted(v1native.images(out / "ota", b, reborn=True)) for b in v1native.BOARDS}
assert got == tag and kept == {0x25: [31], 0x27: [31]}, (got, kept)
print(f"   {tag} taken: boards 25 and 27, version 31")
for name, d in (("other keys", "other"), ("the bridge's keys", "bridgekeys"), ("an image changed", "spoilt")):
    r = take(d, pub, "ota-" + d)
    assert r.startswith("refused"), (name, r)
    assert not any(v1native.images(out / ("ota-" + d), b, reborn=True) for b in v1native.BOARDS), name
    print(f"   {name}: {r}, nothing kept")
PY
  podman run --rm -v "$OUT":"$OUT":z -v "$TERRIER/terrier":/terrier/terrier:z,ro docker.io/library/python:3.13-alpine \
    python3 "$OUT/take.py" "$OUT" $TAG || fail "the Terrier did not take the release ($OUT)"
fi
T=""; [ -z "$TERRIER" ] || T="; the Terrier reads the PIC images' key (never a bridge's header), takes them with releases.py and refuses other keys, the bridge's keys and a changed image"
echo "PASS v1-reborn-release: both boards' images built without a rabbit's key, each signed Ed25519 + ML-DSA-65 with the PIC images' own keys and verified; other keys, the bridge's keys, a changed image, the bridge's domain refused$T ($OUT)"
