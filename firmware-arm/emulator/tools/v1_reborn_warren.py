#!/usr/bin/env python3
"""A warren for the v1 Reborn's proof (v1-reborn-kx-proof.sh): what the
Terrier does for a rabbit that adopts as a Naboot with kx_commit does
(adoption v3), and what firmware-arm/v1-esp32/REBORN.md asks of it for a v1
behind its bridge.

    python3 v1_reborn_warren.py HTTP_PORT PSK_PORT [--terrier CHECKOUT]

As the Terrier does today (its protocol.py, kx.py, xmpp.py; read, not
guessed):
  GET /vl/kx.jsp?m=<mac>&p=<64 hex>&v=3&hw=<kind>
      our X25519 key (64 hex), a fresh ML-KEM-768 encapsulation key (1184
      raw bytes), then C = SHA-256("nabkx3 commit" || Nw), 32 raw bytes.
      Nothing is kept yet. 409 while a pending or confirmed key is held
      for that MAC (first come, first kept); a rejected one is replaced.
  POST /vl/kx.jsp?m=<mac>&c=3, the ciphertext || Nr (1120 raw bytes)
      "ok" || Nw. The key is HKDF-SHA-256(salt "nabaztag adoption v3",
      X25519 secret || ML-KEM secret, info "nabkx3" || rabbit pub || warren
      pub || SHA-256(ek) || SHA-256(ct) || Nr || Nw), 36 bytes: the key,
      then 15 bits of colours. Kept as pending. 409 when no exchange waits
      for that ciphertext.
  the PSK port
      TLS 1.3 only, an external PSK found by its identity, the rabbit's
      MAC: HKDF-SHA-256(salt "nabaztag tls v1", the key, info "nabtls
      psk"). A pending or confirmed key opens it; any other identity gets
      an empty PSK, which matches no binder. No tickets.
As REBORN.md asks of the Terrier's core, and nothing there does yet:
  inside the PSK port, for a rabbit marked v1reborn: its polls
  (/vl/<lang>/p3.jsp), its sounds (/vl/v1/snd) and the key's state
  (/vl/kx.jsp?m=&s=1), each for the MAC the handshake proved and no other;
  a pending key is held (the poll interval and nothing else); every
  answer ends with close_notify; on the plain port a MAC that has a key
  is refused.
As the Terrier's site does (its nabv1.py, bridge_moved; REBORN.md 6):
  inside the PSK port, /vl/p3.jsp?m=<mac>&was=<old>&wt=<64 hex>: the
  bridge's word that it was <old> before its owner typed another serial
  number. wt is HMAC-SHA-256 under <old>'s key of "nabv1 moved" || old ||
  mac. "gone" when <old> holds a pending key and the tag is that key's
  (the key is dropped), "kept" otherwise. No poll is counted. The Terrier
  also wants the row unowned; this warren has no owners.

What the bridge asks for itself (v1-esp32/main/upd.c, REBORN.md 6;
v1-bridge-update-proof.sh), inside the PSK port, once its key is confirmed:
  GET /vl/v1/fw?sn=<mac>&bo=<version>[&bf=<version>.<why>][&pb=<board>][&ph=<version>][&pf=<version>.<why>]
      the order set by /_proof/order: "update <version> <bytes>" (withdrawn
      when bf= names that version), "pic <version> <bytes>" (while the
      bridge says it holds a PIC key and not that image yet; withdrawn on
      pf=), "restart" (once), "none"
  GET /vl/v1/fw?sn=<mac>&bi=<version>          the bridge's file /_proof/order named
  GET /vl/v1/fw?sn=<mac>&pi=<version>&pb=<board>   the PIC's
  any other /vl/v1/fw (the PIC's own request, forwarded): 404, counted
      (seen.fw_forwarded): a bridge that holds the PIC's key answers it itself
/_proof/order?m=&do=none|restart|update|pic&v=<version>&file=<path>[&cut=1]

Stricter than the Terrier in one thing: psk_ke is not allowed here (the
Terrier allows it for Naboot 1.2.1.7 and older), so a handshake that
succeeds used psk_dhe_ke.

The proof's own, on the plain port: /_proof/confirm?m=, /_proof/reject?m=
(the owner's answer on the rabbit's page), /_proof/state, and
/_proof/mode?kx=
  on         the exchange above
  tamper     one bit of the rabbit's ciphertext changed on its way here, as
             a party in the middle would
  v2only     &v=3 answered as a warren that speaks v2 would: the ML-KEM
             key and no commitment (the downgrade a party in the middle
             would try, to grind the colours as v2 lets them)
  badreveal  the answer reveals a nonce that is not the committed one
  off        a server without kx.jsp

X25519, ML-KEM-768 and HKDF are OpenSSL's, through `cryptography` -- not
the bridge's TweetNaCl, mlkem-native and Mbed TLS -- so agreement means
something. With --terrier they are the Terrier's own kx.py and mlkem.py,
from a checkout of its repository.
"""
import argparse
import hashlib
import hmac
import json
import os
import socket
import ssl
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

