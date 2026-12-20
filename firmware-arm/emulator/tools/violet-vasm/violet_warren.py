#!/usr/bin/env python3
"""Answer a v1's p3.jsp polls the way Violet's server did, for the emulator.

    python3 violet_warren.py --port 28080 --frame wait.frame --ears 5 10 --after 3
    python3 violet_warren.py ... --ears 5 10 --ears 2 3 --after 3 --every 4   # two orders
    sudo python3 violet_warren.py --host 0.0.0.0 --port 80 --frame wait.frame ...  # a real v1

The 05 frame is Violet's Nabaztag_wait.vasm put together by Violet's own
assembler (Containerfile here); the packet around it follows Violet's
MessageSerializer.generatePingPacket for a waiting rabbit: 7F, the 04 sources
(id 7FFFFFFF, eight empty (service, value) pairs, LEFT ear, RIGHT ear, 00),
the program when the rabbit does not already run it (tc), the 03 poll
interval, and FF. --ears changes the ears once the rabbit has polled --after
times, as an owner's order would; given twice, the next order follows --every
polls later. --messages N tells the rabbit N messages wait (a 5 per message
after the ears, two at most): a click then sends sd=0003 (2026-11-24: the
one-motor proof needs two orders and a click in one run). --source T V fills
the (service, value) pairs the belly shows (14 V: how often the rabbit moves
by itself). --info TYPE VALUE fills one the same way, only once the rabbit has
polled --after times (1 = the weather, 0 sun .. 5 storm: the program's
@infofirsttype); --msg COLOUR sets byte 18, colormsg_1, from then on (the
nose's colour, @showmsg). --down FROM TO closes polls FROM..TO without an
answer, a server gone away for a while (2026-11-24: the review's proofs).
--then FRAME AT BACK sends FRAME at poll AT and the first program again at
poll BACK, both "immediate" (transition 1): the night's asleep program and
the morning's wait program (2026-12-08: a v1's belly stayed lit all night).
"""

from __future__ import annotations

import argparse
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit

EV_DUMMY = 0x7FFFFFFF


def frame(kind: int, body: bytes) -> bytes:
    return bytes([kind]) + len(body).to_bytes(3, "big") + body


