"""A warren that answers the adoption exchange, for whole-rabbit tests.

  python3 tools/kx_warren.py --port 8080 --bytecode <runtime.hybrid> [--no-kx]

/vl/kx.jsp?m=<mac>&p=<64 hex>  answers with its own public key in hex and
                               prints the key and the five colours it
                               expects the belly to show
/vl/bc.jsp                      serves --bytecode, wrapped amber...Mind
--no-kx                         a warren that predates kx.jsp: 404
--state FILE                    keep the agreed keys between runs (JSON)
--hmac none|good|bad            append no HMAC trailer (owner has not
                                confirmed), the right one, or a wrong one
--pq on|off|badkey|refuse       adoption v2 (adoption_pq): to &v=2 answer
                                64 hex digits and an ML-KEM-768 key, take the
                                ciphertext on POST kx.jsp?c=1 and say "ok";
                                off answers as a warren before v2, badkey
                                sends a key FIPS 203 7.2 refuses, refuse
                                answers the ciphertext with "no"
--pq commit|badreveal|v2only    adoption v3 (kx_commit): to &v=3 answer the
                                v2 key followed by SHA-256("nabkx3 commit"
                                || Nw), take ct || Nr on POST c=3 and say
                                "ok" || Nw; badreveal reveals another nonce,
                                v2only answers &v=3 as a v2 warren would (the
                                downgrade a party in the middle would try)

X25519, ML-KEM-768 and HKDF are OpenSSL's, through `cryptography` -- not
the rabbit's TweetNaCl or mlkem-native, and not the Terrier's kx.py -- so
agreement means something.
"""
import argparse
import hashlib
import hmac
import json
import os
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer
from urllib.parse import parse_qs, urlparse

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import mlkem
from cryptography.hazmat.primitives.asymmetric.x25519 import (X25519PrivateKey,
                                                              X25519PublicKey)
from cryptography.hazmat.primitives.kdf.hkdf import HKDF

