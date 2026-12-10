"""SLH-DSA-SHAKE-128s (FIPS 205) for the Naboot images, through OpenSSL.

The second signature of a .sim beside Ed25519 (2026-12-10). Python has no
SLH-DSA of its own here; OpenSSL 3.5 does, so this shells out to it. Pure
SLH-DSA, empty context: OpenSSL's default, and what crypto/nab_slh.c checks.

    -violet- ... -violet- -sig- <128 hex: Ed25519> -sig- <15,712 hex: SLH-DSA> -sig-

A bootloader before verify_slh stops at the second marker and reads Ed25519
alone; one with it reads both (apply-mods.py, patch_verify_slh).
"""

from __future__ import annotations

import re
import subprocess
import tempfile
from pathlib import Path

PK_LEN = 32
SIG_LEN = 7856
# SubjectPublicKeyInfo for id-slh-dsa-shake-128s (2.16.840.1.101.3.4.3.26),
# as `openssl pkey -pubout -outform DER` writes it, before the 32 key bytes.
_SPKI_PREFIX = bytes.fromhex("3030300b060960864801650304031a032100")


def _openssl(*args: str) -> subprocess.CompletedProcess:
    try:
        return subprocess.run(["openssl", *args], capture_output=True, timeout=120)
    except FileNotFoundError as exc:
        raise RuntimeError("openssl not found: SLH-DSA needs OpenSSL 3.5 or later") from exc


def read_pubkey(header: str | Path) -> bytes:
    """The 32 bytes of keys/slh_pubkey*.h, the header the firmware compiles."""
    text = Path(header).read_text(encoding="utf-8")
    found = re.findall(r"0x([0-9a-fA-F]{2})", text.split("{", 1)[1])
    if len(found) != PK_LEN:
        raise ValueError(f"expected {PK_LEN} bytes in {header}, found {len(found)}")
    return bytes(int(b, 16) for b in found)


def pubkey_of(pem: str | Path) -> bytes:
    """The 32-byte public key of a private key PEM."""
    out = _openssl("pkey", "-in", str(pem), "-pubout", "-outform", "DER")
    if out.returncode or not out.stdout.startswith(_SPKI_PREFIX):
        raise RuntimeError(f"not an SLH-DSA-SHAKE-128s key: {out.stderr.decode()[:200]}")
    return out.stdout[len(_SPKI_PREFIX):]


def sign(pem: str | Path, msg: bytes) -> bytes:
    with tempfile.TemporaryDirectory() as d:
        m, s = Path(d) / "m", Path(d) / "s"
        m.write_bytes(msg)
        out = _openssl("pkeyutl", "-sign", "-rawin", "-inkey", str(pem),
                       "-in", str(m), "-out", str(s))
        if out.returncode:
            raise RuntimeError(f"openssl could not sign: {out.stderr.decode()[:300]}")
        sig = s.read_bytes()
    if len(sig) != SIG_LEN:
        raise RuntimeError(f"signature is {len(sig)} bytes, expected {SIG_LEN}: not SLH-DSA-SHAKE-128s")
    return sig


def verify(pub: bytes, msg: bytes, sig: bytes) -> bool:
    if len(pub) != PK_LEN or len(sig) != SIG_LEN:
        return False
    with tempfile.TemporaryDirectory() as d:
        k, m, s = Path(d) / "k", Path(d) / "m", Path(d) / "s"
        k.write_bytes(_SPKI_PREFIX + pub)
        m.write_bytes(msg)
        s.write_bytes(sig)
        out = _openssl("pkeyutl", "-verify", "-rawin", "-pubin", "-keyform", "DER",
                       "-inkey", str(k), "-in", str(m), "-sigfile", str(s))
    return out.returncode == 0