NAMES = ["red", "green", "blue", "yellow", "cyan", "magenta", "white", "orange"]
HW = "v1reborn"
HELD = bytes([0x7F, 0x03, 0, 0, 1, 10, 0xFF, 0x0A])          # the poll interval, nothing else
ANSWER = bytes([0x7F, 0x03, 0, 0, 1, 1, 0x11, 0, 0, 2, 3, 12, 0xFF, 0x0A])   # and the ears' places


class OpenSSL:
    """The exchange with OpenSSL's primitives."""
    name = "OpenSSL (cryptography)"

    def __init__(self):
        from cryptography.hazmat.primitives import hashes, serialization
        from cryptography.hazmat.primitives.asymmetric import mlkem
        from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
        from cryptography.hazmat.primitives.kdf.hkdf import HKDF
        self.h, self.ser, self.mlkem = hashes, serialization, mlkem
        self.priv, self.pub, self.hkdf = X25519PrivateKey, X25519PublicKey, HKDF

    def offer(self, rabbit_pub: bytes):
        """(what finish needs, warren pub, ML-KEM key, commitment)."""
        w = self.priv.generate()
        wpub = w.public_key().public_bytes(self.ser.Encoding.Raw, self.ser.PublicFormat.Raw)
        shared = w.exchange(self.pub.from_public_bytes(rabbit_pub))
        dk = self.mlkem.MLKEM768PrivateKey.generate()
        ek = dk.public_key().public_bytes_raw()
        nw = os.urandom(32)
        return (shared, rabbit_pub, wpub, dk, ek, nw), wpub, ek, hashlib.sha256(b"nabkx3 commit" + nw).digest()

    def finish(self, kept, ct: bytes, nr: bytes):
        """(key, colours, our nonce)."""
        shared, rabbit_pub, wpub, dk, ek, nw = kept
        ss = dk.decapsulate(ct)
        info = (b"nabkx3" + rabbit_pub + wpub + hashlib.sha256(ek).digest() + hashlib.sha256(ct).digest()
                + nr + nw)
        okm = self.hkdf(self.h.SHA256(), 36, b"nabaztag adoption v3", info).derive(shared + ss)
        bits = (okm[32] << 8) | okm[33]
        return okm[:32], [(bits >> (3 * (4 - i))) & 7 for i in range(5)], nw

    def tls_psk(self, key: bytes) -> bytes:
        return self.hkdf(self.h.SHA256(), 32, b"nabaztag tls v1", b"nabtls psk").derive(key)