NAMES = ["red", "green", "blue", "yellow", "cyan", "magenta", "white", "orange"]
RGB = ["ff0000", "00ff00", "0000ff", "ffff00", "00ffff", "ff00ff", "ffffff", "ff8000"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--bytecode", required=True)
    ap.add_argument("--no-kx", action="store_true")
    ap.add_argument("--state")
    ap.add_argument("--hmac", choices=("none", "good", "bad"), default="none")
    ap.add_argument("--pq", choices=("on", "off", "badkey", "refuse", "commit", "badreveal", "v2only"), default="on")
    a = ap.parse_args()
    keys = json.load(open(a.state)) if a.state and os.path.exists(a.state) else {}
    runtime = open(a.bytecode, "rb").read()
    if not runtime.startswith(b"amber"):
        runtime = b"amber" + b"%08x" % len(runtime) + runtime + b"Mind"

    pending = {}     # mac -> what the ciphertext will need, adoption v2

    def colours(mac, okm):
        bits = (okm[32] << 8) | okm[33]
        cols = [(bits >> (3 * (4 - i))) & 7 for i in range(5)]
        print("kx: expected colours " + " ".join(f"#{RGB[c]}" for c in cols)
              + "  (" + " ".join(NAMES[c] for c in cols) + ")", flush=True)
        print(f"kx: key {okm[:4].hex()}..", flush=True)
        keys[mac] = okm[:32].hex()
        if a.state:
            json.dump(keys, open(a.state, "w"))

    class H(BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def send(self, code, body):
            self.send_response(code)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            u = urlparse(self.path)
            q = parse_qs(u.query)
            if u.path.endswith("/kx.jsp"):
                if a.no_kx:
                    print("kx.jsp asked, answering 404", flush=True)
                    return self.send(404, b"not found")
                rpub = bytes.fromhex(q["p"][0])
                w = X25519PrivateKey.generate()
                wpub = w.public_key().public_bytes(serialization.Encoding.Raw,
                                                   serialization.PublicFormat.Raw)
                shared = w.exchange(X25519PublicKey.from_public_bytes(rpub))
                mac = q.get("m", ["?"])[0]
                print(f"kx: rabbit {mac} pub {rpub.hex()[:16]}.. v={q.get('v', ['1'])[0]}", flush=True)
                v = q.get("v", ["1"])[0]
                if v == "3" and a.pq in ("commit", "badreveal"):
                    dk = mlkem.MLKEM768PrivateKey.generate()
                    ek = dk.public_key().public_bytes_raw()
                    nw = os.urandom(32)
                    pending[mac] = (shared, rpub, wpub, dk, ek, nw)
                    print(f"kx: adoption v3, ML-KEM key and commitment sent ({a.pq})", flush=True)
                    return self.send(200, wpub.hex().encode() + ek
                                     + hashlib.sha256(b"nabkx3 commit" + nw).digest())
                if v in ("2", "3") and a.pq != "off":
                    dk = mlkem.MLKEM768PrivateKey.generate()
                    ek = dk.public_key().public_bytes_raw()
                    if a.pq == "badkey":
                        ek = b"\xff\xff" + ek[2:]          # first coefficient 4095 >= q
                    pending[mac] = (shared, rpub, wpub, dk, ek, None)
                    print(f"kx: ML-KEM key sent ({a.pq}), waiting for the ciphertext", flush=True)
                    return self.send(200, wpub.hex().encode() + ek)
                okm = HKDF(hashes.SHA256(), 36, b"nabaztag adoption v1",
                           b"nabkx" + rpub + wpub).derive(shared)
                colours(mac, okm)
                return self.send(200, wpub.hex().encode())
            if u.path.endswith("/bc.jsp"):
                mac = q.get("m", ["?"])[0]
                body = runtime
                if a.hmac != "none" and mac in keys:
                    n = int(runtime[5:13], 16)
                    tag = hmac.new(bytes.fromhex(keys[mac]), runtime[13:13 + n],
                                   hashlib.sha256).digest()
                    if a.hmac == "bad":
                        tag = bytes([tag[0] ^ 1]) + tag[1:]
                    body = runtime + b"Hmac" + tag.hex().encode()
                print(f"bc.jsp asked, HMAC {a.hmac if mac in keys else 'none (no key)'}"
                      f", v={q.get('v', ['-'])[0]}, r={q.get('r', ['-'])[0]}, z={q.get('z', ['-'])[0]}", flush=True)
                return self.send(200, body)
            self.send(404, b"")

        def do_POST(self):
            u = urlparse(self.path)
            q = parse_qs(u.query)
            mac = q.get("m", ["?"])[0]
            ct = self.rfile.read(int(self.headers.get("Content-Length") or 0))
            if (not u.path.endswith("/kx.jsp") or q.get("c") not in (["1"], ["3"])
                    or mac not in pending or (q.get("c") == ["3"]) != (pending[mac][5] is not None)):
                print(f"kx: unexpected POST {u.path} c={q.get('c')} for {mac}", flush=True)
                return self.send(400, b"no")
            shared, rpub, wpub, dk, ek, nw = pending.pop(mac)
            if nw is not None:
                print(f"kx: ciphertext and nonce from {mac}, {len(ct)} bytes", flush=True)
                if len(ct) != 1120:
                    return self.send(200, b"no")
                ct, nr = ct[:1088], ct[1088:]
                ss = dk.decapsulate(ct)
                info = (b"nabkx3" + rpub + wpub + hashlib.sha256(ek).digest()
                        + hashlib.sha256(ct).digest() + nr + nw)
                okm = HKDF(hashes.SHA256(), 36, b"nabaztag adoption v3", info).derive(shared + ss)
                if a.pq == "badreveal":
                    print("kx: revealing a nonce that is not the committed one", flush=True)
                    return self.send(200, b"ok" + os.urandom(32))
                print("kx: hybrid X25519 + ML-KEM-768, adoption v3 (commit-then-reveal)", flush=True)
                colours(mac, okm)
                return self.send(200, b"ok" + nw)
            print(f"kx: ciphertext from {mac}, {len(ct)} bytes", flush=True)
            if a.pq == "refuse" or len(ct) != 1088:
                return self.send(200, b"no")
            ss = dk.decapsulate(ct)
            info = (b"nabkx2" + rpub + wpub + hashlib.sha256(ek).digest()
                    + hashlib.sha256(ct).digest())
            okm = HKDF(hashes.SHA256(), 36, b"nabaztag adoption v2", info).derive(shared + ss)
            print("kx: hybrid X25519 + ML-KEM-768", flush=True)
            colours(mac, okm)
            return self.send(200, b"ok")

    print(f"kx_warren on 127.0.0.1:{a.port}", flush=True)
    HTTPServer(("127.0.0.1", a.port), H).serve_forever()


if __name__ == "__main__":
    sys.exit(main())
