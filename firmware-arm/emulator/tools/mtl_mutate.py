#!/usr/bin/env python3
"""Break a Metal bytecode on purpose, one rule of vm_verify at a time.

    python3 -I tools/mtl_mutate.py <runtime.hybrid> <outdir>

Writes <outdir>/<rule>.hybrid for each rule loaderCheck() enforces
(apply-mods.py VM_VERIFY_C), each the real runtime with one thing wrong in
the function the runtime starts with (its last, `main`), so the bootloader
reaches it: tools/vm-verify-proof.sh serves each one to the emulated rabbit,
with and without vm_verify. Clara, 2026-12-24: « durcir » le Metal.
"""
from __future__ import annotations

import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import mtl_dis  # noqa: E402


def wrap(body: bytes) -> bytes:
    return b"amber" + f"{len(body):08x}".encode() + body + b"Mind"


def main() -> int:
    src, out = Path(sys.argv[1]), Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    bc = mtl_dis.parse(src)
    raw = bytearray(bc.raw)
    g, c = bc.globals_size, bc.code_size
    code_at = g + 4
    tab_at = code_at + c + 2
    main_fn = bc.functions[-1]
    first = [i for i in main_fn.insns]

    def put(name: str, body: bytes) -> None:
        (out / f"{name}.hybrid").write_bytes(wrap(bytes(body)))
        print(f"{name}: {len(body)} bytes")

    # 3: the function table runs past the end (one entry more than there is)
    b = bytearray(raw)
    struct.pack_into("<H", b, code_at + c, bc.nbfun + 1)
    put("r3-table", b)
    # 5: main starts past the code
    b = bytearray(raw)
    struct.pack_into("<i", b, tab_at + 4 * (bc.nbfun - 1), c + 1000)
    put("r5-start", b)
    # 7: the first local access in the bytecode reaches past its frame
    # (main reads none: the first function that does)
    hit = next(((pc, f) for f in bc.functions for pc, op, m, a in f.insns if op in (7, 40)), None)
    if hit:
        b = bytearray(raw)
        b[code_at + hit[0] + 1] = 250
        put("r7-local", b)
    # 9: the first jump of main lands one byte into an instruction
    for pc, op, m, a in first:
        if op in (28, 29):
            b = bytearray(raw)
            off = struct.unpack_from("<H", b, code_at + pc + 1)[0]
            struct.pack_into("<H", b, code_at + pc + 1, off + 1)
            put("r9-jump", b)
            break
    # 10: main's last ret is gone: it falls off its end
    b = bytearray(raw)
    last_pc = main_fn.insns[-1][0]
    b[code_at + last_pc] = 4            # OPnil instead of OPret
    put("r10-falls", b)
    # 1: the bytes stop before the code does
    put("r1-short", raw[: g + 4 + c // 2])
    return 0


if __name__ == "__main__":
    sys.exit(main())
