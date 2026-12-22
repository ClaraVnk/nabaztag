#!/usr/bin/env python3
"""The bridge's images, signed twice (main/sig.c, main/ota.c).

    sign-bridge.py keys   <dir>                 a key pair: ed25519.pem, mldsa65.pem,
                                                and bridge_pubkey.h for the build
    sign-bridge.py sign   <image> <out> --ed <pem> --ml <pem>
    sign-bridge.py verify <signed> --pub <bridge_pubkey.h>
    sign-bridge.py sign-pic   <app-25-N.bin> <out> --ed <pem> --ml <pem>
    sign-bridge.py verify-pic <signed> --pub <bridge_pubkey.h>

A signed image: "NBS1", the image's length (4, big-endian), Ed25519's
signature (64), ML-DSA-65's (3309), the image. Both sign DOMAIN + the
image's SHA-256. OpenSSL 3.5 or later does both (ML-DSA: pure, empty
context, as the Karotz's make-ota.py). The private keys never go in the
repository: the release's are the CI's secrets (RUNBOOK).

sign-pic and verify-pic are for a v1 Reborn's PIC image (the native
firmware built LINK=esp, `v1-native/mkimage.py raw`; release v1-reborn-N):
the same container and the same two keys under PIC_DOMAIN, so that a
signature of one kind of image is none of the other. The PIC cannot check
either: its bridge does before it gives it the image (main/upd.c,
REBORN.md 6). sign-pic refuses a file that is not such an image.
"""
import hashlib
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


def keys(d: Path) -> None:
    d.mkdir(parents=True, exist_ok=True)
    ossl("genpkey", "-algorithm", "ED25519", "-out", str(d / "ed25519.pem"))
    ossl("genpkey", "-algorithm", "ML-DSA-65", "-out", str(d / "mldsa65.pem"))
    (d / "bridge_pubkey.h").write_text(
        "/* The v1 bridge's image signing keys, public halves (tools/sign-bridge.py). */\n"
        + carray("bridge_pubkey", raw_pub(d / "ed25519.pem", 32))
        + carray("bridge_pubkey_mldsa", raw_pub(d / "mldsa65.pem", 1952)))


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


def verify(signed: Path, pub: Path, domain: bytes = DOMAIN) -> bool:
    b = signed.read_bytes()
    if b[:4] != b"NBS1" or struct.unpack(">I", b[4:8])[0] != len(b) - 8 - ED - ML:
        return False
    s_ed, s_ml, img = b[8:8 + ED], b[8 + ED:8 + ED + ML], b[8 + ED + ML:]
    return verify_msg(message(img, domain), s_ed, s_ml, pub)


def verify_msg(msg: bytes, s_ed: bytes, s_ml: bytes, pub: Path) -> bool:
    k = parse_h(pub)
    ok = True
    with tempfile.TemporaryDirectory() as t:
        t = Path(t)
        (t / "m").write_bytes(msg)
        for name, sig, alg, prefix in (
                ("bridge_pubkey", s_ed, "ED25519", bytes.fromhex("302a300506032b6570032100")),
                ("bridge_pubkey_mldsa", s_ml, "ML-DSA-65", bytes.fromhex("308207b2300b0609608648016503040312038207a100"))):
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
    elif a[:1] == ["sign-pic"] and len(a) == 7 and a[3] == "--ed" and a[5] == "--ml":
        sign(Path(a[1]), Path(a[2]), Path(a[4]), Path(a[6]), PIC_DOMAIN)
    elif a[:1] == ["verify-pic"] and len(a) == 4 and a[2] == "--pub":
        sys.exit(0 if verify(Path(a[1]), Path(a[3]), PIC_DOMAIN) else 1)
    else:
        sys.exit(__doc__)
