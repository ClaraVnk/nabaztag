#!/usr/bin/env python3
"""A server shaped like the Terrier's p3.jsp for the native v1 firmware's
proofs: prints each request and answers 7F, a frame 03 (poll interval 1),
FF 0A -- what the Terrier sends a rabbit it has no program for. With
--offer, the answer also carries our frame 10 (the image version the server
holds, two bytes) and GET /vl/v1/fw serves --image, as DESIGN.md section 8
asks of the Terrier.

    python3 tools/v1_native_warren.py 28160 [--offer 31 --image app-31.img]

With --queue, the Terrier's queue of sounds (v1store): from the second poll
on every answer offers the first one waiting (frame 13, its length) and
each GET /vl/v1/snd takes one out. --asleep-polls FROM TO: frame 14 in the
answers to those polls, as the Terrier says the night at each poll.
--ears-from POLL LEFT RIGHT: frame 11 says these places from that poll on
(an ear order in the same answer as a sound). --queue-frames HEX...: with
--queue, the frames that go before each sound's offer, the first's with the
first sound's (a scene's moves, frame 19, as the Terrier sends them).
--sound-at POLL offers --sound in that poll's answer instead of the second;
--sound-cut BYTES closes the connection that far into it.
--frames counts the polls from each start of the rabbit (st=00); --once
counts them from the warren's.
"""
import argparse
import socket

p = argparse.ArgumentParser()
p.add_argument("--host", default="127.0.0.1", help="0.0.0.0 for a real bridge on the bench (v1-esp32-bench.sh)")
p.add_argument("port", type=int)
p.add_argument("--offer", type=int, default=0, help="frame 10: the version offered")
p.add_argument("--image", help="the file GET /vl/v1/fw serves")
p.add_argument("--leds", help="frame 12 in the second answer: five LEDs (bits R1 G2 B4, top first) and seconds, as 1,2,4,3,7,3")
p.add_argument("--sound", help="frame 13 in the second answer: an Audi file, served at GET /vl/v1/snd")
p.add_argument("--sound-at", type=int, default=2, help="the poll whose answer offers --sound (2: before the ears have found their homes)")
p.add_argument("--sound-cut", type=int, default=0, help="GET /vl/v1/snd sends that many bytes of --sound and closes: a connection lost under a sound")
p.add_argument("--asleep", type=int, default=0, help="frame 14 in the third answer: asleep for MINUTES")
p.add_argument("--config", nargs=2, metavar=("SERVER", "SSID"), help="frame 15 in the third answer")
p.add_argument("--rest", type=int, help="frame 16 with every answer: the base's breathing colour (bits R1 G2 B4)")
p.add_argument("--ears", type=int, nargs=2, metavar=("LEFT", "RIGHT"),
               help="frame 11: the ears' places, 0-16 holes from the top, with every answer")
p.add_argument("--queue", nargs="+", default=[], metavar="AUDI",
               help="a queue of sounds: offered from the second poll on, one taken out by each GET /vl/v1/snd")
p.add_argument("--asleep-polls", type=int, nargs=2, metavar=("FROM", "TO"),
               help="frame 14 (one minute) in the answers to polls FROM..TO")
p.add_argument("--ears-from", type=int, nargs=3, metavar=("POLL", "LEFT", "RIGHT"),
               help="frame 11 with these places from poll POLL on")
p.add_argument("--frames", nargs=3, action="append", default=[], metavar=("FROM", "TO", "HEX"),
               help="these frames, as hex, in the answers to polls FROM to TO (several times)")
p.add_argument("--once", nargs=2, action="append", default=[], metavar=("POLL", "HEX"),
               help="these frames in the answer to the POLLth poll since this warren started, whatever "
                    "the rabbit's starts (frame 1A: a restart, asked once)")
p.add_argument("--queue-frames", nargs="+", default=[], metavar="HEX",
               help="with --queue: frames, as hex, before the offer of the sound of the same rank ('-' for none)")
a = p.parse_args()

BODY = bytes([0x7F, 0x03, 0, 0, 1, 1])
if a.offer:
    BODY += bytes([0x10, 0, 0, 2, a.offer >> 8, a.offer & 0xFF])
if a.ears:
    BODY += bytes([0x11, 0, 0, 2, a.ears[0], a.ears[1]])
