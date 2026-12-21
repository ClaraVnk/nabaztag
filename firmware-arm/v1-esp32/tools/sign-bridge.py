#!/usr/bin/env python3
"""The bridge's images, signed twice (main/sig.c, main/ota.c).

    sign-bridge.py keys   <dir>                 a key pair: ed25519.pem, mldsa65.pem,
                                                and bridge_pubkey.h for the build
    sign-bridge.py sign   <image> <out> --ed <pem> --ml <pem>
    sign-bridge.py verify <signed> --pub <bridge_pubkey.h>

A signed image: "NBS1", the image's length (4, big-endian), Ed25519's
signature (64), ML-DSA-65's (3309), the image. Both sign DOMAIN + the
image's SHA-256. OpenSSL 3.5 or later does both (ML-DSA: pure, empty
context, as the Karotz's make-ota.py). The private keys never go in the
repository: the release's are the CI's secrets (RUNBOOK).
"""
import hashlib
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

DOMAIN = b"nabaztag v1-bridge image 1\n"
ED, ML = 64, 3309


def ossl(*args, data=None) -> bytes:
    return subprocess.run(["openssl", *args], input=data, capture_output=True, check=True).stdout


def message(image: bytes) -> bytes:
    return DOMAIN + hashlib.sha256(image).digest()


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


def sign(image: Path, out: Path, ed: Path, ml: Path) -> None:
    img = image.read_bytes()
    with tempfile.NamedTemporaryFile() as m:
        m.write(message(img)); m.flush()
        s_ed = ossl("pkeyutl", "-sign", "-rawin", "-inkey", str(ed), "-in", m.name)
        s_ml = ossl("pkeyutl", "-sign", "-rawin", "-inkey", str(ml), "-in", m.name)
    assert len(s_ed) == ED and len(s_ml) == ML, (len(s_ed), len(s_ml))
    out.write_bytes(b"NBS1" + struct.pack(">I", len(img)) + s_ed + s_ml + img)


def parse_h(h: Path) -> dict:
    out = {}
    for name, body in re.findall(r"(\w+)\[\d+\] = \{([^}]*)\}", h.read_text()):
        out[name] = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2})", body))
    return out


def verify(signed: Path, pub: Path) -> bool:
    b = signed.read_bytes()
    if b[:4] != b"NBS1" or struct.unpack(">I", b[4:8])[0] != len(b) - 8 - ED - ML:
        return False
    s_ed, s_ml, img = b[8:8 + ED], b[8 + ED:8 + ED + ML], b[8 + ED + ML:]
    k = parse_h(pub)
    ok = True
    with tempfile.TemporaryDirectory() as t:
        t = Path(t)
        (t / "m").write_bytes(message(img))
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
    else:
        sys.exit(__doc__)
