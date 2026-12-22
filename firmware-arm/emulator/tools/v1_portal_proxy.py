#!/usr/bin/env python3
"""The HTTP proxy of v1-bridge-portal-proof.sh: it does what a house's proxy
does (an absolute-URI request forwarded, a CONNECT tunnel relayed) and
writes down everything it is asked, one line a request, so that the proof
can say what went through it and what never did.

    python3 v1_portal_proxy.py PORT LOG

QEMU's name for the machine it runs on, 10.0.2.2, is this machine's
loopback here.
"""
import socket
import sys
import threading
from urllib.parse import urlsplit

PORT, LOG = int(sys.argv[1]), sys.argv[2]
lock = threading.Lock()


def say(line: str):
    with lock, open(LOG, "a") as f:
        f.write(line + "\n")


def there(host: str) -> str:
    return "127.0.0.1" if host == "10.0.2.2" else host


def relay(a: socket.socket, b: socket.socket, note=None):
    try:
        first = True
        while True:
            d = a.recv(4096)
            if not d:
                break
            if first and note:
                note(d)
            first = False
            b.sendall(d)
    except OSError:
        pass
    for s in (a, b):
        try:
            s.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass


def serve(c: socket.socket):
    c.settimeout(20)
    head = b""
    try:
        while b"\r\n\r\n" not in head and len(head) < 8192:
            d = c.recv(1)
            if not d:
                return
            head += d
        line, _, rest = head.partition(b"\r\n")
        method, target, _version = line.decode("latin-1").split(" ", 2)
        say(f"request: {method} {target}")
        if method == "CONNECT":
            host, _, port = target.rpartition(":")
            up = socket.create_connection((there(host), int(port)), timeout=10)
            c.sendall(b"HTTP/1.1 200 Connection established\r\n\r\n")
            threading.Thread(target=relay, args=(up, c), daemon=True).start()
            relay(c, up, lambda d: say(f"tunnel: {len(d)} B, first {d[:3].hex()}"
                                       + (", names " + host if host.encode() in d else "")))
            return
        u = urlsplit(target)
        if u.scheme != "http" or not u.hostname:
            say("refused: not an absolute http:// request")
            c.sendall(b"HTTP/1.0 400 Bad Request\r\n\r\n")
            return
        up = socket.create_connection((there(u.hostname), u.port or 80), timeout=10)
        path = u.path + ("?" + u.query if u.query else "")
        up.sendall(f"{method} {path} HTTP/1.0\r\n".encode() + rest)
        relay(up, c)
    except (OSError, ValueError) as e:
        say(f"error: {e}")
    finally:
        c.close()


def main():
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("127.0.0.1", PORT))
    s.listen(8)
    open(LOG, "a").close()
    print(f"v1_portal_proxy: on {PORT}", flush=True)
    while True:
        c, _ = s.accept()
        threading.Thread(target=serve, args=(c,), daemon=True).start()


if __name__ == "__main__":
    main()
