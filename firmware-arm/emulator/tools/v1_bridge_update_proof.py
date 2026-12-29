#!/usr/bin/env python3
"""The rabbit's side of v1-bridge-update-proof.sh: the bridge's image in
Espressif's QEMU, the PIC's line spoken to it (v1_reborn_pic.py's Bridge),
the proof's warren asked what it saw. One case after another; prints
`ok <case>: ...` or `FAIL <case>: ...`, and exits 1 at the first failure.

    python3 v1_bridge_update_proof.py OUT HTTP_PORT VERSION_A VERSION_B

OUT holds flash-fresh.bin (the bridge at VERSION_A), efuse.bin, and the
signed images the warren serves: B.signed (VERSION_B, the built-in bridge
keys), B.other (other keys: the PIC images'), A.signed (VERSION_A, to go
back to); and the PIC's, signed with the built-in PIC keys: P.bin (board
25, version 31), P.signed, P.other (other keys), P.bridgekeys (the
bridge's keys, the PIC's domain), P.asbridge (the PIC's keys, the bridge's
domain), P.changed, P27.signed.
"""
import hashlib
import hmac
import re
import shutil
import sys
import time

import v1_reborn_pic as P
from v1_reborn_pic import MAC, OUT, POLL, Bridge, fail, ok, warren

VA, VB = sys.argv[3], sys.argv[4]
PIC_KEY = bytes(range(0x40, 0x60))      # the proof's PIC key: 32 bytes nobody else uses
BOARD = 0x25
PV = "31"                               # the PIC image's version (P.bin)
FW = f"GET /vl/v1/fw?sn={MAC}&v=30&b=25 HTTP/1.0\r\nHost: {P.HOST}\r\n\r\n".encode()


def polls(b: Bridge, until, t: float = 240, what: str = ""):
    """The PIC's polls go on, as on a rabbit, until `until()` says so."""
    end = time.time() + t
    while time.time() < end:
        got = until()
        if got:
            return got
        b.get(POLL)
        # The bridge asks for itself between two of the PIC's connections,
        # once the line was quiet a second (conn.c's task): a rabbit polls
        # every ten seconds, this one every two.
        time.sleep(2)
    return None


def start(name: str, flash: str) -> Bridge:
    b = Bridge(name, flash)
    b.up()
    return b


def version(b: Bridge) -> str:
    m = re.search(r"proof: bridge (\d+\.\d+\.\d+)", b.text())
    return m.group(1) if m else "?"


def order(what: str):
    warren(f"order?m={MAC}&{what}")


