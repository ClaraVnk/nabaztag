#!/usr/bin/env python3
"""Talks to the relay over its USB port, for c3.sh.

    c3ctl.py PORT wifi SSID [PASSWORD]   Improv Wi-Fi: spaces and any byte
                                            in the SSID or the password pass
    c3ctl.py PORT status|forget
    c3ctl.py PORT rabbit                 the relay sets the rabbit up; its
                                            telemetry until it ends
    c3ctl.py PORT tx DBM | host NAME
    c3ctl.py PORT cell open | cell wpa2 KEY   the rabbit's cell: open (a v1's,
                                            as shipped) or WPA2, for a
                                            Nabaztag:tag (v2) only

The Wi-Fi goes as an Improv RPC rather than the plain "wifi" line, whose
sscanf stops at the first space: a house network called "Box de Clara"
would arrive as "Box".

The port's lines: on the C3's USB-Serial-JTAG, RTS high with DTR low is the
reset (that is how esptool gets in). A port opens with both high, and
dropping DTR first went through exactly that state: every command restarted
the relay, and "status" answered a relay two seconds old, "house (down)",
"0 addresses" (Clara's Mac, 2026-12-22). RTS is dropped first now. And
"status" waits for a relay that has just started, whatever started it,
and says so.
"""
import re
import sys
import time

import serial

IMPROV = b"IMPROV"
STATES = {1: "waiting", 2: "ready", 3: "joining the house network", 4: "joined"}
ERRORS = {1: "packet refused (bad length or checksum)", 2: "unknown command",
          3: "could not join the house network (name or password?)"}


def packet(kind: int, data: bytes) -> bytes:
    b = IMPROV + bytes([1, kind, len(data)]) + data
    return b + bytes([sum(b) & 0xFF]) + b"\n"


def rpc(cmd: int, *fields: bytes) -> bytes:
    d = b"".join(bytes([len(f)]) + f for f in fields)
    return packet(0x03, bytes([cmd, len(d)]) + d)


def open_port(name: str) -> serial.Serial:
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = name, 115200, 0.2
    s.rts = False                   # open() sets DTR (left high) then RTS:
    s.open()                        # high/high -> DTR high, RTS low
    try:
        s.dtr = False               # -> low/low, never DTR low with RTS high
    except OSError:
        pass                        # a pty (test-usb.sh) has no such lines
    s.reset_input_buffer()
    return s


def packets(buf: bytearray):
    """Pops the complete Improv packets at the front of buf."""
    while True:
        i = buf.find(IMPROV)
        if i < 0 or len(buf) < i + 10 or len(buf) < i + 10 + buf[i + 8]:
            return
        n = buf[i + 8]
        pkt = bytes(buf[i:i + 10 + n])
        del buf[:i + 10 + n]
        if sum(pkt[:-1]) & 0xFF == pkt[-1]:
            yield pkt[7], pkt[9:9 + n]


def wifi(s: serial.Serial, ssid: str, password: str) -> int:
    a, b = ssid.encode(), password.encode()
    if not 1 <= len(a) <= 32 or len(b) > 64:
        print("the name is 1 to 32 bytes, the password at most 64")
        return 2
    s.write(rpc(0x01, a, b))
    buf, end = bytearray(), time.time() + 40
    while time.time() < end:
        buf += s.read(256)
        for kind, data in packets(buf):
            if kind == 0x01 and data:
                print(STATES.get(data[0], f"state {data[0]}"))
                if data[0] == 4:
                    return status(s)
            elif kind == 0x02 and data and data[0]:
                print(ERRORS.get(data[0], f"error {data[0]}"))
                return 1
    print("no answer from the relay in 40 s (is it the relay? sh c3.sh flash)")
    return 1


def ask(s: serial.Serial, text: str, wait: float = 3.0) -> list[str]:
    """Sends a line; the lines that came back (the ESP-IDF's own log left out)."""
    s.reset_input_buffer()
    s.write(text.encode() + b"\n")
    buf, end, got = b"", time.time() + wait, []
    while time.time() < end:
        buf += s.read(256)
        while b"\n" in buf:
            ln, buf = buf.split(b"\n", 1)
            ln = ln.strip()
            if ln and IMPROV not in ln and not re.match(rb"(\x1b\[[0-9;]*m)?[IWE] \(\d+\) ", ln):
                got.append(ln.decode(errors="replace"))
                end = min(end, time.time() + 0.5)
    return got


def line(s: serial.Serial, text: str, wait: float = 3.0) -> int:
    got = ask(s, text, wait)
    for ln in got:
        print(ln)
    if not got:
        print("no answer from the relay (is it the relay? sh c3.sh flash)")
        return 1
    return 0


def status(s: serial.Serial) -> int:
    """A relay takes about ten seconds to join the house after it starts:
    asked before, it says "down". So a young relay is asked again."""
    said, end = False, time.time() + 30
    while True:
        got = ask(s, "status")
        if not got:
            if time.time() < end - 20:          # still in its boot: ask again
                time.sleep(1)
                continue
            print("no answer from the relay (is it the relay? sh c3.sh flash)")
            return 1
        last = next((g for g in reversed(got) if g.startswith("relay ")), got[-1])
        m = re.search(r"house (.*) \((up|down)\), Terrier .* \((\d+) address.*, up (\d+) s", last)
        young = m and m.group(1) != "-" and int(m.group(4)) < 25 and (m.group(2) == "down" or m.group(3) == "0")
        if not young or time.time() > end:
            print(last)
            return 0
        if not said:
            print(f"the relay started {m.group(4)} s ago and is still joining the house: waiting for it")
            said = True
        time.sleep(1)


def rabbit(s: serial.Serial) -> int:
    """The relay sets the rabbit up (its head held at power-on): its
    telemetry as it comes, until "rabbit set-up: <how it ended>"."""
    s.reset_input_buffer()
    s.write(b"rabbit\n")
    buf, end = b"", time.time() + 400
    while time.time() < end:
        buf += s.read(256)
        while b"\n" in buf:
            ln, buf = buf.split(b"\n", 1)
            t = ln.strip().decode(errors="replace")
            if not t.startswith("rabbit"):
                continue
            print(t, flush=True)
            if t.startswith("rabbit set-up: ") and "started" not in t:
                return 0 if t.endswith(": done") else 1
    print("the relay said nothing more in 400 s")
    return 1


def main(argv: list[str]) -> int:
    if len(argv) < 3:
        print(__doc__)
        return 2
    s = open_port(argv[1])
    cmd = argv[2]
    if cmd == "wifi" and len(argv) >= 4:
        return wifi(s, argv[3], argv[4] if len(argv) > 4 else "")
    if cmd == "status":
        return status(s)
    if cmd == "rabbit":
        return rabbit(s)
    if cmd == "forget":
        return line(s, cmd)
    if cmd in ("tx", "host") and len(argv) == 4:
        return line(s, f"{cmd} {argv[3]}")
    if cmd == "cell" and len(argv) in (4, 5) and argv[3] in ("open", "wpa2"):
        return line(s, " ".join(argv[2:]))
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
