#!/usr/bin/env python3
"""mtl_opt.py's steps, one by one, and the whole of it on real bytecode.

What a step may do is in mtl_opt.py's docstring; these check that each does
it, that none fires where it must not (a `drop` some jump lands on, a jump
into the middle of an instruction), and that on every committed fixture and
on the warren's runtime the output still decodes, keeps every function and
every global, and is a fixed point. Whether the rabbit behaves the same is
the emulator's to say: emulator/tools/mtl-opt-proof.sh.

    python3 -I firmware-arm/tools/test_mtl_opt.py
"""
from __future__ import annotations

import struct
import sys
import unittest
from collections import Counter
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import mtl_dis  # noqa: E402
import mtl_opt  # noqa: E402

RET, INTB, NIL, DROP, GOTO, ELSE, GETLOCALB, EXEC = 1, 2, 4, 5, 28, 29, 7, 0


def _fn(*code: int | tuple, nargs: int = 0, nlocals: int = 0) -> bytes:
    """A function body from opcodes; INTB and GETLOCALB take the next
    number as their operand, ("goto", n) / ("else", n) jump to the n-th
    INSTRUCTION (counted from 0, operands not counted; n == len: the end)."""
    insns: list = []
    i = 0
    while i < len(code):
        c = code[i]
        if not isinstance(c, tuple) and c in (INTB, GETLOCALB):
            insns.append((c, code[i + 1]))
            i += 2
        else:
            insns.append(c)
            i += 1
    size = lambda x: 3 if isinstance(x, tuple) and isinstance(x[0], str) else 2 if isinstance(x, tuple) else 1
    pos = [sum(size(x) for x in insns[:k]) for k in range(len(insns) + 1)]
    out = bytearray([nargs]) + struct.pack("<H", nlocals)
    for x in insns:
        if isinstance(x, tuple) and isinstance(x[0], str):
            out.append(GOTO if x[0] == "goto" else ELSE)
            out += struct.pack("<H", pos[x[1]])
        elif isinstance(x, tuple):
            out += bytes(x)
        else:
            out.append(x)
    return bytes(out)


def _bin(*funs: bytes) -> bytes:
    globals_ = struct.pack("<i", 4)
    code = b"".join(funs)
    starts, at = [], 0
    for f in funs:
        starts.append(at)
        at += len(f)
    return (globals_ + struct.pack("<i", len(code)) + code
            + struct.pack("<H", len(funs)) + struct.pack(f"<{len(funs)}i", *starts))


def _ops(raw: bytes, n: int = 0) -> list[tuple]:
    bc = mtl_dis.parse_bytes(raw) if hasattr(mtl_dis, "parse_bytes") else _parse(raw)
    return [(m, a) for _, _, m, a in bc.functions[n].insns]


def _parse(raw: bytes):
    p = Path(__file__).with_name(".test_mtl_opt.bin")
    try:
        p.write_bytes(raw)
        return mtl_dis.parse(p)
    finally:
        p.unlink(missing_ok=True)


