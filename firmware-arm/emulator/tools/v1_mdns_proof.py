#!/usr/bin/env python3
"""The cases of v1-bridge-mdns-proof.sh: the bridge's image in Espressif's
QEMU (as v1_reborn_pic.py, whose Bridge this uses), the PIC's line on UART1
to open a server by name, the house's responder (v1_mdns_house.py) beside
it. Prints `ok <case>: ...` or `FAIL <case>: ...`, exits 1 at the first
failure.

    python3 v1_mdns_proof.py OUT HTTP_PORT HOUSE_LOG

Run inside the bridge's build container, in the warren's network
namespace. In the proof's build the mDNS group is this machine (QEMU's user
network carries no multicast); a question to the bridge goes straight to
its port 5353, forwarded.
"""
import json
import shutil
import socket
import struct
import sys
import time

from v1_reborn_pic import CONNECTING, EOF, FAILED, HELD, MAC, OPEN, POLL, Bridge, body_of, warren

OUT, HOUSE = sys.argv[1], sys.argv[3]
ASK = 28495                             # forwarded to the bridge's UDP 5353
Bridge.NIC = f"user,model=open_eth,hostfwd=udp:127.0.0.1:{ASK}-:5353"
OURS = f"nabaztag-{MAC[8:]}.local"
SERVER = "ha-addon.local"               # the house's responder says where it is
b = None


def fail(case: str, why: str):
    print(f"FAIL {case}: {why}")
    if b:
        print(b.text()[-1500:])
        b.stop()
    sys.exit(1)


def ok(case: str, what: str):
    print(f"ok {case}: {what}", flush=True)


def heard() -> list[dict]:
    try:
        return [json.loads(x) for x in open(HOUSE)]
    except FileNotFoundError:
        return []


def asked(name: str) -> list[dict]:
    return [m for m in heard() if not m["answer"] and any(q[0].lower() == name for q in m["questions"])]


def get(host: str, t: float = 60):
    """As the PIC: open port 80 of `host`, the poll, read to the end."""
    b.cmd("O", bytes([0, 0, 80]) + host.encode())
    for i in range(0, len(POLL), 240):
        b.cmd("W", POLL[i:i + 240])
    got, end = b"", time.time() + t
    while time.time() < end:
        st, p = b.cmd("R", bytes([240]))
        got += p
        if st not in (OPEN, CONNECTING):
            b.cmd("C")
            return st, got
        if not p:
            time.sleep(0.05)
    b.cmd("C")
    return -1, got


def ask(name: str, t: float = 3.0):
    """A resolver's one question to the bridge: (id sent, the answer or None)."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(t)
    q = struct.pack(">HHHHHH", 0x4242, 0, 1, 0, 0, 0)
    q += b"".join(bytes([len(p)]) + p.encode() for p in name.split(".")) + b"\0" + struct.pack(">HH", 1, 1)
    s.sendto(q, ("127.0.0.1", ASK))
    try:
        return s.recvfrom(512)[0]
    except socket.timeout:
        return None
    finally:
        s.close()


def main():
    global b
    flash = f"{OUT}/flash.bin"
    shutil.copy(f"{OUT}/flash-fresh.bin", flash)
    b = Bridge("mdns", flash)
    b.up()

    # --- its own name, said to the house as Naboot says "naboot.local" ------
    if not b.wait_log(rf"mdns: {OURS} is 10\.0\.2\.\d+", 20):
        fail("announce", "the bridge's log does not say its name")
    end = time.time() + 20
    said = []
    while time.time() < end and not said:
        said = [m for m in heard() if m["answer"] and OURS in {k.lower() for k in m["a"]}]
        time.sleep(0.5)
    if not said:
        fail("announce", f"the house heard no answer for {OURS}: {heard()[-3:]}")
    m = said[0]
    if not m["a"][OURS].startswith("10.0.2.") or m["ttl"][OURS] != 120 or not m["flush"][OURS] or m["id"]:
        fail("announce", f"not Naboot's announcement: {m}")
    ok("announce", f"{OURS} is {m['a'][OURS]}, said to the group unasked (cache-flush, TTL 120)")

    # --- a resolver's question for it ---------------------------------------
    r = ask(OURS)
    if not r:
        fail("asked", "no answer to a question for its name")
    an = struct.unpack(">HHHH", r[:8])
    if an[0] != 0x4242 or not an[1] & 0x8000 or an[3] != 1 or socket.inet_ntoa(r[-4:]) != m["a"][OURS]:
        fail("asked", f"the answer: {r.hex()}")
    if ask(OURS.upper()) is None:
        fail("asked", "a name in capitals is not ours")
    if ask("nabaztag-0000.local", 2.0) is not None or ask("naboot.local", 2.0) is not None:
        fail("asked", "it answers for a name that is not its own")
    ok("asked", f"a question for its name answered to the one who asked ({socket.inet_ntoa(r[-4:])}), capitals too; another name: silence")

    # --- a server named in .local: asked of the house, then the whole road ---
    b.case()
    st, raw = get(SERVER)
    q = asked(SERVER)
    w = warren("state")
    if not q or not q[-1]["said"]:
        fail("resolve", f"the house was not asked for {SERVER}: {heard()[-3:]}")
    if st != EOF or body_of(raw) != HELD:
        fail("resolve", f"the poll to {SERVER}: status {st}, {raw!r}")
    row = w["keys"].get(MAC)
    if row is None or row["state"] != "pending" or w["seen"]["kx"] != 1 or "psk: TLSv1.3" not in b.since():
        fail("resolve", f"no adoption and session through that name: {w['seen']}, {row}")
    ok("resolve", f"{SERVER} asked of the group from port {q[-1]['port']}, answered by the house; the adoption exchange, "
       f"the session on the key and the poll went to it")

    # --- a name nobody has ---------------------------------------------------
    t0 = time.time()
    st, raw = get("nobody.local", 40)
    if st != FAILED or not asked("nobody.local"):
        fail("unknown", f"status {st}, asked {len(asked('nobody.local'))} time(s)")
    ok("unknown", f"nobody.local asked {len(asked('nobody.local'))} time(s), no answer: the connection failed in {time.time() - t0:.0f} s, said to the PIC")

    # --- a name that is not .local is never asked of the house --------------
    st, raw = get("terrier.example", 40)
    names = sorted({q[0].lower() for m in heard() for q in m["questions"]})
    if any(not n.endswith(".local") for n in names):
        fail("other", f"asked of the house: {names}")
    if st != FAILED:
        fail("other", f"terrier.example: status {st}")
    ok("other", f"terrier.example went to the DNS only; all the house was ever asked: {', '.join(names)}")
    b.stop()


if __name__ == "__main__":
    main()
