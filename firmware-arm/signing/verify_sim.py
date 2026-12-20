#!/usr/bin/env python3
"""Verify a signed .sim against the embedded public key.

Reads the pubkey from firmware-arm/keys/signing_pubkey.h (the same one
that gets compiled into the firmware), so a successful verify here means
the firmware will also accept it.
"""

import argparse
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ed25519
import simpayload
import slhdsa

_MAGIC = b"-violet-"
_SIG_MAGIC = b"-sig-"


def _read_pubkey_from_header(path: Path) -> bytes:
    text = path.read_text(encoding="utf-8")
    matches = re.findall(r"0x([0-9a-fA-F]{2})", text)
    if len(matches) < 32:
        raise ValueError(f"expected 32 bytes in pubkey header, found {len(matches)}")
    return bytes(int(m, 16) for m in matches[:32])


def _split_signed(blob: bytes) -> tuple[bytes, bytes, bytes | None]:
    """Return (payload, Ed25519 signature, SLH-DSA signature or None).
    Raises if malformed/unsigned."""
    if not blob.startswith(_MAGIC):
        raise ValueError("not a .sim file")
    cut = blob.rfind(_MAGIC)
    inner, trailer = blob[:cut + len(_MAGIC)], blob[cut + len(_MAGIC):]
    # -sig-<128 hex>-sig-, then optionally <15,712 hex>-sig- (slhdsa.py)
    parts = trailer.split(_SIG_MAGIC)
    if len(parts) not in (3, 4) or parts[0] or parts[-1]:
        raise ValueError("not signed, or a malformed -sig- trailer")
    if len(parts[1]) != 128:
        raise ValueError(f"signature is {len(parts[1])} hex chars, expected 128")
    if len(parts) == 4 and len(parts[2]) != 2 * slhdsa.SIG_LEN:
        raise ValueError(f"SLH-DSA signature is {len(parts[2])} hex chars, expected {2 * slhdsa.SIG_LEN}")
    sig = bytes.fromhex(parts[1].decode("ascii"))
    slh = bytes.fromhex(parts[2].decode("ascii")) if len(parts) == 4 else None
    payload = bytes.fromhex(inner[len(_MAGIC) + 8:-len(_MAGIC)].decode("ascii"))
    return payload, sig, slh


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("sim", help="Path to the signed .sim")
    p.add_argument(
        "--pub-header",
        default=str(Path(__file__).resolve().parent.parent / "keys" / "signing_pubkey.h"),
    )
    p.add_argument(
        "--extract", metavar="OUT",
        help="when the signature verifies, write the plain image (the Nab.bin "
             "the JTAG station flashes) to OUT",
    )
    p.add_argument(
        "--slh-header", default=None,
        help="SLH-DSA public key header (keys/slh_pubkey.h): require and check "
             "the second signature too, as a verify_slh rabbit does",
    )
    args = p.parse_args()

    pub = _read_pubkey_from_header(Path(args.pub_header))
    try:
        payload, sig, slh = _split_signed(Path(args.sim).read_bytes())
    except ValueError as exc:
        print(f"verify({Path(args.sim).name}) = False  ({exc})")
        return 1
    # The plain image, which is what the rabbit verifies. See simpayload.py.
    ok = ed25519.verify(pub, simpayload.deobfuscate(payload), sig)
    print(f"verify({Path(args.sim).name}, key={Path(args.pub_header).name}) = {ok}")
    if args.slh_header:
        good = slh is not None and slhdsa.verify(
            slhdsa.read_pubkey(args.slh_header), simpayload.deobfuscate(payload), slh)
        print(f"verify_slh({Path(args.sim).name}, key={Path(args.slh_header).name}) = {good}"
              + ("" if slh is not None else "  (no SLH-DSA signature)"))
        ok = ok and good
    if ok and args.extract:
        Path(args.extract).write_bytes(simpayload.deobfuscate(payload))
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