class Steps(unittest.TestCase):
    def run_opt(self, *code, **kw) -> tuple[list, Counter]:
        st = Counter()
        out = mtl_opt.optimise(_bin(_fn(*code, **kw)), st)
        return _ops(out), st

    def test_goto_to_ret_becomes_ret(self):
        # c ? 1 : 2, the then-branch jumping to the ret
        ops, st = self.run_opt(GETLOCALB, 0, ("else", 4), INTB, 1, ("goto", 5), INTB, 2, RET, nargs=1)
        self.assertEqual([m for m, _ in ops], ["OPgetlocalb", "OPelse", "OPintb", "OPret", "OPintb", "OPret"])
        self.assertEqual(st["goto-ret"], 2)

    def test_push_then_drop_goes(self):
        ops, st = self.run_opt(NIL, DROP, INTB, 7, RET)
        self.assertEqual([m for m, _ in ops], ["OPintb", "OPret"])
        self.assertEqual(st["push-drop"], 2)

    def test_a_drop_a_jump_lands_on_stays(self):
        # c ? f() : nil ; drop -- the drop is where both branches meet, and
        # the then-branch's value is a call's: the nil before it may not
        # take the drop with it
        ops, st = self.run_opt(GETLOCALB, 0, ("else", 5), INTB, 9, EXEC, ("goto", 6), NIL, DROP,
                               INTB, 3, RET, nargs=1)
        names = [m for m, _ in ops]
        self.assertIn("OPdrop", names)
        self.assertIn("OPexec", names)
        self.assertEqual(st["push-drop"], 0)

    def test_push_before_a_goto_to_a_drop_goes(self):
        # c ? nil : f() ; drop -- the nil is pushed only to be dropped
        ops, st = self.run_opt(GETLOCALB, 0, ("else", 4), NIL, ("goto", 6), INTB, 9, EXEC, DROP,
                               INTB, 3, RET, nargs=1)
        names = [m for m, _ in ops]
        self.assertNotIn("OPnil", names)
        self.assertIn("OPdrop", names)
        self.assertEqual(st["push-goto"], 1)

    def test_unreachable_code_goes(self):
        ops, st = self.run_opt(INTB, 1, RET, INTB, 2, INTB, 3, RET)
        self.assertEqual([m for m, _ in ops], ["OPintb", "OPret"])
        self.assertEqual(st["dead"], 5)

    def test_a_goto_to_the_next_instruction_goes(self):
        ops, _ = self.run_opt(("goto", 1), INTB, 1, RET)
        self.assertEqual([m for m, _ in ops], ["OPintb", "OPret"])

    def test_an_else_to_the_next_instruction_is_a_drop(self):
        # the condition is a call's result, so its drop has to stay
        ops, st = self.run_opt(INTB, 9, EXEC, ("else", 3), INTB, 1, RET)
        self.assertEqual([m for m, _ in ops], ["OPintb", "OPexec", "OPdrop", "OPintb", "OPret"])
        self.assertEqual(st["else-next"], 2)

    def test_a_loop_is_left_alone(self):
        # while true: a goto to itself, threading must not spin
        ops, _ = self.run_opt(("goto", 0))
        self.assertEqual([m for m, _ in ops], ["OPgoto"])

    def test_a_jump_into_an_instruction_keeps_the_function(self):
        bad = bytearray(_fn(INTB, 1, ("goto", 0), RET))
        bad[3 + 2 + 1:3 + 2 + 3] = struct.pack("<H", 1)       # into the intb's operand
        st = Counter()
        out = mtl_opt.optimise(_bin(bytes(bad)), st)
        self.assertEqual(st["kept-unsure"], 1)
        self.assertEqual(out, _bin(bytes(bad)))


class RealBytecode(unittest.TestCase):
    def check(self, raw: bytes, label: str) -> None:
        out = mtl_opt.optimise(raw)
        self.assertLessEqual(len(out), len(raw), label)
        a, b = _parse(raw), _parse(out)
        self.assertEqual(b.nbfun, a.nbfun, label)
        self.assertEqual(b.globals, a.globals, label)
        self.assertEqual([(f.nargs, f.nlocals) for f in b.functions],
                         [(f.nargs, f.nlocals) for f in a.functions], label)
        self.assertEqual(mtl_dis.check_bytecode(b), [], label)
        self.assertEqual(mtl_opt.optimise(out), out, f"{label}: not a fixed point")

    def test_fixtures(self):
        bins = sorted((HERE / "fixtures").glob("*.bin"))
        self.assertTrue(bins)
        for p in bins:
            self.check(p.read_bytes(), p.name)

    def test_the_warren_runtime(self):
        p = HERE.parent.parent / "nabaztag-violet" / "bootcode.hybrid"
        raw = p.read_bytes()
        self.check(raw, p.name)
        out = mtl_opt.optimise(raw)
        self.assertEqual(out[:5], b"amber")
        self.assertEqual(out[-4:], b"Mind")


if __name__ == "__main__":
    unittest.main(verbosity=1)