if a.rest is not None:
    BODY += bytes([0x16, 0, 0, 1, a.rest])
BODY += bytes([0xFF, 0x0A])
# Frames 12 and 13 once, in the second answer (the first one confirms the
# image and starts the ears): the LEDs ordered, the sound offered.
ONCE = b""
if a.leds:
    v = [int(x) for x in a.leds.split(",")]
    ONCE += bytes([0x12, 0, 0, 6] + v[:6])
SOUND = open(a.sound, "rb").read() if a.sound else b""
OFFER = bytes([0x13, 0, 0, 4, 1]) + len(SOUND).to_bytes(3, "big") if SOUND else b""
THIRD = b""
if a.asleep:
    THIRD += bytes([0x14, 0, 0, 2]) + a.asleep.to_bytes(2, "big")
if a.config:
    tlv = b""
    for t, v in ((1, a.config[0]), (2, a.config[1])):
        tlv += bytes([t, len(v)]) + v.encode()
    THIRD += bytes([0x15]) + len(tlv).to_bytes(3, "big") + tlv
QUEUE = [open(f, "rb").read() for f in a.queue]
QFRAMES = [b"" if h == "-" else bytes.fromhex(h) for h in a.queue_frames]
QFRAMES += [b""] * (len(QUEUE) - len(QFRAMES))
polls = 0
ever = 0                                # polls since this warren started

s = socket.socket()
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind((a.host, a.port))
s.listen(4)
while True:
    c, _ = s.accept()
    c.settimeout(5)
    data = b""
    try:
        while b"\r\n\r\n" not in data:
            chunk = c.recv(4096)
            if not chunk:
                break
            data += chunk
    except OSError:
        pass
    first = data.split(b"\r\n")[0].decode("latin-1", "replace")
    print("REQUEST", first, flush=True)
    if "/vl/v1/fw" in first and a.image:
        body = open(a.image, "rb").read()
        ctype = b"application/octet-stream"
    elif "/vl/v1/snd" in first and QUEUE:
        body, ctype = QUEUE.pop(0), b"application/octet-stream"
        QFRAMES.pop(0)
        print("SOUND taken,", len(QUEUE), "left", flush=True)
    elif "/vl/v1/snd" in first and SOUND:
        body, ctype = SOUND, b"application/octet-stream"
    else:
        # Counted from each start (st=00): the once-frames come to every run
        # of a proof that starts the rabbit several times (the sound switch
        # on silent, 2026-11-26), not to the first run alone.
        # Only the rabbit's polls count: a stranger's "GET / HTTP/1.1" on
        # the port took the second answer, and the sound with it
        # (v1-esp32-proof.sh, 2026-12-03).
        mine = "p3.jsp" in first
        more = b""
        if mine:
            polls = 1 if "st=00" in first else polls + 1
            ever += 1
            more = ONCE if polls == 2 else THIRD if polls == 3 else b""
            for n, hx in a.once:
                if int(n) == ever:
                    more += bytes.fromhex(hx)
            if polls == a.sound_at:
                more += OFFER
            if a.asleep_polls and a.asleep_polls[0] <= polls <= a.asleep_polls[1]:
                more += bytes([0x14, 0, 0, 2, 0, 1])
            for lo, hi, hx in a.frames:
                if int(lo) <= polls <= int(hi):
                    more += bytes.fromhex(hx)
            if QUEUE and polls >= 2:
                more += QFRAMES[0]
                more += bytes([0x13, 0, 0, 4, 1]) + len(QUEUE[0]).to_bytes(3, "big")
            if a.ears_from and polls >= a.ears_from[0]:
                more += bytes([0x11, 0, 0, 2, a.ears_from[1], a.ears_from[2]])
        body = BODY[:-2] + more + BODY[-2:]
        ctype = b"text/html;charset=ISO-8859-1"
    head = (b"HTTP/1.0 200 OK\r\nContent-Type: " + ctype + b"\r\n"
            b"Content-Length: %d\r\n\r\n" % len(body))
    if "/vl/v1/snd" in first and a.sound_cut:
        body = body[:a.sound_cut]
        print("SOUND cut at", len(body), flush=True)
    try:
        c.sendall(head + body)
    except OSError as e:
        print("SEND FAILED", e, flush=True)
    c.close()
