#!/usr/bin/env python3
"""What a v1 firmware asks of its Wi-Fi card, from the emulator's --bus-log.

    python3 bus-summary.py bus-20b.csv [bus-14b.csv ...]

Prints, per log: the cycles of each kind (IORD, IOWR, attribute OER/WEW),
their timing in PIC instruction cycles (Fosc 24 MHz: 1 cycle = 166.7 ns),
the attribute bytes touched (the CIS read or not), and the Prism (HFA384x)
interface replayed from the I/O cycles: registers read and written, the
byte order of 16-bit accesses, every command with its parameter, the RIDs
read and written, BAP selects. 2026-12-20, the v1 card study
(../README.md). Reads only the CSV; no emulator needed.
"""
import collections
import csv
import sys

TCY_NS = 1e9 / 6e6
REG = {0x00: "CMD", 0x02: "PARAM0", 0x04: "PARAM1", 0x06: "PARAM2", 0x08: "STATUS",
       0x0A: "RESP0", 0x0C: "RESP1", 0x0E: "RESP2", 0x10: "INFOFID", 0x14: "CONTROL",
       0x18: "SELECT0", 0x1A: "SELECT1", 0x1C: "OFFSET0", 0x1E: "OFFSET1",
       0x20: "RXFID", 0x22: "ALLOCFID", 0x24: "TXCOMPLFID", 0x28: "SWSUPPORT0",
       0x2A: "SWSUPPORT1", 0x2C: "SWSUPPORT2", 0x30: "EVSTAT", 0x32: "INTEN",
       0x34: "EVACK", 0x36: "DATA0", 0x38: "DATA1", 0x3A: "AUXPAGE", 0x3C: "AUXOFFSET",
       0x3E: "AUXDATA"}
CMDS = {0x00: "INITIALIZE", 0x01: "ENABLE", 0x02: "DISABLE", 0x03: "DIAGNOSE", 0x0A: "ALLOCATE",
        0x0B: "TRANSMIT", 0x11: "INQUIRE", 0x21: "ACCESS", 0x38: "MONITOR", 0x22: "PROGRAM"}


def ns(c):
    return "%d cycles (%.2f us)" % (c, c * TCY_NS / 1000)