def main():
    flash = f"{OUT}/flash.bin"
    shutil.copy(f"{OUT}/flash-fresh.bin", flash)
    print(f"warren: {warren('state')['backend']}; {P.qemu_version()}", flush=True)

    # --- held: nothing is asked while the key waits for its owner -----------
    b = start("u-1", flash)
    if version(b) != VA:
        fail("held", f"the bridge runs {version(b)}, wanted {VA}", b)
    b.get(POLL)                                         # adopts
    # a PIC that told no key is an older build: its request for its image goes out, as before
    b.get(FW)
    if warren("state")["seen"]["fw_forwarded"] != 1:
        fail("held", f"an older PIC's request did not go out: {warren('state')['seen']}", b)
    st, _ = b.cmd("K", bytes([BOARD]) + PIC_KEY)        # the PIC tells its key at each start
    if st != 0 or "the PIC (board 25) gave its image key" not in b.text():
        fail("held", f"'K' answered {st}", b)
    order(f"do=pic&v={PV}&file={OUT}/P.signed")
    t0 = P.bridge_ms(b)
    polls(b, lambda: P.bridge_ms(b) > t0 + 25000)
    st, got = b.get(FW)
    w = warren("state")
    if w["keys"][MAC]["state"] != "pending" or w["seen"]["bo"] or w["seen"]["pi"]:
        fail("held", f"asked while pending: {w['seen']}", b)
    if w["seen"]["fw_forwarded"] != 1 or not got.startswith(b"HTTP/1.0 404"):
        fail("held", f"the PIC's request after 'K': forwarded {w['seen']['fw_forwarded']}, answered {got[:30]!r}", b)
    ok("held", "a PIC that told no key has its image request sent on as before; 'K' takes its key, and from then on "
       "that request never leaves the bridge (404 while it holds no checked image); with the adoption key "
       "pending the bridge asks nothing of the Terrier for itself (25 s)")

    # --- confirmed: the PIC's image, signed twice, checked here, given to the PIC
    warren(f"confirm?m={MAC}")
    b.case()
    if not polls(b, lambda: PV in warren("state")["seen"]["ph"]):
        fail("pic", f"the bridge never said it holds the image: {warren('state')['seen']}", b)
    w = warren("state")
    if w["seen"]["bo"][0] != VA or w["seen"]["pb"][0] != "25" or w["seen"]["pi"] != [PV] or w["seen"]["orders"][0] != "pic":
        fail("pic", f"{w['seen']}", b)
    kept = re.search(r"PIC image \d+ for board 25 checked and kept: (\d+) B in (\d+) ms, heap low (\d+) B", b.since())
    sig = re.search(r"Ed25519 good, ML-DSA-65 good, stack left (\d+) B", b.since())
    if not kept or not sig:
        fail("pic", "no telemetry of the check in the log", b)
    st, got = b.get(FW)
    raw = open(f"{OUT}/P.bin", "rb").read()
    head = bytearray(b"\xff" * 64)
    head[:12] = raw[0x40:0x4C]
    head[12:16] = bytes(4)
    head[16:48] = hmac.new(PIC_KEY, bytes(head[:12]) + raw, hashlib.sha256).digest()
    hdr, _, body = got.partition(b"\r\n\r\n")
    if not hdr.startswith(b"HTTP/1.0 200") or f"Content-Length: {64 + len(raw)}".encode() not in hdr or body != bytes(head) + raw:
        fail("pic", f"the PIC was given {len(body)} B after {hdr[:60]!r}: not the loader's head and the image", b)
    if warren("state")["seen"]["fw_forwarded"] != 1 or PIC_KEY.hex() in b.text().lower():
        fail("pic", "the PIC's request went out, or its key is in the bridge's log", b)
    # the PIC starts again (its loader took the image): the copy has served
    b.cmd("K", bytes([BOARD]) + PIC_KEY)
    order("do=none")
    n = len(warren("state")["seen"]["bo"])
    if not polls(b, lambda: len(warren("state")["seen"]["bo"]) > n):
        fail("pic", "the bridge never asked again", b)
    if warren("state")["seen"]["ph"][-1] != "":
        fail("pic", f"still held after the PIC restarted: {warren('state')['seen']['ph']}", b)
    ok("pic", f"once confirmed the bridge asks (bo={VA}, pb=25), fetches the PIC image the Terrier names, checks "
       f"both signatures ({kept.group(1)} B in {kept.group(2)} ms of its clock, heap low {kept.group(3)} B, "
       f"signature stack left {sig.group(1)} B) and says it holds it; the PIC's request is then answered by the "
       "bridge with the loader's head, HMAC under the PIC's own key, and the image, byte for byte what "
       "mkimage.py makes; nothing went to the Terrier; freed when the PIC starts again")

    # --- PIC images that must not reach the PIC ---------------------------------
    for name, file, why in (("other keys", "P.other", 2), ("the bridge's own keys", "P.bridgekeys", 2),
                            ("the bridge's domain", "P.asbridge", 2),
                            ("a byte changed", "P.changed", 2), ("another board", "P27.signed", 3)):
        b.stop()
        b = start("u-p-" + file.replace(".", "-"), flash)    # a failure is kept until the next start
        b.cmd("K", bytes([BOARD]) + PIC_KEY)
        b.case()
        n, npf = len(warren("state")["seen"]["pi"]), len(warren("state")["seen"]["pf"])
        order(f"do=pic&v={PV}&file={OUT}/{file}")
        # said by this start of the bridge, after this fetch: not the one before's
        if not polls(b, lambda: f"{PV}.{why}" in warren("state")["seen"]["pf"][npf:]):
            fail("pic-refused", f"{name}: not said: {warren('state')['seen']['pf'][-3:]}", b)
        # a signature refused is both halves BAD: these keys or this domain, not one algorithm's slip
        if why == 2 and ("Ed25519 BAD, ML-DSA-65 BAD" not in b.since() or "built without the PIC's keys" in b.since()):
            fail("pic-refused", f"{name}: not refused by both signatures under the PIC's keys", b)
        st, got = b.get(FW)
        w = warren("state")
        if not got.startswith(b"HTTP/1.0 404") or w["seen"]["fw_forwarded"] != 1 or len(w["seen"]["pi"]) != n + 1 \
                or w["order"][MAC]["do"] != "none" or w["seen"]["ph"][-1] != "":
            fail("pic-refused", f"{name}: the PIC got {got[:40]!r}; {w['seen']['pi']}, {w['order']}", b)
    ok("pic-refused", "a PIC image signed with other keys, with the bridge's own keys, with the PIC's keys as a "
       "bridge image (the other domain), with a byte "
       f"changed (pf={PV}.2) or for another board (pf={PV}.3) is fetched once, refused, said, withdrawn; the PIC "
       "asking for its image is given none")

    # --- a bad signature: fetched once, refused, said, withdrawn -------------
    b.case()
    order(f"do=update&v={VB}&file={OUT}/B.other")
    if not polls(b, lambda: warren("state")["seen"]["bf"]):
        fail("other-keys", f"no failure said: {warren('state')['seen']}", b)
    w = warren("state")
    if w["seen"]["bf"] != [f"{VB}.2"] or w["seen"]["bi"] != [VB] or w["order"][MAC]["do"] != "none" \
            or "signature refus" not in b.since() or "proof: restart" in b.since():
        fail("other-keys", f"bf {w['seen']['bf']}, bi {w['seen']['bi']}, order {w['order']}", b)
    took = re.search(r"refused after (\d+) B, (\d+) ms", b.since())
    ok("other-keys", f"a bridge image signed with other keys (the PIC images') is fetched ({took.group(1)} B in {took.group(2)} ms of the "
       f"bridge's clock), refused by both signatures, said to the Terrier (bf={VB}.2), which withdraws it; no restart")
    b.stop()

    # after the power cut, the old image still runs and may be offered that version again
    b = start("u-2", flash)
    if version(b) != VA:
        fail("other-keys", f"after the refusal the bridge runs {version(b)}", b)
    st, _ = b.cmd("K", bytes([BOARD]) + PIC_KEY)

    # --- a download cut half way ----------------------------------------------
    b.case()
    order(f"do=update&v={VB}&file={OUT}/B.signed&cut=1")
    if not polls(b, lambda: len(warren("state")["seen"]["bf"]) > 1):
        fail("cut", f"no failure said: {warren('state')['seen']}", b)
    w = warren("state")
    if w["seen"]["bf"][-1] != f"{VB}.1" or "proof: restart" in b.since():
        fail("cut", f"bf {w['seen']['bf']}", b)
    ok("cut", f"an image cut half way with no close_notify is not installed, and said (bf={VB}.1)")
    b.stop()
    shutil.copy(flash, f"{OUT}/flash-before.bin")

    # --- the restart ------------------------------------------------------------
    b = start("u-3", flash)
    b.cmd("K", bytes([BOARD]) + PIC_KEY)
    b.case()
    order("do=restart")
    if not polls(b, lambda: "proof: restart (asked by the Terrier)" in b.since()):
        fail("restart", f"no restart: {warren('state')['seen']['orders']}", b)
    w = warren("state")
    if w["order"][MAC]["do"] != "none" or w["seen"]["orders"][-1] != "restart":
        fail("restart", f"order {w['order']}", b)
    b.stop()
    b = start("u-4", flash)
    b.cmd("K", bytes([BOARD]) + PIC_KEY)
    n = len(warren("state")["seen"]["orders"])
    b.case()
    if not polls(b, lambda: len(warren("state")["seen"]["orders"]) > n):
        fail("restart", "after the restart the bridge never asked", b)
    w = warren("state")
    if w["seen"]["orders"][n:] != ["none"] or "proof: restart" in b.since():
        fail("restart", f"restarted again: {w['seen']['orders'][n:]}", b)
    ok("restart", "the Terrier's 'restart' is taken once: the bridge restarts, asks again after its start and is "
       "told nothing more")

    # --- the witness: a signed image, taken; it runs after the restart --------
    b.case()
    order(f"do=update&v={VB}&file={OUT}/B.signed")
    if not polls(b, lambda: "proof: restart (update taken)" in b.since(), 600):
        fail("update", f"not taken: {warren('state')['seen']}", b)
    took = re.search(r"update to \S+ taken: (\d+) B in (\d+) ms, heap low (\d+) B", b.since())
    sig = re.search(r"Ed25519 good, ML-DSA-65 good, stack left (\d+) B", b.since())
    if not took or not sig:
        fail("update", "no telemetry of the update in the log", b)
    b.stop()
    shutil.copy(flash, f"{OUT}/flash-taken.bin")
    b = start("u-5", flash)
    if version(b) != VB:
        fail("update", f"after the update the bridge runs {version(b)}, wanted {VB}", b)
    b.cmd("K", bytes([BOARD]) + PIC_KEY)
    b.case()
    # it must run its 30 s to be kept, and say so
    if not polls(b, lambda: f"the update to {VB} took" in b.since(), 600):
        fail("update", "the new image never said it was kept", b)
    if not polls(b, lambda: warren("state")["seen"]["bo"][-1] == VB):
        fail("update", f"the new image never asked: {warren('state')['seen']['bo']}", b)
    w = warren("state")
    if w["order"][MAC]["do"] != "none":
        fail("update", f"order {w['order']}", b)
    b.stop()
    b = start("u-6", flash)
    if version(b) != VB or "did not start" in b.text():
        fail("update", f"a second start runs {version(b)}", b)
    ok("update", f"a signed image offered by the Terrier is fetched inside the session on the key ({took.group(1)} B "
       f"in {took.group(2)} ms of the bridge's clock, heap low {took.group(3)} B; signature stack left "
       f"{sig.group(1)} B), both signatures good, taken; after the restart {VB} runs, is kept after 30 s, asks "
       f"as {VB} and the Terrier's offer ends; it still runs after another power cut")

    # --- back to an older version: nothing forbids it -------------------------
    b.cmd("K", bytes([BOARD]) + PIC_KEY)
    b.case()
    order(f"do=update&v={VA}&file={OUT}/A.signed")
    if not polls(b, lambda: "proof: restart (update taken)" in b.since(), 600):
        fail("older", f"not taken: {warren('state')['seen']}", b)
    b.stop()
    b = start("u-7", flash)
    if version(b) != VA:
        fail("older", f"the bridge runs {version(b)}, wanted {VA}", b)
    ok("older", f"{VB} takes {VA} when its owner chooses it: no anti-rollback")
    b.stop()

    # --- an image that does not stay up: the bootloader comes back, and it is said
    shutil.copy(f"{OUT}/flash-taken.bin", flash)
    b = start("u-8", flash)                             # B's first start...
    if version(b) != VB:
        fail("rolled-back", f"the bridge runs {version(b)}", b)
    b.stop()                                            # ...cut before its 30 s
    b = start("u-9", flash)
    if version(b) != VA or f"the update to {VB} did not start" not in b.text():
        fail("rolled-back", f"the bridge runs {version(b)} and does not say the update failed", b)
    b.cmd("K", bytes([BOARD]) + PIC_KEY)
    b.case()
    n = len(warren("state")["seen"]["bf"])
    order(f"do=update&v={VB}&file={OUT}/B.signed")
    if not polls(b, lambda: len(warren("state")["seen"]["bf"]) > n):
        fail("rolled-back", f"the failure was not said: {warren('state')['seen']}", b)
    w = warren("state")
    if w["seen"]["bf"][-1] != f"{VB}.4" or w["order"][MAC]["do"] != "none" or "fetching" in b.since():
        fail("rolled-back", f"bf {w['seen']['bf']}, order {w['order']}", b)
    ok("rolled-back", f"an image cut before it ran its 30 s is undone by the bootloader: {VA} runs again, says so "
       f"(bf={VB}.4), the Terrier withdraws the offer and the image is not fetched again")
    b.stop()


if __name__ == "__main__":
    main()
