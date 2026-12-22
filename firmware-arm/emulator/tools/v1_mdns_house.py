#!/usr/bin/env python3
"""The house's network for v1-bridge-mdns-proof.sh: one mDNS responder, as
a Home Assistant machine is for its add-on's name. Listens on
224.0.0.251:5353, writes down every message it hears (one JSON line each:
who, question or answer, the names, the addresses), and answers a question
for a name it was given: to the group, or straight to a resolver that asked
from another port (RFC 6762 6.7, lwIP's one-shot question).

    python3 v1_mdns_house.py LOG NAME=ADDRESS...
"""
import json
import socket
import struct
import sys
import time

LOG, TABLE = sys.argv[1], {k.lower(): v for k, v in (a.split("=") for a in sys.argv[2:])}
GROUP, PORT = "224.0.0.251", 5353


def name_at(m: bytes, at: int) -> tuple[str, int]:
    """(the name, where the record goes on), pointers followed."""
    labels, end, hops = [], None, 0
    while at < len(m) and m[at]:
        if m[at] & 0xC0 == 0xC0:
            if end is None:
                end = at + 2
            at = (m[at] & 0x3F) << 8 | m[at + 1]
            hops += 1
            if hops > 8:
                break
            continue
        labels.append(m[at + 1:at + 1 + m[at]].decode("latin-1"))
        at += m[at] + 1
    return ".".join(labels), (end if end is not None else at + 1)


def parse(m: bytes) -> dict:
    out = {"id": m[0] << 8 | m[1], "answer": bool(m[2] & 0x80), "questions": [], "a": {}, "ttl": {}, "flush": {}}
    qd, an = m[4] << 8 | m[5], m[6] << 8 | m[7]
    at = 12
    for _ in range(qd):
        n, at = name_at(m, at)
        out["questions"].append([n, m[at] << 8 | m[at + 1]])
        at += 4
    for _ in range(an):
        n, at = name_at(m, at)
        typ, cls, ttl, ln = struct.unpack(">HHIH", m[at:at + 10])
        at += 10
        if typ == 1 and ln == 4:
            out["a"][n] = socket.inet_ntoa(m[at:at + 4])
            out["ttl"][n] = ttl
            out["flush"][n] = bool(cls & 0x8000)
        at += ln
    return out


def encode(name: str) -> bytes:
    return b"".join(bytes([len(p)]) + p.encode() for p in name.split(".")) + b"\0"


def main():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("", PORT))
    s.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, socket.inet_aton(GROUP) + socket.inet_aton("0.0.0.0"))
    print("v1_mdns_house: listening,", TABLE, flush=True)
    with open(LOG, "a") as log:
        while True:
            m, who = s.recvfrom(1500)
            try:
                p = parse(m)
            except (IndexError, struct.error):
                continue
            p.update(t=round(time.time(), 2), port=who[1], said=[])
            for n, typ in p["questions"]:
                ip = TABLE.get(n.lower())
                if p["answer"] or typ not in (1, 255) or not ip:
                    continue
                legacy = who[1] != PORT
                r = struct.pack(">HHHHHH", p["id"] if legacy else 0, 0x8400, 1 if legacy else 0, 1, 0, 0)
                if legacy:
                    r += encode(n) + struct.pack(">HH", 1, 1)
                r += encode(n) + struct.pack(">HHIH", 1, 1 if legacy else 0x8001, 10 if legacy else 120, 4) + socket.inet_aton(ip)
                s.sendto(r, who if legacy else (GROUP, PORT))
                p["said"].append(n)
            log.write(json.dumps(p) + "\n")
            log.flush()


if __name__ == "__main__":
    main()