def sources(left: int, right: int, messages: int = 0, pairs: list | None = None, msg: int = 0) -> bytes:
    """The 04 frame: eight (service, value) pairs, the ears, then byte 18,
    colormsg_1: a message waiting, the nose's colour (@showmsg), 0 none."""
    waiting = bytes([msg]) if msg else bytes([5] * min(messages, 2))
    info = bytearray(16)
    for i, (service, value) in enumerate((pairs or [])[:8]):
        info[2 * i], info[2 * i + 1] = service & 255, value & 255
    return frame(4, EV_DUMMY.to_bytes(4, "big") + bytes(info) + bytes([left, right]) + waiting + b"\0")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1", help="0.0.0.0 for a real v1 on the LAN")
    ap.add_argument("--port", type=int, default=28080)
    ap.add_argument("--frame", required=True, action="append",
                    help="the 05 frame (podman run violet-vasm ...); repeat for a queue of programs "
                         "(door-frames.py): each has its own id, and the next one goes out at the "
                         "first poll that says the rabbit runs the one before, as the Terrier does "
                         "with a queue of sounds")
    ap.add_argument("--ears", type=int, nargs=2, metavar=("LEFT", "RIGHT"), action="append",
                    default=None, help="an order; repeat for the next ones")
    ap.add_argument("--info", type=int, nargs=2, action="append", metavar=("TYPE", "VALUE"),
                    default=[], help="a (service, value) pair, after --after polls")
    ap.add_argument("--msg", type=int, default=0,
                    help="byte 18, a message waiting (its colour), after --after polls")
    ap.add_argument("--hold", type=int, default=0,
                    help="with a queue of programs: polls a program is left running before the next goes out")
    ap.add_argument("--after", type=int, default=3, help="polls before the first order")
    ap.add_argument("--every", type=int, default=4, help="polls between two orders")
    ap.add_argument("--interval", type=int, default=1, help="03 frame value")
    ap.add_argument("--messages", type=int, default=0, help="messages waiting for the owner")
    ap.add_argument("--source", type=int, nargs=2, metavar=("SERVICE", "VALUE"), action="append",
                    default=None, help="a (service, value) pair for the belly; up to eight")
    ap.add_argument("--down", type=int, nargs=2, metavar=("FROM", "TO"), default=None,
                    help="polls FROM..TO get no answer (the connection closes)")
    ap.add_argument("--then", nargs=3, metavar=("FRAME", "AT", "BACK"), default=None,
                    help="another 05 frame at poll AT, the first one again at poll BACK")
    args = ap.parse_args()
    programs = [open(f, "rb").read() for f in args.frame]
    for program in programs:
        assert program[0] == 5 and program[4:9] == b"amber" and program[-4:] == b"mind", "not a 05 frame"
    program = programs[0]
    queue = len(programs) > 1
    state = {"polls": 0, "nth": 0}

    def immediate(f: bytes) -> bytes:
        # Transition 1 (Violet's manual s5.3), the checksum made right
        # again: the Terrier's nabv1._immediate.
        b = bytearray(f)
        b[-5] = (b[-5] - (1 - b[13])) & 0xFF
        b[13] = 1
        return bytes(b)
    then = None
    if args.then:
        then = (immediate(open(args.then[0], "rb").read()), int(args.then[1]), int(args.then[2]))

    class H(BaseHTTPRequestHandler):
        def do_GET(self):
            q = parse_qs(urlsplit(self.path).query)
            state["polls"] += 1
            left, right = (0, 0)
            info = []
            if args.ears and state["polls"] > args.after:
                nth = min((state["polls"] - args.after - 1) // args.every, len(args.ears) - 1)
                left, right = args.ears[nth]
            if state["polls"] > args.after:
                info = [tuple(i) for i in args.info]
            tc = (q.get("tc") or [""])[0].upper()
            if args.down and args.down[0] <= state["polls"] <= args.down[1]:
                print(f"poll {state['polls']}: {self.path} -> no answer (server down)", flush=True)
                self.close_connection = True
                return
            msg = args.msg if state["polls"] > args.after else 0
            if queue:
                # A queue of programs: the id is each frame's own (bytes 9-12).
                ident = int.from_bytes(programs[state["nth"]][9:13], "big")
                if tc == f"{ident:08X}":
                    state["held"] = state.get("held", 0) + 1
                if tc == f"{ident:08X}" and state["held"] > args.hold and state["nth"] + 1 < len(programs):
                    state["nth"] += 1
                    state["held"] = 0
                    ident = int.from_bytes(programs[state["nth"]][9:13], "big")
                tn = (q.get("tn") or [""])[0].upper()        # a program taken, waiting for its turn
                send = f"{ident:08X}" not in (tc, tn)
                body = b"\x7f" + (programs[state["nth"]] if send else b"")
                body += frame(3, bytes([args.interval]))
                body += frame(4, ident.to_bytes(4, "big") + bytes(16) + bytes([left, right, 0, 0])) + b"\xff"
                print(f"poll {state['polls']}: {self.path} -> program {ident:08X}{' sent' if send else ' kept'}", flush=True)
            else:
                body = b"\x7f" + sources(left, right, args.messages, (args.source or []) + info, msg)
                sent = ""
                if then and state["polls"] == then[1]:
                    body += then[0]
                    sent = " + then-program (immediate)"
                elif then and state["polls"] == then[2]:
                    body += immediate(program)
                    sent = " + first program again (immediate)"
                elif tc != f"{EV_DUMMY:08X}":
                    body += program
                    sent = " + program"
                body += frame(3, bytes([args.interval])) + b"\xff"
                print(f"poll {state['polls']}: {self.path} -> ears L{left} R{right} info {info} msg {msg}"
                      f"{sent}", flush=True)
            self.send_response(200)
            self.send_header("Content-Type", "text/html;charset=ISO-8859-1")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *a):
            pass

    ThreadingHTTPServer((args.host, args.port), H).serve_forever()
    return 0


if __name__ == "__main__":
    sys.exit(main())
