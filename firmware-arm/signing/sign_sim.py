#!/usr/bin/env python3
"""Sign a .sim firmware image with the Ed25519 private key.

Input format (produced by nabgcc utils/mkfirmware.php):
    '-violet-' + size_hex(8 ASCII) + payload_hex + '-violet-'

Output format (signed):
    <input> + '-sig-' + signature_hex(128 ASCII) + '-sig-'
and with --slh-key (2026-12-10, the second signature; slhdsa.py):
    <input> + '-sig-' + ed25519_hex(128) + '-sig-' + slh_dsa_hex(15,712) + '-sig-'

--add-slh takes a .sim already signed with Ed25519 and appends the SLH-DSA
signature, leaving the Ed25519 one as it is: the way older releases get the
second signature a rabbit on verify_slh needs to go back to them.

The signature is computed over the PLAIN image -- the payload after
`uncrypt`, byte for byte the Nab.bin that gets written to flash. See
simpayload.py: it used to cover the obfuscated payload instead, which the
rabbit can never reproduce because it de-obfuscates before it verifies, and
that mismatch is why no signed .sim had ever installed. The legacy bootloader
stops at the closing '-violet-' so signed .sim remain installable by the
unmodified bootloader — only the NEW bootloader checks the trailer.
"""

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ed25519
import simpayload
import slhdsa

_MAGIC = b"-violet-"
_SIG_MAGIC = b"-sig-"


def _parse_sim(blob: bytes) -> tuple[bytes, bytes]:
    """Return (header_through_close, payload_bytes). Raises ValueError if malformed."""
    if not blob.startswith(_MAGIC):
        raise ValueError("not a .sim file (missing opening -violet- marker)")
    if not blob.endswith(_MAGIC):
        raise ValueError("not a stock .sim (must end with -violet-); is it already signed?")
    size_hex = blob[len(_MAGIC):len(_MAGIC) + 8]
    try:
        twice_size = int(size_hex, 16)
    except ValueError as exc:
        raise ValueError("malformed size header") from exc
    body_hex = blob[len(_MAGIC) + 8 : -len(_MAGIC)]
    if len(body_hex) != twice_size:
        raise ValueError(
            f"size header ({twice_size} hex chars) disagrees with body ({len(body_hex)} hex chars)"
        )
    try:
        payload = bytes.fromhex(body_hex.decode("ascii"))
    except ValueError as exc:
        raise ValueError("body is not hex") from exc
    return blob, payload


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("sim", help="Path to the unsigned .sim")
    p.add_argument(
        "-o", "--out", default=None,
        help="Output path. Defaults to <input>.signed",
    )
    p.add_argument(
        "--priv", default=str(Path.home() / ".nabaztag" / "signing_key.bin"),
        help="Private seed path. Default: ~/.nabaztag/signing_key.bin",
    )
    p.add_argument(
        "--slh-key", default=None,
        help="SLH-DSA-SHAKE-128s private key (PEM): add the second signature",
    )
    p.add_argument(
        "--add-slh", action="store_true",
        help="the input is already signed with Ed25519: only append SLH-DSA "
             "(needs --slh-key; no Ed25519 key read)",
    )
    args = p.parse_args()

    sim_path = Path(args.sim)
    priv_path = Path(args.priv)
    out_path = Path(args.out) if args.out else sim_path.with_suffix(sim_path.suffix + ".signed")

    if args.add_slh:
        if not args.slh_key:
            print("error: --add-slh needs --slh-key", file=sys.stderr)
            return 2
        blob = sim_path.read_bytes()
        cut = blob.rfind(_MAGIC)
        trailer = blob[cut + len(_MAGIC):]
        if not (trailer.startswith(_SIG_MAGIC) and trailer.endswith(_SIG_MAGIC)
                and len(trailer) == 2 * len(_SIG_MAGIC) + 128):
            print("error: --add-slh wants a .sim signed with Ed25519 alone", file=sys.stderr)
            return 2
        _, payload = _parse_sim(blob[:cut + len(_MAGIC)])
        slh = slhdsa.sign(args.slh_key, simpayload.deobfuscate(payload))
        out_path.write_bytes(blob + slh.hex().encode("ascii") + _SIG_MAGIC)
        print(f"SLH-DSA added to {sim_path.name} → {out_path}")
        return 0

    if not priv_path.is_file():
        print(f"error: private seed not found at {priv_path}. Run gen_key.py first.", file=sys.stderr)
        return 2

    priv = priv_path.read_bytes()
    if len(priv) != 32:
        print(f"error: private seed must be 32 bytes, got {len(priv)}", file=sys.stderr)
        return 2

    blob, payload = _parse_sim(sim_path.read_bytes())
    signed_over = simpayload.deobfuscate(payload)
    sig = ed25519.sign(priv, signed_over)
    signed = blob + _SIG_MAGIC + sig.hex().encode("ascii") + _SIG_MAGIC
    if args.slh_key:
        signed += slhdsa.sign(args.slh_key, signed_over).hex().encode("ascii") + _SIG_MAGIC

    out_path.write_bytes(signed)
    print(f"signed {sim_path.name} → {out_path}")
    print(f"  payload bytes : {len(payload)} (signature covers the plain image)")
    print(f"  signature hex : {sig.hex()}")
    print(f"  SLH-DSA       : {'yes' if args.slh_key else 'no'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
