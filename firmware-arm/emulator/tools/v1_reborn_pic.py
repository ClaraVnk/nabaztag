#!/usr/bin/env python3
"""The rabbit's side of v1-reborn-kx-proof.sh: starts the bridge's image in
Espressif's QEMU (cold, on a flash that is kept between starts), speaks the
PIC's line to it on UART1 (the frames of v1-native/src/app/esp.c: S, O, W,
R, C) and asks the proof's warren what it saw. One case after another;
prints `ok <case>: ...` or `FAIL <case>: ...`, and exits 1 at the first
failure.

    python3 v1_reborn_pic.py OUT HTTP_PORT

OUT holds flash-fresh.bin and efuse.bin, and receives the logs. Run inside
the bridge's build container, in the warren's network namespace.
"""
import hashlib
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import time
import urllib.request

OUT, HTTP = sys.argv[1], int(sys.argv[2])
MAC = "0019dbdeadbe"
HOST = "10.0.2.2"                       # QEMU's name for the machine it runs on
OPEN, CONNECTING, EOF, FAILED, RESET, NO_WIFI = range(6)
POLL = ("GET /vl/FR/p3.jsp?sn=%s&v=31&st=01&tc=00000000&vl=01 HTTP/1.0\r\n"
        "User-Agent: VIOLET\r\nHost: %s\r\n\r\n" % (MAC.upper(), HOST)).encode()
HELD = bytes([0x7F, 0x03, 0, 0, 1, 10, 0xFF, 0x0A])
ANSWER = bytes([0x7F, 0x03, 0, 0, 1, 1, 0x11, 0, 0, 2, 3, 12, 0xFF, 0x0A])
QEMU = os.environ.get("V1_QEMU") or "qemu-system-riscv32"     # another release's, for a control


def crc16(data: bytes) -> int:
    """CRC-16/CCITT-FALSE, as the PIC's crc_add."""
    crc = 0xFFFF
    for b in data:
        crc = ((crc >> 8) | (crc << 8)) & 0xFFFF
        crc ^= b
        crc ^= (crc & 0xFF) >> 4
        crc ^= (crc << 12) & 0xFFFF
        crc ^= ((crc & 0xFF) << 5) & 0xFFFF
    return crc


def qemu_version() -> str:
    """Which emulator the cases ran under: said in each proof's log."""
    out = subprocess.run([QEMU, "--version"], capture_output=True, text=True).stdout
    return out.splitlines()[0] if out else "?"


def warren(path: str) -> dict:
    with urllib.request.urlopen(f"http://127.0.0.1:{HTTP}/_proof/{path}", timeout=10) as r:
        return json.load(r)


