#!/usr/bin/env python3
"""The bridge's images, signed twice (main/sig.c, main/ota.c), and a v1
Reborn's PIC images, signed twice with a pair of keys of their own.

    sign-bridge.py keys   <dir>                 the bridge's pair: ed25519.pem, mldsa65.pem,
                                                and bridge_pubkey.h for the build
    sign-bridge.py sign   <image> <out> --ed <pem> --ml <pem>
    sign-bridge.py verify <signed> --pub <bridge_pubkey.h>
    sign-bridge.py keys-pic   <dir>             the PIC images' pair: ed25519.pem, mldsa65.pem,
                                                and reborn_pubkey.h for the bridge's build
    sign-bridge.py sign-pic   <app-25-N.bin> <out> --ed <pem> --ml <pem>
    sign-bridge.py verify-pic <signed> --pub <reborn_pubkey.h>

keys and keys-pic write the private halves to <dir> (files of mode 600, in
a directory that holds no key yet: nothing is ever written over) and print
the public halves only.

A signed image: "NBS1", the image's length (4, big-endian), Ed25519's
signature (64), ML-DSA-65's (3309), the image. Both sign DOMAIN + the
image's SHA-256. OpenSSL 3.5 or later does both (ML-DSA: pure, empty
context, as the Karotz's make-ota.py). The private keys never go in the
repository: the release's are the CI's secrets (RUNBOOK).

sign-pic and verify-pic are for a v1 Reborn's PIC image (the native
firmware built LINK=esp, `v1-native/mkimage.py raw`; release v1-reborn-N):
the same container under PIC_DOMAIN and under the PIC images' own pair
(keys-pic; Clara, 2026-12-23: "des clés dédiées". Until then the bridge's
pair signed both). A signature of one kind of image is none of the other,
twice over: the bridge's keys leaked sign no PIC image, the PIC's no
bridge image, and each pair is replaced without the other. The PIC cannot
check either signature: its bridge does before it gives it the image
(main/upd.c, REBORN.md 6). sign-pic refuses a file that is not such an
image.
"""
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

DOMAIN = b"nabaztag v1-bridge image 1\n"
PIC_DOMAIN = b"nabaztag v1-reborn image 1\n"
ED, ML = 64, 3309


def ossl(*args, data=None) -> bytes:
    return subprocess.run(["openssl", *args], input=data, capture_output=True, check=True).stdout


def message(image: bytes, domain: bytes = DOMAIN) -> bytes:
    return domain + hashlib.sha256(image).digest()


def raw_pub(pem: Path, n: int) -> bytes:
    der = ossl("pkey", "-in", str(pem), "-pubout", "-outform", "DER")
    return der[-n:]


def carray(name: str, b: bytes) -> str:
    rows = ",\n".join("  " + ", ".join(f"0x{x:02x}" for x in b[i:i + 12]) for i in range(0, len(b), 12))
    return f"static const unsigned char {name}[{len(b)}] = {{\n{rows}\n}};\n"


# The arrays of each pair's header: the bridge's build takes both files
# (main/sig.c), and a header of one kind is never read as the other's.
BRIDGE_KEYS = ("bridge_pubkey", "bridge_pubkey_mldsa")
PIC_KEYS = ("reborn_pubkey", "reborn_pubkey_mldsa")


def keys(d: Path, names: tuple = BRIDGE_KEYS) -> None:
    what = "v1 bridge's image" if names == BRIDGE_KEYS else "v1 Reborn's PIC image"
    d.mkdir(parents=True, exist_ok=True)
    ed, ml, h = d / "ed25519.pem", d / "mldsa65.pem", d / f"{names[0]}.h"
    for f in (ed, ml, h):
        if f.exists():
            sys.exit(f"{f} exists: a key is never written over (choose an empty directory)")
    old = os.umask(0o077)               # the private halves: their owner's only
    try:
        ossl("genpkey", "-algorithm", "ED25519", "-out", str(ed))
        ossl("genpkey", "-algorithm", "ML-DSA-65", "-out", str(ml))
    finally:
        os.umask(old)
    pub_ed, pub_ml = raw_pub(ed, 32), raw_pub(ml, 1952)
    h.write_text(
        f"/* The {what} signing keys, public halves (tools/sign-bridge.py). */\n"
        + carray(names[0], pub_ed) + carray(names[1], pub_ml))
    # the public halves, and only them
    print(f"{what} keys, in {d}:")
    print(f"  private, never shown: {ed.name}, {ml.name}")
    print(f"  public, for the build: {h.name}")
    print(f"  Ed25519 public key: {pub_ed.hex()}")
    print(f"  ML-DSA-65 public key, SHA-256: {hashlib.sha256(pub_ml).hexdigest()}")


