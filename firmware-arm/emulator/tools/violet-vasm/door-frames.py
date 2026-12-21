#!/usr/bin/env python3
"""A program frame (05) with another id and another sound, from one Violet's
assembler made.

    door-frames.py TEMPLATE.frame ID_HEX SOUND.audi OUT.frame

TEMPLATE is sound-test.vasm put together by Violet's assembler with any
sound (tools/v1-study.sh): its bytecode is kept, the id and the one sound
replaced, the transition set to 1 (0 would wait for the running program to
end, which sound-test.vasm never does: the rabbit then polls with tn=). The frame is NabazLab's ProgramFrame, as the Terrier builds it:
"amber", id (4), transition (1), code length (4), code, sound count (4),
the cumulative ends (4 each), the sounds, a checksum that makes the type,
the three length bytes and the body sum to FF, "mind". For
v1-violet-door-proof.sh: the Terrier's Advent door is two such programs, a
120 KB tune then a 50 KB line (2026-11-30).
"""
import sys

tpl = open(sys.argv[1], "rb").read()
ident = int(sys.argv[2], 16)
sound = open(sys.argv[3], "rb").read()
assert tpl[0] == 5 and tpl[4:9] == b"amber" and tpl[-4:] == b"mind", "not a 05 frame"
transition = 1          # as the Terrier's program_frame: the program takes over at once
n = int.from_bytes(tpl[14:18], "big")
code = tpl[18:18 + n]
body = bytearray(b"amber") + ident.to_bytes(4, "big") + bytes([transition])
body += len(code).to_bytes(4, "big") + code
body += (1).to_bytes(4, "big") + len(sound).to_bytes(4, "big") + sound
at = len(body)
body += b"\0mind"
size = len(body)
total = 5 + (size >> 16 & 255) + (size >> 8 & 255) + (size & 255) + sum(body)
body[at] = (0xFF - (total & 0xFF)) & 0xFF
open(sys.argv[4], "wb").write(bytes([5]) + size.to_bytes(3, "big") + bytes(body))
print(f"program {ident:08X}: {len(code)} B of code, a sound of {len(sound)} B, frame {size + 4} B")
