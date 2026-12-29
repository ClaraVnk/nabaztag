#!/usr/bin/env python3
"""Metal bytecode optimiser: `.bin` -> smaller `.bin`, same behaviour.

Clara, 2026-12-24: « update du langage métal pour l'améliorer et le durcir »,
step 1 of two (the compiler, which costs the rabbit nothing; then the VM).
The bootloader bytecode lives in the firmware's flash (dumpbc, 27 KB of
126 976 with 24 bytes left, FLASH-MAP.md), so every byte taken off it here
is a byte of flash, without touching a line of C.

It works on the compiled bytecode, whoever compiled it (mtl_comp.py or the
C++ mtl_compiler), one function at a time, and never renumbers a function
or a global: in this format a function's or a global's number is a plain
integer on the stack (OPintb 5; OPexec), indistinguishable from the number
5, so a renumbering cannot be proven right from the bytes. What it does,
each step only where it provably leaves every path's result the same:

  thread    a jump to a `goto` jumps where that goto goes
  goto-ret  `goto L` where L is `ret` becomes `ret` (2 bytes)
  goto-next `goto L` where L is the next instruction goes (3 bytes)
  else-next `else L` where L is the next instruction becomes `drop` (2)
  dead      instructions no path reaches (after a goto or a ret) go
  push-drop a push with no effect (nil, intb, int, getlocalb, getglobalb,
            dup) followed by `drop` goes, both (the drop only when no jump
            lands on it)
  push-goto a push with no effect followed by `goto L`, where L is `drop`,
            goes and the goto lands after that drop

The VM's tail-call test (vinterp.c TFCtest) follows gotos to a `ret` after
an OPexec, so goto-ret keeps it as it was; push-drop can make a call that
was followed by `nil drop ret` a tail call: the same result, less stack.

    python3 mtl_opt.py in.bin -o out.bin [--stats]
    python3 mtl_opt.py --dumpbc obj/dumpbc.c -o obj/dumpbc.c   # the firmware build (apply-mods mtl_opt)

Stdlib only; reads and writes the "amber…Mind" envelope when there is one.
"""

from __future__ import annotations

import argparse
import struct
import sys
from collections import Counter
from dataclasses import dataclass
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import mtl_dis  # noqa: E402

OP_INTB, OP_INT, OP_NIL, OP_DROP, OP_DUP = 2, 3, 4, 5, 6
OP_GETLOCALB, OP_GOTO, OP_ELSE, OP_GETGLOBALB, OP_RET = 7, 28, 29, 36, 1

_SIZE = {op: (4 if dec is mtl_dis._opi else 2 if dec is mtl_dis._opjmp else 1)
         for op, dec in mtl_dis.OPERAND_DECODERS.items()}
_JUMPS = (OP_GOTO, OP_ELSE)
_PURE_PUSH = (OP_NIL, OP_INTB, OP_INT, OP_GETLOCALB, OP_GETGLOBALB, OP_DUP)


def _check_opcodes() -> None:
    """The numbers above are the VM's (vbc.h through mtl_dis): refuse to
    run against a table that moved them."""
    want = {OP_RET: "OPret", OP_INTB: "OPintb", OP_INT: "OPint", OP_NIL: "OPnil",
            OP_DROP: "OPdrop", OP_DUP: "OPdup", OP_GETLOCALB: "OPgetlocalb",
            OP_GOTO: "OPgoto", OP_ELSE: "OPelse", OP_GETGLOBALB: "OPgetglobalb"}
    for op, name in want.items():
        if mtl_dis.OPCODES.get(op) != name:
            raise SystemExit(f"mtl_opt: opcode {op} is {mtl_dis.OPCODES.get(op)}, not {name}")


@dataclass(eq=False)
class Insn:
    op: int
    arg: bytes = b""          # raw operand bytes (not for jumps)
    target: "Insn | None" = None
    dead: bool = False


class Unsure(Exception):
    """A function this pass does not understand: it is kept byte for byte."""