def summary(path):
    rows = []
    with open(path) as f:
        for r in csv.DictReader(line for line in f if not line.startswith("#")):
            rows.append(r)
    with open(path) as f:
        notes = [line.strip() for line in f if line.startswith("#")]
    print("== %s: %d card cycles" % (path, len(rows)))
    for n in notes:
        print("  ", n)
    by = collections.defaultdict(list)
    for r in rows:
        by[r["kind"]].append(r)
    print("\n-- timing (instruction cycles at Fosc 24 MHz)")
    falls = [int(r["fall"]) for r in rows]
    for k, rs in sorted(by.items()):
        w = [int(r["rise"]) - int(r["fall"]) for r in rs]
        a = [int(r["asetup"]) for r in rs]
        line = "  %-4s n=%-7d strobe low %s..%d, address set >= %s before the fall" % (
            k, len(rs), ns(min(w)), max(w), ns(min(a)))
        if k in ("IORD", "OER"):
            s = [int(r["sample"]) for r in rs if int(r["sample"]) >= 0]
            line += ", PORTD read %d..%d cycles after the fall" % (min(s), max(s)) if s else ", PORTD never read"
        else:
            d = [int(r["dsetup"]) for r in rs]
            line += ", data set >= %s before the fall" % ns(min(d))
        print(line)
        fl = collections.Counter(c for r in rs for c in r["flags"])
        if fl:
            print("        flags:", dict(fl))
    gaps = [int(r["gap"]) for r in rows[1:]]
    ff = [b - a for a, b in zip(falls, falls[1:])]
    print("  between cycles: rise to next fall >= %s; fall to next fall >= %s" % (ns(min(gaps)), ns(min(ff))))
    # the busiest 10 ms
    best, j = 0, 0
    win = 60000
    for i in range(len(falls)):
        while falls[i] - falls[j] > win:
            j += 1
        best = max(best, i - j + 1)
    print("  busiest 10 ms: %d card cycles (%.0f per ms)" % (best, best / 10))
    print("\n-- attribute memory (the CIS lives at even addresses from 0)")
    for k in ("OER", "WEW"):
        c = collections.Counter((r["addr"], r["data"]) for r in by.get(k, []))
        print("  %s: %s" % (k, dict(c) if c else "none"))
    # replay the I/O side as the card sees it
    print("\n-- Prism interface, replayed from the I/O cycles")
    rd = collections.Counter()
    wr = collections.Counter()
    order = collections.Counter()
    lo = {}
    last = None
    regs = {}
    cmds = collections.Counter()
    rid_r = collections.Counter()
    rid_w = collections.Counter()
    sels = collections.Counter()
    other_w = collections.defaultdict(set)
    evack = collections.Counter()
    data_words = collections.Counter()
    first_cmd = []
    for r in rows:
        k = r["kind"]
        a = int(r["addr"], 16)
        v = int(r["data"], 16)
        if k == "IORD":
            rd[a] += 1
            if last and last[0] == "IORD" and last[1] ^ a == 1:
                order["read %s then %s" % ("low" if last[1] % 2 == 0 else "high", "high" if a % 2 else "low")] += 1
            last = ("IORD", a)
            if a in (0x37, 0x39):
                data_words["read"] += 1
        elif k == "IOWR":
            wr[a] += 1
            if a % 2 == 0:
                lo[a] = v
                last = ("IOWR", a)
                continue
            if last and last[0] == "IOWR" and last[1] == a - 1:
                order["write low then high"] += 1
            else:
                order["write high without its low just before"] += 1
            last = ("IOWR", a)
            w = lo.get(a - 1, 0) | v << 8
            reg = a - 1
            regs[reg] = w
            if reg == 0x00:
                code = w & 0x3F
                p0 = regs.get(0x02, 0)
                name = CMDS.get(code, "?%02X" % code)
                if code == 0x21:
                    (rid_w if w & 0x100 else rid_r)[p0] += 1
                    name += " write" if w & 0x100 else " read"
                    cmds[("%04X %s" % (w, name), "%04X" % p0)] += 1
                elif code in (0x0A, 0x0B, 0x11):
                    cmds[("%04X %s" % (w, name), "param" if code != 0x11 else "%04X" % p0)] += 1
                else:
                    cmds[("%04X %s" % (w, name), "")] += 1
                if len(first_cmd) < 16:
                    first_cmd.append("%s(%04X)" % (name, p0))
            elif reg in (0x18, 0x1A):
                sels["RID" if w >= 0xF000 else "FID"] += 1
            elif reg == 0x34:
                evack["%04X" % w] += 1
            elif reg in (0x36, 0x38):
                data_words["write"] += 1
            elif reg not in (0x02, 0x1C, 0x1E):
                other_w[REG.get(reg, "%02X" % reg)].add("%04X" % w)
        else:
            last = None
    print("  I/O bytes read   :", ", ".join("%02X %s x%d" % (a, REG.get(a & ~1, "?") + ("h" if a & 1 else "l"), n)
                                         for a, n in sorted(rd.items())))
    print("  I/O bytes written:", ", ".join("%02X %s x%d" % (a, REG.get(a & ~1, "?") + ("h" if a & 1 else "l"), n)
                                         for a, n in sorted(wr.items())))
    print("  16-bit order     :", dict(order))
    print("  BAP data words   :", dict(data_words), " selects:", dict(sels))
    print("  other registers written:", {k: sorted(v) for k, v in other_w.items()})
    print("  EVACK values     :", dict(evack))
    print("  commands         :")
    for (c, p), n in sorted(cmds.items()):
        print("      %-24s %-6s x%d" % (c, p, n))
    print("  RIDs read        :", " ".join("%04X" % x for x in sorted(rid_r)))
    print("  RIDs written     :", " ".join("%04X" % x for x in sorted(rid_w)))
    print("  first commands   :", " ".join(first_cmd))
    print()


for p in sys.argv[1:]:
    summary(p)