class Terrier:
    """The exchange with the Terrier's own modules."""

    def __init__(self, checkout: str):
        sys.path.insert(0, checkout)
        from terrier import kx, mlkem
        self.kx, self.mlkem = kx, mlkem
        self.name = "the Terrier's kx.py and mlkem.py"

    def offer(self, rabbit_pub: bytes):
        priv, wpub = self.kx.keypair()
        ek, dk = self.mlkem.keygen()
        nw = os.urandom(self.kx.NONCE_LEN)
        return (priv, rabbit_pub, wpub, dk, ek, nw), wpub, ek, self.kx.commitment(nw)

    def finish(self, kept, ct: bytes, nr: bytes):
        priv, rabbit_pub, wpub, dk, ek, nw = kept
        key, colors = self.kx.derive_commit(priv, rabbit_pub, rabbit_pub, wpub, self.mlkem.decaps(dk, ct),
                                            ek, ct, nr, nw)
        return key, colors, nw

    def tls_psk(self, key: bytes) -> bytes:
        return self.kx.tls_psk(key)


def say(*a):
    print(*a, flush=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("http_port", type=int)
    ap.add_argument("psk_port", type=int)
    ap.add_argument("--terrier", help="a checkout of the Terrier: its kx.py and mlkem.py do the exchange")
    a = ap.parse_args()
    crypto = Terrier(a.terrier) if a.terrier else OpenSSL()
    lock = threading.Lock()
    keys = {}        # mac -> {"key", "colors", "state", "hw"}
    offers = {}      # mac -> (what finish needs, hw): an exchange waiting for its ciphertext
    mode = {"kx": "on"}
    seen = {"kx": 0, "kx_409": 0, "kx_ct": 0, "plain_polls": 0, "plain_refused": 0, "tls": 0, "tls_refused": 0,
            "held": 0, "answered": 0, "sounds": 0, "state": 0, "bv": "", "moved": 0, "gone": 0,
            "bo": [], "bf": [], "bi": [], "pb": [], "ph": [], "pf": [], "pi": [], "fw_forwarded": 0, "orders": []}
    order = {}       # mac -> {"do", "v", "file", "cut"}: what /_proof/order set

    def bridge(q, mac):
        """(code, body, cut): one of the bridge's own requests."""
        one = lambda k: (q.get(k) or [""])[0]
        with lock:
            o = order.get(mac) or {"do": "none"}
            for what, kind in (("bi", "update"), ("pi", "pic")):
                if what in q:
                    seen[what].append(one(what))
                    if o["do"] != kind or o["v"] != one(what):
                        return 404, b"no such image offered", False
                    body = open(o["file"], "rb").read()
                    say(f"tls: {mac} fetches the {'bridge' if what == 'bi' else 'PIC'} image {o['v']}, {len(body)} B"
                        + (", cut half way" if o.get("cut") else ""))
                    return 200, body, bool(o.get("cut"))
            seen["bo"].append(one("bo"))
            for k in ("pb", "ph", "pf"):
                seen[k].append(one(k))
            for k, kind in (("bf", "update"), ("pf", "pic")):
                if one(k):
                    if k == "bf":
                        seen["bf"].append(one("bf"))
                    if o["do"] == kind and one(k).rsplit(".", 1)[0] == o["v"]:
                        say(f"tls: {mac} says {kind} {o['v']} failed ({one(k)}): withdrawn")
                        order[mac] = o = {"do": "none"}
            if o["do"] == "update" and o["v"] != one("bo"):
                ans = f"update {o['v']} {os.path.getsize(o['file'])}"
            elif o["do"] == "pic" and one("pb") and one("ph") != o["v"]:
                ans = f"pic {o['v']} {os.path.getsize(o['file'])}"
            elif o["do"] == "restart":
                order[mac] = {"do": "none"}
                ans = "restart"
            else:
                if o["do"] == "update":
                    order[mac] = {"do": "none"}     # it runs: done
                ans = "none"
            seen["orders"].append(ans.split(" ")[0])
        say(f"tls: {mac} (bridge {one('bo')}) asks what is wanted of it: {ans[:24]}")
        return 200, ans.encode(), False

    def mac_of(q):
        for k in ("m", "sn"):
            v = (q.get(k) or [""])[0].lower()
            if len(v) == 12 and all(c in "0123456789abcdef" for c in v):
                return v
        return None

    def sound(n: int) -> bytes:
        return bytes((i * 7 + (i >> 8)) & 0xFF for i in range(n))

    class Plain(BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def send(self, code, body, ctype="text/plain"):
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            u = urlparse(self.path)
            q = parse_qs(u.query)
            mac = mac_of(q)
            if u.path.startswith("/_proof/"):
                return self.proof(u.path[8:], q, mac)
            if u.path.endswith("/kx.jsp"):
                return self.kx(q, mac)
            if u.path.endswith("/p3.jsp"):
                with lock:
                    seen["plain_polls"] += 1
                    has = mac in keys and keys[mac]["state"] in ("pending", "confirmed")
                    if has:
                        seen["plain_refused"] += 1
                if has:
                    say(f"plain: poll for {mac}, which has a key -- refused")
                    return self.send(403, b"this rabbit has an adoption key: its TLS port only")
                say(f"plain: poll for {mac} (no key), answered")
                return self.send(200, ANSWER, "text/html;charset=ISO-8859-1")
            self.send(404, b"no such endpoint")

        def kx(self, q, mac):
            if mode["kx"] == "off":
                say("kx: asked, and this server has no kx.jsp: 404")
                return self.send(404, b"no such endpoint")
            p = (q.get("p") or [""])[0].lower()
            hw = (q.get("hw") or [""])[0]
            v = (q.get("v") or ["1"])[0]
            if mac is None or len(p) != 64 or any(c not in "0123456789abcdef" for c in p):
                return self.send(400, b"kx.jsp wants m=<mac> and p=<64 hex digits>")
            with lock:
                seen["kx"] += 1
                row = keys.get(mac)
                if row is not None and row["state"] in ("confirmed", "pending"):
                    seen["kx_409"] += 1
                    say(f"kx: {mac} already has a {row['state']} key; refused (409)")
                    return self.send(409, f"this rabbit already has a {row['state']} key".encode())
            if v != "3":
                # The Terrier still speaks v1 and v2 to the rabbits that do; the
                # bridge never asks for them, and this warren has no other rabbit.
                say(f"kx: {mac} asked for adoption v{v}: this proof's bridge asks for v3 only")
                return self.send(400, b"adoption v3 only")
            kept, wpub, ek, commit = crypto.offer(bytes.fromhex(p))
            with lock:
                offers[mac] = (kept, hw)
            if mode["kx"] == "v2only":
                say(f"kx: {mac} hw={hw} asked for v3, answered as v2: the ML-KEM key, no commitment")
                return self.send(200, wpub.hex().encode() + ek, "application/octet-stream")
            say(f"kx: {mac} hw={hw} asked for adoption v3; ML-KEM-768 key and commitment sent")
            self.send(200, wpub.hex().encode() + ek + commit, "application/octet-stream")

        def do_POST(self):
            u = urlparse(self.path)
            q = parse_qs(u.query)
            mac = mac_of(q)
            n = int(self.headers.get("Content-Length") or 0)
            body = self.rfile.read(n) if 0 < n <= 4096 else b""
            if not u.path.endswith("/kx.jsp") or mac is None or q.get("c") != ["3"] or len(body) != 1088 + 32:
                return self.send(400, b"kx.jsp wants m=<mac>&c=3 and the ciphertext with a 32-byte nonce")
            with lock:
                seen["kx_ct"] += 1
                entry = offers.pop(mac, None)
                row = keys.get(mac)
                taken = row is not None and row["state"] in ("confirmed", "pending")
            if entry is None or taken:
                say(f"kx: {mac} sent a ciphertext no exchange was waiting for (409)")
                return self.send(409, b"no exchange waiting for this ciphertext")
            ct, nr = body[:1088], body[1088:]
            if mode["kx"] == "tamper":
                ct = bytes([ct[0] ^ 1]) + ct[1:]
                say("kx: one bit of the ciphertext changed on its way from the rabbit")
            key, colors, nw = crypto.finish(entry[0], ct, nr)
            with lock:
                keys[mac] = {"key": key, "colors": colors, "state": "pending", "hw": entry[1]}
            say(f"kx: {mac} hw={entry[1]} agreed a hybrid X25519+ML-KEM-768 key (adoption v3, committed), colours "
                + "".join(str(c) for c in colors) + " (" + " ".join(NAMES[c] for c in colors) + "), pending")
            if mode["kx"] == "badreveal":
                nw = os.urandom(32)
                say("kx: revealing a nonce that is not the committed one")
            self.send(200, b"ok" + nw)

        def proof(self, what, q, mac):
            with lock:
                if what in ("confirm", "reject") and mac in keys:
                    keys[mac]["state"] = "confirmed" if what == "confirm" else "rejected"
                    say(f"owner: {mac} {keys[mac]['state']}")
                elif what == "mode":
                    mode["kx"] = (q.get("kx") or ["on"])[0]
                    say(f"mode: kx {mode['kx']}")
                elif what == "order" and mac:
                    order[mac] = {"do": (q.get("do") or ["none"])[0], "v": (q.get("v") or [""])[0],
                                  "file": (q.get("file") or [""])[0], "cut": q.get("cut") == ["1"]}
                    say(f"owner: {mac} order {order[mac]}")
                elif what == "forget":
                    keys.clear()
                    offers.clear()
                    order.clear()
                    say("every key forgotten")
                body = {"seen": dict(seen), "backend": crypto.name, "order": dict(order), "keys": {
                    m: {"colors": "".join(str(c) for c in r["colors"]), "state": r["state"], "hw": r["hw"],
                        "fp": hashlib.sha256(b"proof" + r["key"]).hexdigest()[:16]} for m, r in keys.items()}}
            self.send(200, json.dumps(body).encode(), "application/json")

    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_3
    ctx.num_tickets = 0
    proved = threading.local()

    def psk(identity):
        mac = (identity or "").lower()
        proved.mac = mac
        with lock:
            row = keys.get(mac)
            if row is None or row["state"] not in ("confirmed", "pending"):
                say(f"tls: PSK identity {identity!r} has no key, refused")
                return b""
            return crypto.tls_psk(row["key"])

    ctx.set_psk_server_callback(psk)

    def session(conn, addr):
        proved.mac = None
        conn.settimeout(15)
        try:
            tls = ctx.wrap_socket(conn, server_side=True)
        except (ssl.SSLError, OSError) as e:
            with lock:
                seen["tls_refused"] += 1
            say(f"tls: handshake failed: {e}")
            conn.close()
            return
        mac = proved.mac
        with lock:
            seen["tls"] += 1
            state = keys[mac]["state"]
            hw = keys[mac]["hw"]
        say(f"tls: {tls.version()} {tls.cipher()[0]}, PSK identity {mac}, key {state}")
        try:
            head = b""
            while b"\r\n\r\n" not in head and len(head) < 8192:
                chunk = tls.recv(4096)
                if not chunk:
                    break
                head += chunk
            line = head.split(b"\r\n", 1)[0].decode("latin-1")
            parts = line.split(" ")
            u = urlparse(parts[1] if len(parts) > 1 else "")
            q = parse_qs(u.query)
            code, body, cut = 404, b"not over TLS", False
            if parts[0] != "GET" or hw != HW:
                pass
            elif mac_of(q) != mac:
                code, body = 403, b"not the rabbit this session proved"
                say(f"tls: {mac} asked for {mac_of(q)} -- refused")
            elif u.path.endswith("/kx.jsp") and q.get("s") == ["1"]:
                code, body = 200, state.encode()
                with lock:
                    seen["state"] += 1
                    seen["bv"] = (q.get("bv") or [""])[0]
                say(f"tls: {mac} asks its key's state (bridge {seen['bv']}): {state}")
            elif u.path.endswith("/p3.jsp") and "was" in q:
                was, wt = (q.get("was") or [""])[0].lower(), (q.get("wt") or [""])[0].lower()
                with lock:
                    old = keys.get(was)
                    good = False
                    if old is not None and old["state"] == "pending" and was != mac and len(was) == 12:
                        want = hmac.new(old["key"], b"nabv1 moved" + bytes.fromhex(was) + bytes.fromhex(mac),
                                        hashlib.sha256).hexdigest()
                        good = hmac.compare_digest(want, wt)
                    if good:
                        del keys[was]
                    seen["moved"] += 1
                    seen["gone"] += good
                code, body = 200, b"gone" if good else b"kept"
                say(f"tls: {mac} says it was {was}: {line}")
                say(f"tls: {'its pending key there is dropped' if good else 'nothing dropped'}")
            elif u.path.endswith("/p3.jsp"):
                code, body = 200, HELD if state == "pending" else ANSWER
                with lock:
                    seen["held" if state == "pending" else "answered"] += 1
                say(f"tls: poll of {mac}: {line}")
                say(f"tls: {'held (key not confirmed yet)' if state == 'pending' else 'answered'}, "
                    f"{len(body)} B, sha256 {hashlib.sha256(body).hexdigest()[:16]}")
            elif u.path.endswith("/v1/fw") and (set(q) & {"bo", "bi", "pi"}):
                # the bridge's own: nothing while the key waits for its owner
                if state == "confirmed":
                    code, body, cut = bridge(q, mac)
                else:
                    code, body = 403, b"held: the key is not confirmed"
            elif u.path.endswith("/v1/fw"):
                with lock:
                    seen["fw_forwarded"] += 1
                say(f"tls: {mac}: the PIC's own request for its image came through")
                code, body = 404, b"no firmware for this rabbit"
            elif u.path.endswith("/v1/snd") and state == "confirmed":
                body = sound(int((q.get("n") or ["12000"])[0]))
                code, cut = 200, q.get("cut") == ["1"]
                with lock:
                    seen["sounds"] += 1
                say(f"tls: sound for {mac}, {len(body)} B, sha256 {hashlib.sha256(body).hexdigest()[:16]}"
                    + (", cut half way" if cut else ""))
            elif u.path.endswith("/v1/snd"):
                code, body = 403, b"held: the key is not confirmed"
            out = (f"HTTP/1.0 {code} OK\r\nContent-Type: application/octet-stream\r\n"
                   f"Content-Length: {len(body)}\r\n\r\n").encode() + body
            if cut:
                # the connection cut with no close_notify, as somebody on the path would
                tls.sendall(out[:len(out) // 2])
                socket.close(tls.detach())
                return
            for i in range(0, len(out), 1024):          # the Terrier's TLS_RECORD_BYTES
                tls.sendall(out[i:i + 1024])
            try:
                tls.unwrap()                            # close_notify: this is the end, not a cut
            except (ssl.SSLError, OSError):
                pass
        except (ssl.SSLError, OSError) as e:
            say(f"tls: session broke: {e}")
        finally:
            try:
                tls.close()
            except OSError:
                pass

    def serve_tls():
        s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        s.bind(("127.0.0.1", a.psk_port))
        s.listen(16)
        while True:
            conn, addr = s.accept()
            threading.Thread(target=session, args=(conn, addr), daemon=True).start()

    threading.Thread(target=serve_tls, daemon=True).start()
    say(f"v1_reborn_warren: plain 127.0.0.1:{a.http_port}, TLS 1.3 PSK 127.0.0.1:{a.psk_port}, {crypto.name}")
    ThreadingHTTPServer(("127.0.0.1", a.http_port), Plain).serve_forever()


if __name__ == "__main__":
    sys.exit(main())
