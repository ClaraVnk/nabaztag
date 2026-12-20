#!/usr/bin/env python3
"""Did the v1 get on the network through its card? One run's verdict.

    python3 card-judge.py EMU.LOG WARREN.LOG [--back-ms MS] [--resets N]

PASS when the emulator's log shows a DHCP acknowledge and the DNS answer for
p.nabaztag.com, the warren saw at least three polls, one of them saying the
rabbit runs the program the warren sent (st=01&tc=7FFFFFFF: 34 KB came down
through the card), and the card dropped no frame. --back-ms: the access
point came back at MS; a poll must also open after it. --resets N: the
PIC pulsed the card's RESET at least N times (its re-initialisations,
each a 100 ms pulse on RF4) and the card took them. Prints one line;
exit 0 on PASS, 1 on FAIL. 2026-12-20, ../README.md.
"""
import re
import sys

emu, warren = sys.argv[1], sys.argv[2]
back = int(sys.argv[sys.argv.index("--back-ms") + 1]) if "--back-ms" in sys.argv else None
want_resets = int(sys.argv[sys.argv.index("--resets") + 1]) if "--resets" in sys.argv else 0
e = open(emu, errors="replace").read()
w = open(warren, errors="replace").read()
polls = len(re.findall(r"sn=[0-9A-F]{12}", w))
taken = "st=01&tc=7FFFFFFF" in w
dhcp = "gw: DHCP acknowledge" in e
dns = "gw: DNS p.nabaztag.com" in e
m = re.search(r"(\d+) dropped", e)
dropped = int(m.group(1)) if m else 0
opened = [int(t) for t in re.findall(r"\[\s*(\d+) ms\] gw: the rabbit opened \S+ -> \S+:\d+", e)]
after = [t for t in opened if back is not None and t > back]
resets = e.count("card: RESET high")
ok = dhcp and dns and polls >= 3 and taken and dropped == 0 and (back is None or after) and resets >= want_resets
detail = "DHCP %s, DNS %s, %d polls, program %s, %d frames dropped" % (
    "yes" if dhcp else "no", "yes" if dns else "no", polls, "taken" if taken else "not taken", dropped)
if back is not None:
    detail += ", first poll after the AP came back: %s" % ("%d ms" % after[0] if after else "none")
if want_resets:
    detail += ", %d card resets" % resets
print("%s  %s" % ("PASS" if ok else "FAIL", detail))
sys.exit(0 if ok else 1)