def sign_msg(msg: bytes, ed: Path, ml: Path) -> tuple[bytes, bytes]:
    with tempfile.NamedTemporaryFile() as m:
        m.write(msg); m.flush()
        s_ed = ossl("pkeyutl", "-sign", "-rawin", "-inkey", str(ed), "-in", m.name)
        s_ml = ossl("pkeyutl", "-sign", "-rawin", "-inkey", str(ml), "-in", m.name)
    assert len(s_ed) == ED and len(s_ml) == ML, (len(s_ed), len(s_ml))
    return s_ed, s_ml


def sign(image: Path, out: Path, ed: Path, ml: Path, domain: bytes = DOMAIN) -> None:
    img = image.read_bytes()
    if domain == PIC_DOMAIN:
        # mkimage.py's header at 0x40: "NBV1", 1, the board, the version, the length
        if img[0x40:0x45] != b"NBV1\x01" or img[0x45] not in (0x25, 0x27) \
                or struct.unpack_from("<I", img, 0x48)[0] != len(img):
            sys.exit(f"{image.name}: not a v1 application image (mkimage.py raw)")
    s_ed, s_ml = sign_msg(message(img, domain), ed, ml)
    out.write_bytes(b"NBS1" + struct.pack(">I", len(img)) + s_ed + s_ml + img)


def parse_h(h: Path) -> dict:
    out = {}
    for name, body in re.findall(r"(\w+)\[\d+\] = \{([^}]*)\}", h.read_text()):
        out[name] = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2})", body))
    return out


def verify(signed: Path, pub: Path, domain: bytes = DOMAIN, names: tuple = BRIDGE_KEYS) -> bool:
    b = signed.read_bytes()
    if b[:4] != b"NBS1" or struct.unpack(">I", b[4:8])[0] != len(b) - 8 - ED - ML:
        return False
    s_ed, s_ml, img = b[8:8 + ED], b[8 + ED:8 + ED + ML], b[8 + ED + ML:]
    return verify_msg(message(img, domain), s_ed, s_ml, pub, names)


def verify_msg(msg: bytes, s_ed: bytes, s_ml: bytes, pub: Path, names: tuple = BRIDGE_KEYS) -> bool:
    k = parse_h(pub) if pub.is_file() else {}
    if len(k.get(names[0], b"")) != 32 or len(k.get(names[1], b"")) != 1952:
        print(f"{pub}: not the public keys {names[0]} and {names[1]}")
        return False
    ok = True
    with tempfile.TemporaryDirectory() as t:
        t = Path(t)
        (t / "m").write_bytes(msg)
        for name, sig, alg, prefix in (
                (names[0], s_ed, "ED25519", bytes.fromhex("302a300506032b6570032100")),
                (names[1], s_ml, "ML-DSA-65", bytes.fromhex("308207b2300b0609608648016503040312038207a100"))):
            (t / "k.der").write_bytes(prefix + k[name])
            (t / "s").write_bytes(sig)
            r = subprocess.run(["openssl", "pkeyutl", "-verify", "-rawin", "-pubin", "-keyform", "DER",
                                "-inkey", str(t / "k.der"), "-in", str(t / "m"), "-sigfile", str(t / "s")],
                               capture_output=True)
            print(f"{alg}: {'good' if r.returncode == 0 else 'BAD'}")
            ok &= r.returncode == 0
    return ok


if __name__ == "__main__":
    a = sys.argv[1:]
    if a[:1] == ["keys"] and len(a) == 2:
        keys(Path(a[1]))
    elif a[:1] == ["sign"] and len(a) == 7 and a[3] == "--ed" and a[5] == "--ml":
        sign(Path(a[1]), Path(a[2]), Path(a[4]), Path(a[6]))
    elif a[:1] == ["verify"] and len(a) == 4 and a[2] == "--pub":
        sys.exit(0 if verify(Path(a[1]), Path(a[3])) else 1)
    elif a[:1] == ["keys-pic"] and len(a) == 2:
        keys(Path(a[1]), PIC_KEYS)
    elif a[:1] == ["sign-pic"] and len(a) == 7 and a[3] == "--ed" and a[5] == "--ml":
        sign(Path(a[1]), Path(a[2]), Path(a[4]), Path(a[6]), PIC_DOMAIN)
    elif a[:1] == ["verify-pic"] and len(a) == 4 and a[2] == "--pub":
        sys.exit(0 if verify(Path(a[1]), Path(a[3]), PIC_DOMAIN, PIC_KEYS) else 1)
    else:
        sys.exit(__doc__)