def _decode(code: bytes, start: int, end: int) -> tuple[int, int, list[Insn], Insn]:
    nargs, nlocals = code[start], struct.unpack_from("<H", code, start + 1)[0]
    base = start + 3
    insns: list[Insn] = []
    at: dict[int, Insn] = {}
    jumps: list[tuple[Insn, int]] = []
    pc = base
    while pc < end:
        op = code[pc]
        if op not in mtl_dis.OPCODES:
            raise Unsure(f"unknown opcode {op}")
        n = _SIZE.get(op, 0)
        if pc + 1 + n > end:
            raise Unsure("truncated instruction")
        ins = Insn(op)
        if op in _JUMPS:
            jumps.append((ins, base + struct.unpack_from("<H", code, pc + 1)[0]))
        else:
            ins.arg = code[pc + 1:pc + 1 + n]
        at[pc] = ins
        insns.append(ins)
        pc += 1 + n
    end_marker = Insn(-1)
    at[end] = end_marker
    for ins, tgt in jumps:
        if tgt not in at:
            raise Unsure(f"jump into the middle of an instruction (0x{tgt:x})")
        ins.target = at[tgt]
    return nargs, nlocals, insns, end_marker


def _encode(nargs: int, nlocals: int, insns: list[Insn], end_marker: Insn) -> bytes:
    pos: dict[int, int] = {}
    pc = 0
    for ins in insns:
        pos[id(ins)] = pc
        pc += 1 + (2 if ins.op in _JUMPS else len(ins.arg))
    pos[id(end_marker)] = pc
    if pc > 0xFFFF:
        raise Unsure("body too long for 16-bit jumps")
    out = bytearray([nargs]) + struct.pack("<H", nlocals)
    for ins in insns:
        out.append(ins.op)
        out += struct.pack("<H", pos[id(ins.target)]) if ins.op in _JUMPS else ins.arg
    return bytes(out)


def _optimise(insns: list[Insn], end_marker: Insn, stats: Counter) -> list[Insn]:
    def live(i: Insn | None) -> Insn | None:
        # where a jump to a removed instruction now lands: the next one kept
        while i is not None and i.dead:
            i = nxt.get(id(i))
        return i

    changed = True
    while changed:
        changed = False
        nxt = {id(a): b for a, b in zip(insns, insns[1:] + [end_marker])}
        for ins in insns:
            if ins.target is not None:
                ins.target = live(ins.target)
        # thread: a jump to a goto goes where the goto goes (cycles left)
        for ins in insns:
            if ins.op in _JUMPS:
                seen = {id(ins)}
                t = ins.target
                while t.op == OP_GOTO and id(t) not in seen:
                    seen.add(id(t))
                    t = t.target
                if t is not ins.target and id(t) not in seen:
                    ins.target = t
                    stats["thread"] += 1
        # goto-ret
        for ins in insns:
            if ins.op == OP_GOTO and ins.target.op == OP_RET:
                ins.op, ins.target = OP_RET, None
                stats["goto-ret"] += 2
                changed = True
        # goto-next, else-next
        for a in insns:
            b = nxt[id(a)]
            if a.op == OP_GOTO and a.target is b:
                a.dead = True
                stats["goto-next"] += 3
                changed = True
            elif a.op == OP_ELSE and a.target is b:
                a.op, a.target = OP_DROP, None
                stats["else-next"] += 2
                changed = True
        insns = _sweep(insns, end_marker, live, stats)
        nxt = {id(a): b for a, b in zip(insns, insns[1:] + [end_marker])}
        targets = {id(i.target) for i in insns if i.target is not None}
        # push-drop, push-goto
        for a in insns:
            if a.dead or a.op not in _PURE_PUSH:
                continue
            b = nxt[id(a)]
            if b.op == OP_DROP and not b.dead and id(b) not in targets:
                a.dead = b.dead = True
                stats["push-drop"] += 2 + len(a.arg)
                changed = True
            elif b.op == OP_GOTO and not b.dead and b.target.op == OP_DROP:
                a.dead = True
                b.target = nxt[id(b.target)]
                stats["push-goto"] += 1 + len(a.arg)
                changed = True
        insns = _sweep(insns, end_marker, live, stats)
    return insns


def _sweep(insns: list[Insn], end_marker: Insn, live, stats: Counter) -> list[Insn]:
    """Retarget jumps past removed instructions, then drop every instruction
    no path from the entry reaches."""
    nxt_all = {id(a): b for a, b in zip(insns, insns[1:] + [end_marker])}
    for ins in insns:
        if ins.target is not None and not ins.dead:
            t = ins.target
            while t.dead:
                t = nxt_all[id(t)]
            ins.target = t
    kept = [i for i in insns if not i.dead]
    if not kept:
        return kept
    nxt = {id(a): b for a, b in zip(kept, kept[1:] + [end_marker])}
    seen: set[int] = set()
    todo = [kept[0]]
    while todo:
        i = todo.pop()
        if i is end_marker or id(i) in seen:
            continue
        seen.add(id(i))
        if i.op == OP_RET:
            continue
        if i.op == OP_GOTO:
            todo.append(i.target)
            continue
        if i.op == OP_ELSE:
            todo.append(i.target)
        todo.append(nxt[id(i)])
    out = []
    for i in kept:
        if id(i) in seen:
            out.append(i)
        else:
            stats["dead"] += 1 + (2 if i.op in _JUMPS else len(i.arg))
    return out