class Bridge:
    """One start of the bridge, and the PIC's line to it."""

    NIC = "user,model=open_eth"         # v1_portal_proof.py adds the pages' ports

    def __init__(self, name: str, flash: str):
        self.log = f"{OUT}/{name}.log"
        sock = f"{OUT}/u1.sock"
        for f in (self.log, sock):
            if os.path.exists(f):
                os.remove(f)
        self.q = subprocess.Popen([
            QEMU, "-machine", "esp32c3", "-display", "none",
            # -icount: with esp_develop_9.0.0_20240606 and without it the bridge
            # hung about one run in two (a yield asked for inside a critical
            # section never taken; gdb on QEMU's stub, 2026-12-21). With it,
            # still one proof in two (2026-12-23): that release loses
            # interrupts, and the Containerfile now takes 9.2.2. Kept: the
            # twenty runs that passed on 9.2.2 had it.
            "-icount", "3", "-monitor", "none",
            "-drive", f"file={flash},if=mtd,format=raw",
            "-drive", f"file={OUT}/efuse.bin,if=none,format=raw,id=efuse",
            "-global", "driver=nvram.esp32c3.efuse,property=drive,value=efuse",
            "-global", "driver=timer.esp32c3.timg,property=wdt_disable,value=true",
            "-global", "driver=esp32c3.gpio,property=strap_mode,value=0x08",
            "-nic", self.NIC,
            "-serial", f"file:{self.log}", "-serial", f"unix:{sock},server=on,wait=off"])
        end = time.time() + 20
        while not os.path.exists(sock) and time.time() < end:
            time.sleep(0.1)
        self.s = socket.socket(socket.AF_UNIX)
        self.s.connect(sock)
        self.seq = 0
        self.mark = 0                    # where in the log the current case began

    def stop(self):
        self.s.close()
        self.q.kill()
        self.q.wait()

    def text(self) -> str:
        return open(self.log, errors="replace").read() if os.path.exists(self.log) else ""

    def since(self) -> str:
        return self.text()[self.mark:]

    def case(self):
        self.mark = len(self.text())

    def wait_log(self, pat: str, t: float) -> bool:
        end = time.time() + t
        while time.time() < end:
            if re.search(pat, self.text()):
                return True
            time.sleep(0.2)
        return False

    def _read(self, n: int, t: float) -> bytes:
        out = b""
        self.s.settimeout(t)
        try:
            while len(out) < n:
                c = self.s.recv(n - len(out))
                if not c:
                    break
                out += c
        except socket.timeout:
            pass
        return out

    def cmd(self, c: str, payload: bytes = b""):
        """One command and its answer, as esp_cmd: (status, payload), three tries."""
        for _ in range(3):
            body = bytes([self.seq, ord(c), len(payload)]) + payload
            self.s.sendall(b"\x01" + body + crc16(body).to_bytes(2, "big"))
            while True:
                b = self._read(1, 1.0)
                if b in (b"\x02", b""):
                    break
            head = self._read(3, 0.5) if b else b""
            if len(head) == 3 and head[0] == self.seq:
                rest = self._read(head[2] + 2, 0.5)
                if len(rest) == head[2] + 2 and crc16(head + rest) == 0:
                    self.seq = (self.seq + 1) & 0xFF
                    return head[1], rest[:-2]
        time.sleep(2)
        print(f"FAIL: the bridge does not answer '{c}'; the end of its log:")
        print(self.text()[-2500:])
        self.stop()
        sys.exit(1)

    def up(self, t: float = 90):
        end = time.time() + t
        while time.time() < end:
            st, p = self.cmd("S")
            if st == 0:
                return p[:6].hex()
            time.sleep(0.5)
        raise RuntimeError("the bridge's network never came up")

    def get(self, request: bytes, t: float = 60):
        """What the PIC does with a request: open port 80, write, read to
        the end. (the last status, the bytes read)."""
        self.cmd("O", bytes([0, 0, 80]) + HOST.encode())
        for i in range(0, len(request), 240):
            self.cmd("W", request[i:i + 240])
        got, end = b"", time.time() + t
        while time.time() < end:
            st, p = self.cmd("R", bytes([240]))
            got += p
            if st not in (OPEN, CONNECTING):
                self.cmd("C")
                return st, got
            if not p:
                time.sleep(0.05)
        self.cmd("C")
        return -1, got


def key(b: Bridge):
    """What 'S' says of the adoption key (LINK_VERSION 3 and up): (state, colours)."""
    st, p = b.cmd("S")
    if len(p) != 24 or p[6] != 5:
        fail("line", f"'S' answers {len(p)} bytes, version {p[6] if len(p) > 6 else '?'}", b)
    bits = p[10] << 8 | p[11]
    return p[9], "".join(str((bits >> (3 * (4 - i))) & 7) for i in range(5))


def bridge_ms(b: Bridge) -> int:
    """The bridge's own clock at its last log line (QEMU's is not the wall's)."""
    m = re.findall(r"^[IWE] \((\d+)\)", b.text(), re.M)
    return int(m[-1]) if m else 0


def wait_key(b: Bridge, state: int, t: float = 90):
    """'S' until the key's state is `state`; the PIC's polls go on meanwhile."""
    end = time.time() + t
    while time.time() < end:
        k = key(b)
        if k[0] == state:
            return k
        time.sleep(0.5)
    return key(b)


NONE, PENDING, CONFIRMED, REFUSED = range(4)


def body_of(raw: bytes) -> bytes:
    return raw.split(b"\r\n\r\n", 1)[1] if b"\r\n\r\n" in raw else b""


