#!/usr/bin/env python3
"""The second signature of an update, SLH-DSA, as a session resource.

2026-12-10. From Naboot 1.2.1.7 (firmware-arm/apply-mods.py, verify_slh)
verifySig takes Ed25519 then SLH-DSA-SHAKE-128s: 64 + 7,856 bytes, and
refuses anything else. 15,712 more hex digits do not belong in an XMPP
order, and fwota's header block stops at 8 KB (patch_http_cap.py), so the
SLH-DSA signature comes as what the session already carries well: a raw
resource, named at the end of the order.

    FW res:N <128 hex> pq:M                              (patch_ota_in_session.py)
    FW https://host/path#r<N>@<time> <128 hex> pq:M      (patch_ota_https.py)

The warren sends resource M after the image (an image announce empties the
resource store). XmppPqCut takes ` pq:M` off the order before the two
parsers above see it, so they read the order they always did, and leaves
the resource's bytes in g_ota_pq; ota_flash, the one gate, appends them to
the Ed25519 signature before verifySig. No ` pq:` (a firmware before
1.2.1.7, which would refuse 7,920 bytes): the gate is what it was. A ` pq:`
whose resource did not arrive leaves the signature at 64 bytes, and a
verify_slh firmware refuses it -- red, nothing written.

The plain-URL path (flashFromUrl) carries no second signature: the warren
sends a 1.2.1.7 rabbit its updates in the session or over HTTPS, never so.

Applied to main.mtl and fwota.mtl in a sources directory, after
patch_ota_in_session.py and patch_ota_https.py. Idempotent.
"""
from __future__ import annotations

import sys
from pathlib import Path

MARKER = "/* ota-pq */"

GATE_OLD = "fun ota_flash firm sig=\n\tled 2 OTA_STEP_RUN;\n"
GATE_NEW = ("/* ota-pq */\n"
            "// SLH-DSA, from the resource the order named (patch_ota_pq.py),\n"
            "// to follow the Ed25519 signature into verifySig; nil when none.\n"
            "var g_ota_pq;;\n\n"
            "fun ota_flash firm sig=\n\tled 2 OTA_STEP_RUN;\n"
            "\tif g_ota_pq!=nil then (set sig=strcat sig g_ota_pq; set g_ota_pq=nil; 0);\n")

TAKE_ANCHOR = "/* ota-in-session: the FW command */\n"
CUT_FUN = '''/* ota-pq */
// The order without its trailing ` pq:M`, the bytes of resource M left in
// g_ota_pq (nil without one, or when M is not in the store).
fun XmppPqCut val=
	set g_ota_pq=nil;
	let if val==nil then nil else strstr val " pq:" 0 -> k in
	if k==nil then val
	else let XmppResFind XmppResStore (atoi strsub val k+4 nil) -> d in
	(
		if d!=nil then set g_ota_pq=strcatlist d;
		strsub val 0 k
	);;

'''

FW_OLD = ('\t\telse if !strcmp key "FW" then (if !(XmppFwTake val) then '
          'if !(XmppFwHttps val) then flashFromUrl val;0)\n')
FW_NEW = ('\t\telse if !strcmp key "FW" then (let XmppPqCut val -> val in '
          'if !(XmppFwTake val) then if !(XmppFwHttps val) then flashFromUrl val;0)\n')


def _read(p: Path) -> tuple[str, str]:
    raw = p.read_bytes()
    try:
        return raw.decode("utf-8"), "utf-8"
    except UnicodeDecodeError:
        return raw.decode("latin-1"), "latin-1"   # main.mtl carries 8-bit comments


def patch(src: Path) -> bool:
    main, fw = src / "main.mtl", src / "fwota.mtl"
    m, menc = _read(main)
    f, fenc = _read(fw)
    if MARKER in m:
        print(f"[skip] {main}: the second signature already rides the session")
        return False
    for what, text, needle in (("ota_flash", f, GATE_OLD), ("XmppFwTake", m, TAKE_ANCHOR),
                               ("the FW command", m, FW_OLD)):
        if text.count(needle) != 1:
            sys.exit(f"FAIL {src}: expected one {what}, found {text.count(needle)} "
                     "(patch_ota_in_session.py and patch_ota_https.py first)")
    f = f.replace(GATE_OLD, GATE_NEW, 1)
    m = m.replace(TAKE_ANCHOR, CUT_FUN + TAKE_ANCHOR, 1).replace(FW_OLD, FW_NEW, 1)
    for s in (GATE_NEW, CUT_FUN, FW_NEW):
        assert s.isascii(), "what we insert must be ASCII: main.mtl is latin-1"
    fw.write_bytes(f.encode(fenc))
    main.write_bytes(m.encode(menc))
    print(f"[ok]   {src}: `FW ... pq:M` adds the SLH-DSA signature of resource M")
    return True


def main() -> int:
    if len(sys.argv) != 2:
        sys.exit(f"usage: {Path(sys.argv[0]).name} <path/to/sources>")
    patch(Path(sys.argv[1]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