def optimise(raw_full: bytes, stats: Counter | None = None) -> bytes:
    _check_opcodes()
    stats = stats if stats is not None else Counter()
    wrapped = raw_full[:5] == b"amber"
    raw = mtl_dis._strip_amber_wrapper(raw_full)
    if wrapped and raw is raw_full:
        raise SystemExit("mtl_opt: an amber envelope that does not add up")
    gsize = struct.unpack_from("<i", raw, 0)[0]
    csize = struct.unpack_from("<i", raw, gsize)[0]
    code = raw[gsize + 4:gsize + 4 + csize]
    tail = gsize + 4 + csize
    nbfun = struct.unpack_from("<H", raw, tail)[0]
    funtable = list(struct.unpack_from(f"<{nbfun}i", raw, tail + 2))
    if tail + 2 + 4 * nbfun != len(raw):
        raise SystemExit("mtl_opt: bytes after the function table")
    starts = sorted(set(funtable))
    if starts and starts[0] != 0:
        raise SystemExit("mtl_opt: code before the first function")
    ends = {s: e for s, e in zip(starts, starts[1:] + [csize])}
    new_code = bytearray()
    moved: dict[int, int] = {}
    for s in starts:
        body = code[s:ends[s]]
        try:
            nargs, nlocals, insns, end_marker = _decode(code, s, ends[s])
            insns = _optimise(insns, end_marker, stats)
            body = _encode(nargs, nlocals, insns, end_marker)
        except Unsure as e:
            stats["kept-unsure"] += 1
            print(f"mtl_opt: function at 0x{s:x} kept as it is: {e}", file=sys.stderr)
        moved[s] = len(new_code)
        new_code += body
    out = (raw[:gsize] + struct.pack("<i", len(new_code)) + bytes(new_code)
           + struct.pack("<H", nbfun) + struct.pack(f"<{nbfun}i", *[moved[f] for f in funtable]))
    if wrapped:
        out = b"amber" + f"{len(out):08x}".encode() + out + b"Mind"
    return out


def read_dumpbc(text: str) -> bytes:
    """The bytes of the C array mtl_compiler writes (comp/main.cpp, DUMPBC):
    `const unsigned char dumpbc[N]={0x..,...};`."""
    import re
    m = re.search(r"dumpbc\[(\d+)\]\s*=\s*\{([^}]*)\}", text)
    if not m:
        raise SystemExit("mtl_opt: no `dumpbc[N]={...}` array in that file")
    data = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", m.group(2)))
    if len(data) != int(m.group(1)):
        raise SystemExit(f"mtl_opt: dumpbc says {m.group(1)} bytes and holds {len(data)}")
    return data


def write_dumpbc(data: bytes) -> str:
    """The same array, as comp/main.cpp prints it: 16 bytes a line."""
    out = [f"const unsigned char dumpbc[{len(data)}]={{\n"]
    for i, b in enumerate(data):
        out.append(f"0x{b:02x}")
        if i + 1 < len(data):
            out.append(",")
        if not (i + 1) & 0xF:
            out.append("\n")
    out.append("\n};\n")
    return "".join(out)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("input", type=Path)
    ap.add_argument("-o", "--output", type=Path, required=True)
    ap.add_argument("--dumpbc", action="store_true",
                    help="input and output are the C array mtl_compiler writes (obj/dumpbc.c), "
                         "the firmware's embedded bootloader")
    ap.add_argument("--stats", action="store_true", help="bytes saved by each step, on stderr")
    a = ap.parse_args()
    raw = read_dumpbc(a.input.read_text()) if a.dumpbc else a.input.read_bytes()
    stats: Counter = Counter()
    out = optimise(raw, stats)
    if a.dumpbc:
        a.output.write_text(write_dumpbc(out))
    else:
        a.output.write_bytes(out)
    if a.stats:
        for k, v in sorted(stats.items()):
            print(f"  {k:12} {v}", file=sys.stderr)
    print(f"{a.input.name}: {len(raw)} -> {len(out)} bytes ({len(raw) - len(out)} saved)", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