def fail(case: str, why: str, b: Bridge | None = None):
    print(f"FAIL {case}: {why}")
    if b is not None:
        print("--- the bridge's log for this case ---")
        print(b.since()[-3000:])
        b.stop()
    sys.exit(1)


def ok(case: str, what: str):
    print(f"ok {case}: {what}", flush=True)


def colours(b: Bridge) -> str | None:
    m = re.findall(r"colours (\d{5})", b.since())
    return m[-1] if m else None


def main():
    flash = f"{OUT}/flash.bin"
    shutil.copy(f"{OUT}/flash-fresh.bin", flash)
    backend = warren("state")["backend"]
    print(f"warren: {backend}")

    # --- a bridge with no key: the exchange, then the session ---------------
    b = Bridge("start-1", flash)
    sn = b.up()
    if sn != MAC:
        fail("adopt", f"the bridge says serial number {sn}", b)
    if not b.wait_log("proof: bridge .* key none", 5):
        fail("adopt", "the fresh bridge does not say it has no key", b)
    b.case()
    st, raw = b.get(POLL)
    w = warren("state")
    row = w["keys"].get(MAC)
    if row is None or row["hw"] != "v1reborn" or row["state"] != "pending":
        fail("adopt", f"the warren holds {row}", b)
    if colours(b) != row["colors"]:
        fail("adopt", f"colours: the bridge {colours(b)}, the warren {row['colors']}", b)
    if st != EOF or body_of(raw) != HELD or w["seen"]["held"] != 1:
        fail("adopt", f"the poll: status {st}, {raw!r}", b)
    if not re.search(r"psk: TLSv1\.3, TLS1-3-\S+, identity " + MAC, b.since()):
        fail("adopt", "no TLS 1.3 session on the key in the bridge's log", b)
    if "adoption v3, committed" not in b.since() or w["seen"]["kx"] != 1 or w["seen"]["kx_ct"] != 1:
        fail("adopt", f"not one adoption v3 exchange: {w['seen']}", b)
    k = key(b)
    if k != (PENDING, row["colors"]):
        fail("adopt", f"'S' says the key is {k}, wanted pending with {row['colors']}", b)
    stack = re.search(r"stack left (\d+) B", b.since())
    ok("adopt", f"hybrid key agreed by adoption v3 (committed), colours {row['colors']} on both sides; the poll went inside TLS 1.3 "
       f"on that key and was held (pending); 'S' tells the PIC pending and those colours; "
       f"kx stack left {stack.group(1) if stack else '?'} B")
    first = row

    # --- what the bridge says of itself, for the PIC's bt= -----------------
    # (link.h LINK_TEL; the signal, channel and losses are proof_net.c's)
    st, p = b.cmd("S")
    tel = p[12:24]
    ver = [int(x) for x in re.search(r"proof: bridge (\d+)\.(\d+)\.(\d+)", b.text()).groups()]
    if p[7] != 256 - 61 or tel[0] != 1 or list(tel[1:4]) != ver or tel[4] != 6 or tel[5] != 2 \
            or tel[6] << 8 | tel[7] > 2 or tel[8] == 0 or tel[11] != 0:
        fail("tel", f"'S' says signal {p[7] - 256}, telemetry {tel.hex()}", b)
    ok("tel", f"'S' carries the signal ({p[7] - 256} dBm) and the bridge's twelve bytes: format 1, version "
       f"{'.'.join(map(str, ver))}, channel {tel[4]}, {tel[5]} losses, {tel[6] << 8 | tel[7]} min up, "
       f"reset reason {tel[8]}, line {tel[9]} bad CRC {tel[10]} repeats, {tel[11]} failed connections")

    # --- the owner confirms: the poll and a sound, byte for byte ------------
    b.case()
    # while it waits, the bridge asks the Terrier whether the owner answered
    end = time.time() + 90
    while warren("state")["seen"]["state"] < 1 and time.time() < end:
        time.sleep(0.5)
    w = warren("state")
    if w["seen"]["state"] < 1 or not re.fullmatch(r"\d+\.\d+\.\d+", w["seen"]["bv"]) or key(b)[0] != PENDING:
        fail("state", f"the key's state was not asked while pending: {w['seen']}", b)
    warren(f"confirm?m={MAC}")
    k = wait_key(b, CONFIRMED)
    if k[0] != CONFIRMED or "the Terrier says the key is confirmed" not in b.since():
        fail("state", f"'S' says {k} after the owner confirmed", b)
    # confirmed, it stops asking: 25 s of the bridge's own time, polls going on
    asked, t0 = warren("state")["seen"]["state"], bridge_ms(b)
    while bridge_ms(b) < t0 + 25000:
        if b.get(POLL)[0] != EOF:
            fail("state", "a poll failed", b)
    w = warren("state")
    if w["seen"]["state"] != asked:
        fail("state", f"asked {w['seen']['state'] - asked} more times once confirmed", b)
    ok("state", f"asked inside the session while pending (bv={w['seen']['bv']}), {asked} times; the owner confirms, "
       f"'S' says confirmed, and it is not asked again (25 s)")
    b.case()
    st, raw = b.get(POLL)
    if st != EOF or body_of(raw) != ANSWER:
        fail("confirmed", f"the poll: status {st}, {raw!r}", b)
    st, raw = b.get(f"GET /vl/v1/snd?sn={MAC.upper()}&i=01&n=12000 HTTP/1.0\r\nHost: {HOST}\r\n\r\n".encode())
    snd = bytes((i * 7 + (i >> 8)) & 0xFF for i in range(12000))
    if st != EOF or body_of(raw) != snd:
        fail("confirmed", f"the sound: status {st}, {len(body_of(raw))} B", b)
    ok("confirmed", f"the poll answered in full; a 12,000 B sound read through the line, sha256 "
       f"{hashlib.sha256(body_of(raw)).hexdigest()[:16]}, the warren's")

    # --- the connection cut short is not an end ------------------------------
    b.case()
    st, raw = b.get(f"GET /vl/v1/snd?sn={MAC.upper()}&i=01&n=12000&cut=1 HTTP/1.0\r\nHost: {HOST}\r\n\r\n".encode())
    if st != RESET or len(body_of(raw)) >= 12000:
        fail("cut", f"status {st}, {len(body_of(raw))} B", b)
    ok("cut", f"a sound cut after {len(body_of(raw))} B with no close_notify reads as broken (status 4), not as ended")

    b.stop()

    # --- the power cut and back: the key is kept, no new exchange -----------
    b = Bridge("start-2", flash)
    b.up()
    if not b.wait_log("proof: bridge .* key kept", 5):
        fail("kept", "the bridge does not say it kept its key", b)
    if key(b)[0] != CONFIRMED:
        fail("kept", f"'S' says {key(b)} before anything was asked: a confirmed rabbit would show its colours at each start", b)
    asked = warren("state")["seen"]["state"]
    b.case()
    st, raw = b.get(POLL)
    end = time.time() + 60
    while warren("state")["seen"]["state"] == asked and time.time() < end:
        time.sleep(0.5)
    w = warren("state")
    if w["seen"]["state"] != asked + 1:
        fail("kept", f"the key's state asked {w['seen']['state'] - asked} times after the start, wanted once", b)
    if st != EOF or body_of(raw) != ANSWER or w["seen"]["kx"] != 1 or w["keys"][MAC]["fp"] != first["fp"]:
        fail("kept", f"status {st}, kx asked {w['seen']['kx']} times", b)
    ok("kept", "after a cold start the key comes from NVS, confirmed at once for the PIC: the poll goes on it, "
       "no second exchange, its state asked once")

    # --- the owner says the colours differ: refused, then a new exchange ----
    b.case()
    warren(f"reject?m={MAC}")
    sts = [b.get(POLL)[0]]
    if key(b)[0] != REFUSED:
        fail("rejected", f"'S' says {key(b)} after a refused handshake", b)
    sts += [b.get(POLL)[0] for _ in range(2)]
    if sts != [FAILED] * 3 or len(re.findall("the key was refused", b.since())) != 3:
        fail("rejected", f"statuses {sts}", b)
    st, raw = b.get(POLL)
    w = warren("state")
    row = w["keys"][MAC]
    if st != EOF or body_of(raw) != HELD or row["state"] != "pending" or row["fp"] == first["fp"] \
            or colours(b) != row["colors"]:
        fail("rejected", f"status {st}, the warren holds {row}, the bridge's colours {colours(b)}", b)
    if key(b) != (PENDING, row["colors"]):
        fail("rejected", f"'S' says {key(b)} after the new exchange", b)
    ok("rejected", f"a rejected key is refused three times ('S': refused, no colours to show), then a new "
       f"exchange: another key, colours {row['colors']} on both sides and in 'S', held again")
    b.stop()

    # --- a bridge that lost its key, a warren that holds one: no way round --
    warren(f"confirm?m={MAC}")
    plain_before = warren("state")["seen"]["plain_polls"]
    shutil.copy(f"{OUT}/flash-fresh.bin", flash)
    b = Bridge("start-3", flash)
    b.up()
    b.case()
    sts = [b.get(POLL)[0] for _ in range(2)]
    w = warren("state")
    if sts != [FAILED] * 2 or w["seen"]["kx_409"] != 1 or w["seen"]["plain_polls"] != plain_before \
            or "already holds a key" not in b.since() or key(b)[0] != REFUSED:
        fail("lost", f"statuses {sts}, {w['seen']}", b)
    ok("lost", "a bridge without its key is refused a new one (409) while the warren holds the old; "
       "its polls fail, none goes in the clear, and the Terrier is not asked again at once")
    b.stop()

    # --- somebody in the middle of the exchange ------------------------------
    warren("forget")
    warren("mode?kx=tamper")
    shutil.copy(f"{OUT}/flash-fresh.bin", flash)
    b = Bridge("start-4", flash)
    b.up()
    b.case()
    st, raw = b.get(POLL)
    w = warren("state")
    row = w["keys"][MAC]
    if st != FAILED or "the key was refused" not in b.since() or w["seen"]["tls_refused"] < 1:
        fail("tampered", f"status {st}", b)
    ok("tampered", f"one bit of the ciphertext changed on the way: the two sides hold different keys "
       f"(colours {colours(b)} on the rabbit, {row['colors']} on the page), and the session is refused")
    b.stop()

    # --- no way down to v2, and no nonce but the committed one ---------------
    for case, mode, said, what in (
            ("v2only", "v2only", "no adoption v3 offer",
             "an answer without a commitment (v2, where the colours can be ground) is refused"),
            ("badreveal", "badreveal", "revealed a nonce it had not committed to",
             "a nonce that is not the committed one is refused")):
        warren("forget")
        warren(f"mode?kx={mode}")
        plain_before = warren("state")["seen"]["plain_polls"]
        shutil.copy(f"{OUT}/flash-fresh.bin", flash)
        b = Bridge(f"start-{case}", flash)
        b.up()
        b.case()
        st, raw = b.get(POLL)
        w = warren("state")
        if st != FAILED or said not in b.since() or colours(b) is not None \
                or w["seen"]["plain_polls"] != plain_before or key(b)[0] != NONE:
            fail(case, f"status {st}, the bridge's colours {colours(b)}, {w['seen']}", b)
        b.stop()
        # cold again: nothing was kept
        b = Bridge(f"start-{case}-2", flash)
        b.up()
        if not b.wait_log("proof: bridge .* key none", 5):
            fail(case, "the bridge kept a key", b)
        ok(case, f"{what}: no key kept by the bridge, its poll fails, none goes in the clear")
        b.stop()

    # --- a server that has no exchange: as before ----------------------------
    warren("forget")
    warren("mode?kx=off")
    shutil.copy(f"{OUT}/flash-fresh.bin", flash)
    b = Bridge("start-5", flash)
    b.up()
    b.case()
    st, raw = b.get(POLL)
    w = warren("state")
    if st != EOF or body_of(raw) != ANSWER or "no key exchange" not in b.since() or w["keys"] or key(b)[0] != NONE:
        fail("no-kx", f"status {st}, {raw!r}", b)
    ok("no-kx", "a server without kx.jsp (404) is spoken to as before: the poll is answered, no key anywhere")
    b.stop()


if __name__ == "__main__":
    main()
