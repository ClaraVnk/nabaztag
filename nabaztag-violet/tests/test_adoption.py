"""The adoption key and TLS on the add-on, against the firmware's vectors and
a real TLS 1.3 PSK client.

    cd nabaztag-violet && python3 -m unittest discover -s tests -v

Python 3.13 or later (the TLS tests use the PSK callbacks).
"""
import base64
import hashlib
import hmac
import json
import os
import socket
import ssl
import sys
import tempfile
import threading
import time
import unittest
import urllib.request
from http.server import ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))

TMP = tempfile.mkdtemp(prefix="nabaztag-violet-test-")
# The policies as the runtime carries them, each once (bytecode/patch_*.py).
BODY = (b"\x00" * 40 + b"xmpp-tls:0" + b"xmpp-rfid:0" + b"xmpp-res:0" + b"xmpp-rsc:0"
        + b"xmpp-mic:0" + b"xmpp-ota:0" + b"xmpp-live:0" + b"\x01" * 40)
TLS_RUNTIME = b"amber" + b"%08x" % len(BODY) + BODY + b"Mind"
HYBRID = b"amber" + b"%08x" % 4 + b"oldz" + b"Mind"
HTTPS_BODY = BODY + b"xmpp-https:0" + b"xmpp-otahttps:0" + b"xmpp-btn:0"
HTTPS_RUNTIME = b"amber" + b"%08x" % len(HTTPS_BODY) + HTTPS_BODY + b"Mind"
for name, data in (("bootcode.tls", TLS_RUNTIME), ("bootcode.hybrid", HYBRID),
                   ("bootcode.https", HTTPS_RUNTIME)):
    with open(os.path.join(TMP, name), "wb") as fh:
        fh.write(data)
os.environ.update({
    "ADOPTION_KEYS_FILE": os.path.join(TMP, "keys.json"),
    "BOOTCODE_FILE": os.path.join(TMP, "bootcode.hybrid"),
    "BOOTCODE_TLS_FILE": os.path.join(TMP, "bootcode.tls"),
    "BOOTCODE_HTTPS_FILE": os.path.join(TMP, "bootcode.https"),
    "SERVER_ADDRESS": "127.0.0.1",
    # Whichever test module imports the server first decides these.
    "API_TOKEN_FILE": os.path.join(TMP, "api_token"),
    "STATE_FILE": os.path.join(TMP, "state.json"),
    "MODELS_DIR": os.path.join(TMP, "models"),
})

import adoption  # noqa: E402
import server    # noqa: E402

# The firmware's tests/vectors_kx.h, the same three Le Terrier is held to.
EXCHANGES = [
    {'rpriv': '000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f', 'wpriv': 'c8cbced1d4d7dadde0e3e6e9eceff2f5f8fbfe0104070a0d101316191c1f2225', 'rpub': '8f40c5adb68f25624ae5b214ea767a6ec94d829d3d7b5e1ad1ba6f3e2138285f', 'wpub': 'eebeea3c07a2a7f60ec9a6fa2b9c069a639a2a3976660561e6ae241099142843', 'key': '7f3fef6b1703e9d8f4acdcca634275d6b394745d22544fc459a97d3f7b61e42b', 'check': [7, 0, 2, 0, 3]},  # gitleaks:allow (test seeds)
    {'rpriv': '0708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20212223242526', 'wpriv': 'bdc0c3c6c9cccfd2d5d8dbdee1e4e7eaedf0f3f6f9fcff0205080b0e1114171a', 'rpub': '07b8c542487686a78301855fcb6d3f6a8a911cd7f1983a9b44dc9dcd22839d23', 'wpub': '7e2d43ac3b381f811c63c7ab4ec5a9367797e366c789d699da0c11312911bb6f', 'key': '9b92e4a3c7e607d1b3041deb7dd579b54cfc5631205e14023707b8f1092f6baa', 'check': [0, 5, 0, 7, 6]},  # gitleaks:allow (test seeds)
]
# RFC 7748 5.2.
RFC_K = bytes.fromhex("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4")  # gitleaks:allow
RFC_U = bytes.fromhex("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c")  # gitleaks:allow
RFC_OUT = bytes.fromhex("c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552")  # gitleaks:allow
# The firmware's nab_tls_psk of the key 0..31 (tests/vectors_tls).
PSK0 = bytes.fromhex("b1e76e75b9f83eff4cd47e6381fe2e853743292e5e76d064ed98fda4fcba6fbf")  # gitleaks:allow

MAC = "0019db00beef"


class Crypto(unittest.TestCase):
    def test_x25519_rfc7748(self):
        self.assertEqual(adoption.x25519(RFC_K, RFC_U), RFC_OUT)

    def test_both_ends_agree_with_the_rabbit(self):
        for v in EXCHANGES:
            r, w = bytes.fromhex(v["rpriv"]), bytes.fromhex(v["wpriv"])
            rpub, wpub = adoption.public_key(r), adoption.public_key(w)
            self.assertEqual((rpub.hex(), wpub.hex()), (v["rpub"], v["wpub"]))
            key, check = adoption.derive(w, rpub, rpub, wpub)
            self.assertEqual((key.hex(), check), (v["key"], v["check"]))

    def test_tls_psk_is_the_firmwares(self):
        self.assertEqual(adoption.tls_psk(bytes(range(32))), PSK0)

    def test_low_order_point_is_refused(self):
        with self.assertRaises(adoption.LowOrderPoint):
            adoption.derive(bytes.fromhex(EXCHANGES[0]["rpriv"]), bytes(32), bytes(32), bytes(32))


class Keys(unittest.TestCase):
    def setUp(self):
        self.path = os.path.join(tempfile.mkdtemp(), "k.json")
        self.store = adoption.KeyStore(self.path)

    def test_first_come_first_kept(self):
        self.assertTrue(self.store.offer(MAC, b"a" * 32, [1, 2, 3, 4, 5]))
        self.assertFalse(self.store.offer(MAC, b"b" * 32, [0] * 5))
        self.assertEqual(self.store.get(MAC)["key"], b"a" * 32)

    def test_a_yes_applies_to_the_key_shown(self):
        self.store.offer(MAC, b"a" * 32, [1, 2, 3, 4, 5])
        self.assertFalse(self.store.decide(MAC, True, adoption.fingerprint(b"b" * 32)))
        self.assertTrue(self.store.decide(MAC, True, adoption.fingerprint(b"a" * 32)))
        self.assertEqual(self.store.get(MAC)["state"], "confirmed")
        self.assertFalse(self.store.decide(MAC, False, adoption.fingerprint(b"a" * 32)))

    def test_a_rejected_key_makes_way_and_the_file_survives(self):
        self.store.offer(MAC, b"a" * 32, [1, 2, 3, 4, 5])
        self.store.decide(MAC, False, adoption.fingerprint(b"a" * 32))
        self.assertTrue(self.store.offer(MAC, b"c" * 32, [0] * 5))
        again = adoption.KeyStore(self.path)
        self.assertEqual(again.get(MAC)["key"], b"c" * 32)
        self.assertEqual(oct(os.stat(self.path).st_mode & 0o777), "0o600")

    def test_an_unreadable_file_is_not_replaced(self):
        with open(self.path, "w") as fh:
            fh.write("{not json")
        with self.assertRaises(RuntimeError):
            adoption.KeyStore(self.path)


class Seal(unittest.TestCase):
    def test_confirmed_requires_tls_under_the_hmac(self):
        key = bytes(range(32))
        out = adoption.seal(TLS_RUNTIME, {"state": "confirmed", "key": key})
        self.assertIn(b"xmpp-tls:1", out)
        self.assertNotIn(b"xmpp-tls:0", out)
        n = int(out[5:13], 16)
        tag = hmac.new(key, out[13:13 + n], hashlib.sha256).hexdigest().encode()
        self.assertTrue(out.endswith(b"Hmac" + tag))

    def test_confirmed_turns_the_session_policies_on_but_not_live(self):
        out = adoption.seal(TLS_RUNTIME, {"state": "confirmed", "key": bytes(32)})
        for p in ("rfid", "res", "rsc", "mic", "ota"):
            self.assertIn(b"xmpp-%s:1" % p.encode(), out)
        self.assertIn(b"xmpp-live:0", out)
        self.assertEqual(adoption.session_policies(TLS_RUNTIME),
                         {"rfid", "res", "rsc", "mic", "ota"})

    def test_https_only_for_naboot_1_2(self):
        row = {"state": "confirmed", "key": bytes(32)}
        self.assertNotIn("https", adoption.session_policies(HTTPS_RUNTIME, "1.0.0.3"))
        self.assertNotIn("https", adoption.session_policies(HTTPS_RUNTIME, None))
        self.assertIn("https", adoption.session_policies(HTTPS_RUNTIME, "1.2.0.1"))
        out = adoption.seal(HTTPS_RUNTIME, row, "1.2.0.1")
        self.assertIn(b"xmpp-https:1", out)
        # Left off here: no relay, updates down the session, push-to-talk.
        for p in (b"live", b"otahttps", b"btn"):
            self.assertIn(b"xmpp-%s:0" % p, out)
        self.assertIn(b"xmpp-https:0", adoption.seal(HTTPS_RUNTIME, row, "1.0.0.3"))

    def test_a_policy_carried_twice_is_left_alone(self):
        body = BODY + b"xmpp-res:0"
        blob = b"amber" + b"%08x" % len(body) + body + b"Mind"
        self.assertNotIn("res", adoption.session_policies(blob))
        self.assertEqual(adoption.seal(blob, {"state": "confirmed", "key": bytes(32)}).count(b"xmpp-res:0"), 2)

    def test_the_sim_image_is_what_the_signer_signs(self):
        sys.path.insert(0, os.path.join(HERE, "..", "..", "firmware-arm", "signing"))
        import simpayload
        payload = os.urandom(300)
        sig = os.urandom(64)
        sim = (b"-violet-" + b"%08x" % (2 * len(payload)) + payload.hex().encode() + b"-violet-"
               + b"-sig-" + sig.hex().encode() + b"-sig-")
        self.assertEqual(adoption.sim_image(sim), (simpayload.deobfuscate(payload), sig))
        with self.assertRaises(ValueError):
            adoption.sim_image(sim[:-5])

    def test_pending_or_none_changes_nothing(self):
        self.assertEqual(adoption.seal(TLS_RUNTIME, None), TLS_RUNTIME)
        self.assertEqual(adoption.seal(TLS_RUNTIME, {"state": "pending", "key": b"k" * 32}),
                         TLS_RUNTIME)


def _client_ctx(identity, psk):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    ctx.minimum_version = ssl.TLSVersion.TLSv1_3
    ctx.set_psk_client_callback(lambda hint: (identity, psk))
    return ctx


@unittest.skipIf(server.TLS_CTX is None, "this Python cannot do an external PSK")
class EndToEnd(unittest.TestCase):
    """The add-on's own listeners on ephemeral ports, a rabbit played by
    urllib and Python's TLS client."""

    @classmethod
    def setUpClass(cls):
        cls.http = ThreadingHTTPServer(("127.0.0.1", 0), server.BootHandler)
        threading.Thread(target=cls.http.serve_forever, daemon=True).start()
        cls.api = ThreadingHTTPServer(("127.0.0.1", 0), server.ApiHandler)
        threading.Thread(target=cls.api.serve_forever, daemon=True).start()
        cls.tls = socket.socket()
        cls.tls.bind(("127.0.0.1", 0))
        cls.tls.listen(8)

        def accept():
            while True:
                c, a = cls.tls.accept()
                threading.Thread(target=server._tls_client, args=(c, a), daemon=True).start()
        threading.Thread(target=accept, daemon=True).start()
        cls.tls_port = cls.tls.getsockname()[1]

    def setUp(self):
        for row in server.KEYS.listing():
            server.KEYS.forget(row["mac"])
        # Every exchange here comes from 127.0.0.1: not the limit under test.
        server._KX_SEEN.clear()

    def _get(self, path):
        with urllib.request.urlopen(f"http://127.0.0.1:{self.http.server_port}{path}") as r:
            return r.read()

    def _api(self, path, body=None, ctype="application/json"):
        req = urllib.request.Request(f"http://127.0.0.1:{self.api.server_port}{path}",
                                     data=None if body is None else json.dumps(body).encode(),
                                     headers={"Content-Type": ctype, "X-API-Token": server.API_TOKEN},
                                     method="POST" if body is not None else "GET")
        try:
            with urllib.request.urlopen(req) as r:
                return r.status, json.loads(r.read())
        except urllib.error.HTTPError as e:
            return e.code, json.loads(e.read())

    def _adopt(self):
        """kx.jsp as the rabbit runs it, then the owner says yes."""
        rpriv = bytes.fromhex(EXCHANGES[0]["rpriv"])
        rpub = adoption.public_key(rpriv)
        wpub = bytes.fromhex(self._get(f"/vl/kx.jsp?m=00:19:db:00:be:ef&p={rpub.hex()}").decode())
        key, colors = adoption.derive(rpriv, wpub, rpub, wpub)
        row = self._api("/api/adoption")[1]["keys"][0]
        self.assertEqual((row["state"], row["colors"]), ("pending", colors))
        code, _ = self._api("/api/adoption/confirm", {"mac": MAC, "fingerprint": row["fingerprint"]})
        self.assertEqual(code, 200)
        return key

    def test_a_stock_rabbit_gets_the_hybrid(self):
        self.assertEqual(self._get("/vl/bc.jsp?v=0.0.0.10&m=00:19:db:aa:bb:cc"), HYBRID)
        self.assertNotIn(b"xmpp_tls", self._get("/vl/locate.jsp?sn=0019dbaabbcc"))

    def test_kx_refuses_a_second_exchange(self):
        rpub = adoption.public_key(bytes.fromhex(EXCHANGES[0]["rpriv"]))
        self._get(f"/vl/kx.jsp?m={MAC}&p={rpub.hex()}")
        with self.assertRaises(urllib.error.HTTPError) as e:
            self._get(f"/vl/kx.jsp?m={MAC}&p={rpub.hex()}")
        self.assertEqual(e.exception.code, 409)

    def test_pending_gets_the_tls_runtime_unsigned_and_no_tls_port(self):
        rpub = adoption.public_key(bytes.fromhex(EXCHANGES[0]["rpriv"]))
        self._get(f"/vl/kx.jsp?m={MAC}&p={rpub.hex()}")
        self.assertEqual(self._get(f"/vl/bc.jsp?m={MAC}"), TLS_RUNTIME)
        self.assertNotIn(b"xmpp_tls", self._get(f"/vl/locate.jsp?sn={MAC}"))

    def test_confirm_needs_a_json_post_and_the_right_fingerprint(self):
        rpub = adoption.public_key(bytes.fromhex(EXCHANGES[0]["rpriv"]))
        self._get(f"/vl/kx.jsp?m={MAC}&p={rpub.hex()}")
        self.assertEqual(self._api("/api/adoption/confirm", {"mac": MAC, "fingerprint": "x"},
                                   ctype="text/plain")[0], 405)
        self.assertEqual(self._api("/api/adoption/confirm", {"mac": MAC, "fingerprint": "0" * 32})[0], 409)
        self.assertEqual(server.KEYS.get(MAC)["state"], "pending")

    def test_confirmed_rabbit_boots_and_talks_over_tls(self):
        key = self._adopt()
        sealed = self._get(f"/vl/bc.jsp?m={MAC}")
        self.assertIn(b"xmpp-tls:1", sealed)
        self.assertIn(f"xmpp_tls {server.XMPP_TLS_PORT}".encode(),
                      self._get(f"/vl/locate.jsp?sn={MAC}"))
        psk = adoption.tls_psk(key)

        # bc.jsp inside the TLS session, as the 1.0.0.2+ bootloader asks.
        with _client_ctx(MAC, psk).wrap_socket(socket.create_connection(("127.0.0.1", self.tls_port))) as s:
            self.assertEqual(s.version(), "TLSv1.3")
            s.sendall(f"GET /vl/bc.jsp?m=00:19:db:00:be:ef HTTP/1.0\r\n\r\n".encode())
            got = b""
            while True:
                b = s.recv(65536)
                if not b:
                    break
                got += b
        self.assertTrue(got.startswith(b"HTTP/1.0 200"))
        self.assertTrue(got.endswith(sealed))

        # XMPP inside the TLS session.
        with _client_ctx(MAC, psk).wrap_socket(socket.create_connection(("127.0.0.1", self.tls_port))) as s:
            s.sendall(b"<?xml version='1.0' encoding='UTF-8'?><stream:stream to='127.0.0.1' "
                      b"xmlns='jabber:client' xmlns:stream='http://etherx.jabber.org/streams' version='1.0'>")
            s.settimeout(5)
            self.assertIn(b"stream:features", s.recv(4096))

    def test_a_wrong_key_fails_the_handshake(self):
        self._adopt()
        with self.assertRaises((ssl.SSLError, ConnectionError)):
            with _client_ctx(MAC, b"\x00" * 32).wrap_socket(
                    socket.create_connection(("127.0.0.1", self.tls_port))) as s:
                s.recv(1)

    def test_bc_over_tls_for_another_mac_is_refused(self):
        key = self._adopt()
        with _client_ctx(MAC, adoption.tls_psk(key)).wrap_socket(
                socket.create_connection(("127.0.0.1", self.tls_port))) as s:
            s.sendall(b"GET /vl/bc.jsp?m=0019db112233 HTTP/1.0\r\n\r\n")
            self.assertIn(b" 403 ", s.recv(4096))

    def test_the_plain_port_refuses_a_confirmed_mac(self):
        self._adopt()
        a, b = socket.socketpair()
        sess = server.XmppSession(a, ("127.0.0.1", 1))
        resp = base64.b64encode(f'username="{MAC}",realm="x",nonce="y"'.encode()).decode()
        sess._handle_stanza(f"<response xmlns='urn:ietf:params:xml:ns:xmpp-sasl'>{resp}</response>")
        b.settimeout(2)
        self.assertIn(b"<failure", b.recv(4096))
        self.assertFalse(sess._alive)
        self.assertIsNone(sess.mac)

    def test_an_unknown_rabbit_on_the_plain_port_is_served_as_before(self):
        a, b = socket.socketpair()
        sess = server.XmppSession(a, ("127.0.0.1", 1))
        resp = base64.b64encode(b'username="0019dbaabbcc",realm="x"').decode()
        sess._handle_stanza(f"<response xmlns='urn:ietf:params:xml:ns:xmpp-sasl'>{resp}</response>")
        b.settimeout(2)
        self.assertIn(b"<success", b.recv(4096))
        self.assertEqual(sess.mac, "0019dbaabbcc")

    def test_keepalive_goes_out_while_the_rabbit_chatters(self):
        """The rabbit writes a blank every few seconds: the server's socket
        never times out, and the keepalive must not wait for it to."""
        a, b = socket.socketpair()
        sess = server.XmppSession(a, ("127.0.0.1", 1))
        sess._mac, sess.bound, sess.authed, sess.resource = MAC, True, True, "idle"
        sess.last_tx -= server.KEEPALIVE_S + 1
        threading.Thread(target=sess.run, daemon=True).start()
        b.sendall(b" ")
        b.settimeout(3)
        self.assertIn(b"id='ka-", b.recv(4096))
        sess.close()

    def test_naboot_1_2_gets_the_https_runtime(self):
        rpub = adoption.public_key(bytes.fromhex(EXCHANGES[0]["rpriv"]))
        self._get(f"/vl/kx.jsp?m={MAC}&p={rpub.hex()}")
        self.assertEqual(self._get(f"/vl/bc.jsp?v=1.2.0.1&m={MAC}"), HTTPS_RUNTIME)
        self.assertEqual(self._get(f"/vl/bc.jsp?v=1.0.0.3&m={MAC}"), TLS_RUNTIME)
        self._adopt_pending()
        self.assertIn(b"xmpp-https:1", self._get(f"/vl/bc.jsp?v=1.2.0.1&m={MAC}"))
        self.assertIn("https", server.KEYS.get(MAC)["served"])
        self.assertEqual(self._get("/vl/bc.jsp?v=1.2.0.1&m=00:19:db:aa:bb:cc"), HYBRID)

    def test_an_https_stream_goes_with_its_root(self):
        sess = server.XmppSession(socket.socketpair()[0], ("127.0.0.1", 1))
        sess.rides = lambda p: p == "https"
        real = server.https_for_rabbit
        server.https_for_rabbit = lambda url: ("https://cdn.example.com/a.mp3#x", b"ROOT")
        try:
            prog, roots = sess._https_direct("ST https://example.com/a.mp3\nMW")
            self.assertEqual(roots[0][1], b"ROOT")
            self.assertRegex(prog, r"^ST https://cdn\.example\.com/a\.mp3#r%d@\d{14}\nMW$" % roots[0][0])
            self.assertEqual(sess._https_direct("ST http://example.com/a.mp3"),
                             ("ST http://example.com/a.mp3", []))
            server.https_for_rabbit = lambda url: None
            self.assertEqual(sess._https_direct("ST https://example.com/a.mp3"), (None, []))
            sess.rides = lambda p: False
            self.assertEqual(sess._https_direct("ST https://example.com/a.mp3"),
                             ("ST https://example.com/a.mp3", []))
        finally:
            server.https_for_rabbit = real

    def test_bc_records_what_the_session_may_carry(self):
        rpub = adoption.public_key(bytes.fromhex(EXCHANGES[0]["rpriv"]))
        self._get(f"/vl/kx.jsp?m={MAC}&p={rpub.hex()}")
        self._get(f"/vl/bc.jsp?m={MAC}")
        self.assertEqual(server.KEYS.get(MAC)["served"], frozenset())
        self._adopt_pending()
        self._get(f"/vl/bc.jsp?m={MAC}")
        self.assertEqual(server.KEYS.get(MAC)["served"], {"rfid", "res", "rsc", "mic", "ota"})

    def _adopt_pending(self):
        row = self._api("/api/adoption")[1]["keys"][0]
        self._api("/api/adoption/confirm", {"mac": MAC, "fingerprint": row["fingerprint"]})

    def test_keepalive_is_a_whole_stanza(self):
        a, b = socket.socketpair()
        sess = server.XmppSession(a, ("127.0.0.1", 1))
        sess._mac = MAC
        sess.keepalive()
        b.settimeout(2)
        got = b.recv(4096)
        self.assertTrue(got.startswith(b"<iq ") and got.endswith(b"</iq>"))
        self.assertIn(b"getrunningstate", got)



class _Reader(threading.Thread):
    """Drains the rabbit's end while the session writes: a socket pair
    holds a few KB, and a resource does not fit."""

    def __init__(self, sock):
        super().__init__(daemon=True)
        self.sock, self.got = sock, b""
        self.start()

    def run(self):
        self.sock.settimeout(0.5)
        while True:
            try:
                b = self.sock.recv(65536)
            except (socket.timeout, OSError):
                return
            if not b:
                return
            self.got += b

    def result(self):
        self.join()
        return self.got


class InSession(unittest.TestCase):
    """What a confirmed rabbit's TLS session carries (the socket here is a
    plain pair: the framing is the same, TLS only wraps it)."""

    def setUp(self):
        for row in server.KEYS.listing():
            server.KEYS.forget(row["mac"])
        server.KEYS.offer(MAC, bytes(32), [0] * 5)
        server.KEYS.decide(MAC, True)
        server.KEYS.note_served(MAC, adoption.SESSION_POLICIES)
        self.a, self.b = socket.socketpair()
        self.sess = server.XmppSession(self.a, ("127.0.0.1", 1), tls_mac=MAC)
        self.sess.resource = "idle"
        self.sess._sound_at = 0     # no sound-ack timer in these tests

    def tearDown(self):
        self.a.close()
        self.b.close()

    def _sent_program(self, program):
        packets = []
        orig = server.message_packet
        server.message_packet = lambda p: (packets.append(p), orig(p))[1]
        reader = _Reader(self.b)
        try:
            self.sess.send_program(program)
        finally:
            server.message_packet = orig
        return packets[-1], reader.result()

    def test_a_sound_goes_down_the_session(self):
        data = os.urandom(9000)
        url = server.resource_url(server.store_resource(data))
        prog, wire = self._sent_program(f"ST {url}")
        self.assertRegex(prog, r"^ST res:\d+$")
        rid = prog.split(":")[1]
        head = f"<res xmlns='violet:nabaztag:res' id='{rid}' len='9000'/>".encode()
        self.assertTrue(wire.startswith(head + data))
        self.assertTrue(wire[len(head) + len(data):].startswith(b"<message"))

    def test_a_second_sound_waits_until_the_first_has_started(self):
        reader = _Reader(self.b)
        first = server.resource_url(server.store_resource(b"a" * 3000))
        second = server.resource_url(server.store_resource(b"b" * 3000))
        self.sess.send_program(f"ST {first}")
        self.sess.send_program(f"ST {second}")
        time.sleep(0.3)
        self.assertEqual(self.sess._res_queue.qsize() + (1 if self.sess._res_worker else 0) > 0, True)
        self.sess._handle_stanza(f"<iq type='set' id='9' from='{MAC}@x/streaming'>"
                                 "<bind xmlns='urn:ietf:params:xml:ns:xmpp-bind'>"
                                 "<resource>streaming</resource></bind></iq>")
        wire = reader.result()
        self.assertEqual(wire.count(b"<res "), 2)
        self.assertLess(wire.index(b"a" * 100), wire.index(b"b" * 100))

    def test_choreography_and_jingle_too_but_not_another_hosts_url(self):
        ch = server.resource_url(server.store_resource(b"chor"))
        prog, wire = self._sent_program(f"MU http://example.org/a.mp3\nCH {ch}\nMU {ch}")
        lines = prog.split("\n")
        self.assertEqual(lines[0], "MU http://example.org/a.mp3")
        self.assertRegex(lines[1], r"^CH res:\d+$")
        self.assertEqual(lines[2].split(" ")[1], lines[1].split(" ")[1])
        self.assertEqual(wire.count(b"<res "), 1)

    def test_over_the_budget_it_stays_a_url(self):
        url = server.resource_url(server.store_resource(b"x" * (adoption.RES_MAX_BYTES + 1)))
        prog, wire = self._sent_program(f"ST {url}")
        self.assertEqual(prog, f"ST {url}")
        self.assertNotIn(b"<res ", wire)

    def test_a_runtime_served_without_the_policy_gets_urls(self):
        server.KEYS.note_served(MAC, ())
        url = server.resource_url(server.store_resource(b"abc"))
        self.assertEqual(self._sent_program(f"ST {url}")[0], f"ST {url}")

    def test_the_plain_port_gets_urls(self):
        sess = server.XmppSession(self.a, ("127.0.0.1", 1))
        sess._mac = MAC
        self.assertFalse(sess.rides("res"))

    def test_firmware_down_the_session(self):
        packets = []
        orig = server.message_packet
        server.message_packet = lambda p: (packets.append(p), orig(p))[1]
        reader = _Reader(self.b)
        try:
            self.sess.send_firmware(b"\x11" * 5000, b"\x22" * 64)
        finally:
            server.message_packet = orig
        wire = reader.result()
        rid = packets[0].split()[1].split(":")[1]
        head = f"<res xmlns='violet:nabaztag:res' id='{rid}' len='5000' fw='1'/>".encode()
        self.assertTrue(wire.startswith(head + b"\x11" * 5000))
        self.assertEqual(packets[0], f"FW res:{rid} " + "22" * 64)

    def test_the_microphone_is_lifted_off_the_stream(self):
        server.WAKE["on"] = True
        server.MIC_STREAM["adpcm"] = bytearray()
        try:
            audio = bytes(range(256)) * 2
            seen = []
            self.sess._handle_stanza = lambda f: seen.append(f)
            wire = (b"<presence/>" + adoption.MIC_HEAD + b"512'/>" + audio
                    + b"<iq type='result' id='x'/>")
            for i in range(0, len(wire), 7):     # the announce split anywhere
                self.sess._take(wire[i:i + 7])
            self.assertEqual(bytes(server.MIC_STREAM["adpcm"]), audio)
            self.assertEqual(seen, ["<presence/>", "<iq type='result' id='x'/>"])
        finally:
            server.WAKE["on"] = False

    def test_listening_asks_for_the_session(self):
        prog, _ = self._sent_program_of(self.sess._start_listen)
        self.assertEqual(prog, "RS session")

    def _sent_program_of(self, fn):
        packets = []
        orig, save = server.message_packet, server._save_state
        server.message_packet = lambda p: (packets.append(p), orig(p))[1]
        server._save_state = lambda: None
        reader = _Reader(self.b)
        try:
            fn()
        finally:
            server.message_packet, server._save_state = orig, save
            server.WAKE["on"] = server.WAKE["streaming"] = False
        return packets[-1], reader.result()

    def test_rfid_only_inside_its_own_session(self):
        fired = []
        orig = server.fire_ha_event
        server.fire_ha_event = lambda t, d: fired.append(d)
        try:
            self.sess._mac = MAC
            self.sess._handle_stanza("<message><rfid xmlns='violet:nabaztag:rfid'><tag>d0021a0352</tag></rfid></message>")
            plain = server.XmppSession(self.a, ("127.0.0.1", 1))
            plain._mac = "0019dbaabbcc"
            plain._handle_stanza("<message><rfid xmlns='violet:nabaztag:rfid'><tag>d0021a0352</tag></rfid></message>")
        finally:
            server.fire_ha_event = orig
        self.assertEqual(fired, [{"mac": MAC, "type": "rfid", "tag": "d0021a0352", "verified": True}])


if __name__ == "__main__":
    unittest.main()


# --------------------------------------------------------------------------- #
# Adoption v2: X25519 + ML-KEM-768 (Naboot adoption_pq), as on Le Terrier
# --------------------------------------------------------------------------- #
import mlkem  # noqa: E402

# OpenSSL 3.5's ML-KEM-768 on these seeds (genpkey hexseed d||z, pkeyutl
# -encap hexikme m); REJ is its decapsulation with one bit flipped.
D, Z, M = bytes(range(32)), bytes(range(32, 64)), bytes(range(100, 132))
EK_SHA = "0b7934c83125c788995e2ba6bd761e33046b3e40571be53e023309a29f398cc9"  # gitleaks:allow (test vector)
CT_SHA = "57fe559432dbb3c5547c73f155820622f7efdd532e4330360a36ebf7d2ddec55"  # gitleaks:allow (test vector)
SS = "c5a74110c158acbaf9c01deb86fa6cc10c14533feda54bec1fdd000d61f07e4e"  # gitleaks:allow (test vector)
REJ = "bb28c25ed3222c13ce49d65f663f1c9f148565a664747e142f1abe06f33f4826"  # gitleaks:allow (test vector)


class PostQuantum(unittest.TestCase):
    def test_mlkem_is_openssls(self):
        ek, dk = mlkem.keygen(D, Z)
        self.assertEqual(hashlib.sha256(ek).hexdigest(), EK_SHA)
        ss, ct = mlkem.encaps(ek, M)
        self.assertEqual((hashlib.sha256(ct).hexdigest(), ss.hex()), (CT_SHA, SS))
        self.assertEqual(mlkem.decaps(dk, ct), ss)
        bad = bytearray(ct)
        bad[0] ^= 1
        self.assertEqual(mlkem.decaps(dk, bytes(bad)).hex(), REJ)

    def test_the_hybrid_key_is_the_firmwares(self):
        # firmware-arm/tests/vectors_kx_pq.py: nab_kx_derive_hybrid's key.
        rpriv = bytes((3 * i + 1) & 0xff for i in range(32))
        wpriv = bytes((250 - 7 * i) & 0xff for i in range(32))
        rpub, wpub = adoption.public_key(rpriv), adoption.public_key(wpriv)
        ek, _ = mlkem.keygen(D, Z)
        secret, ct = mlkem.encaps(ek, M)
        key, colors = adoption.derive_hybrid(wpriv, rpub, rpub, wpub, secret, ek, ct)
        self.assertEqual(key.hex(), "a2ca1250314e5a56038629e1e90a201679e685d1ecda237616f1f434cd651362")  # gitleaks:allow (test vector)
        self.assertEqual(colors, [4, 1, 1, 4, 4])

    def test_the_renewed_key_is_the_firmwares(self):
        # firmware-arm/tests/test_kx_pq.c rk_next / rk_ok.
        ek, dk = mlkem.keygen(D, Z)
        ss, ct = mlkem.encaps(ek, M)
        nxt = adoption.derive_rekey(bytes(range(32)), mlkem.decaps(dk, ct), ek, ct)
        self.assertEqual(nxt.hex(), "88c35038efd5e589423d29544a49ad80dff978891d557cf57ef67cd441bf76ca")  # gitleaks:allow (test vector)
        self.assertEqual(hmac.new(nxt, b"nabrekey ok", hashlib.sha256).hexdigest(),
                         "650a3339e595928566d6e700d8ca8d962185f5bd8f65ee13f65e5b74c493a172")  # gitleaks:allow (test vector)

    def test_a_renewed_key_waits_beside_the_old_one(self):
        st = adoption.KeyStore(os.path.join(tempfile.mkdtemp(), "k.json"))
        self.assertFalse(st.offer_next(MAC, b"n" * 32))          # no key
        st.offer(MAC, b"a" * 32, [1, 2, 3, 4, 5])
        self.assertFalse(st.offer_next(MAC, b"n" * 32))          # pending
        st.decide(MAC, True)
        self.assertTrue(st.offer_next(MAC, b"n" * 32))
        again = adoption.KeyStore(st.path)
        self.assertEqual((again.get(MAC)["key"], again.get(MAC)["next"]), (b"a" * 32, b"n" * 32))
        self.assertTrue(again.promote(MAC))
        self.assertEqual((again.get(MAC)["key"], again.get(MAC)["next"]), (b"n" * 32, None))
        self.assertFalse(again.promote(MAC))


def _post(port, path, body):
    req = urllib.request.Request(f"http://127.0.0.1:{port}{path}", data=body, method="POST")
    try:
        with urllib.request.urlopen(req) as r:
            return r.status, r.read()
    except urllib.error.HTTPError as e:
        return e.code, b""


class PostQuantumEndToEnd(EndToEnd):
    """The rabbit's side of adoption_pq and kxRenew, played in Python."""

    # EndToEnd's own tests run once, in EndToEnd (unittest skips a None).
    locals().update({n: None for n in vars(EndToEnd) if n.startswith("test_")})

    def _adopt_v2(self):
        rpriv, rpub = adoption.keypair()
        ans = self._get(f"/vl/kx.jsp?m={MAC}&p={rpub.hex()}&v=2")
        self.assertEqual(len(ans), 64 + mlkem.EK_LEN)
        wpub, ek = bytes.fromhex(ans[:64].decode()), ans[64:]
        self.assertIsNone(server.KEYS.get(MAC))                 # nothing until the ciphertext
        secret, ct = mlkem.encaps(ek)
        self.assertEqual(_post(self.http.server_port, f"/vl/kx.jsp?m={MAC}&c=1", ct), (200, b"ok"))
        self.assertEqual(_post(self.http.server_port, f"/vl/kx.jsp?m={MAC}&c=1", ct)[0], 409)
        return adoption.derive_hybrid(rpriv, wpub, rpub, wpub, secret, ek, ct)

    def test_v2_adoption_then_tls(self):
        key, colors = self._adopt_v2()
        row = self._api("/api/adoption")[1]["keys"][0]
        self.assertEqual((row["state"], row["colors"]), ("pending", colors))
        self.assertEqual(self._api("/api/adoption/confirm",
                                   {"mac": MAC, "fingerprint": row["fingerprint"]})[0], 200)
        with _client_ctx(MAC, adoption.tls_psk(key)).wrap_socket(
                socket.create_connection(("127.0.0.1", self.tls_port))) as s:
            self.assertEqual(s.version(), "TLSv1.3")

    def test_v3_commits_then_reveals(self):
        """kx_commit (2026-12-20): our commitment comes before the rabbit's
        nonce, and both nonces go into the key and the colours."""
        port = self.http.server_port
        rpriv, rpub = adoption.keypair()
        ans = self._get(f"/vl/kx.jsp?m={MAC}&p={rpub.hex()}&v=3")
        self.assertEqual(len(ans), 64 + mlkem.EK_LEN + 32)
        wpub, ek, commit = bytes.fromhex(ans[:64].decode()), ans[64:64 + mlkem.EK_LEN], ans[-32:]
        secret, ct = mlkem.encaps(ek)
        # A v2 ciphertext does not finish a v3 exchange, and leaves it waiting.
        self.assertEqual(_post(port, f"/vl/kx.jsp?m={MAC}&c=1", ct)[0], 409)
        nr = bytes(range(32))
        code, body = _post(port, f"/vl/kx.jsp?m={MAC}&c=3", ct + nr)
        self.assertEqual((code, body[:2], len(body)), (200, b"ok", 34))
        nw = body[2:]
        self.assertEqual(adoption.commitment(nw), commit)
        key, colors = adoption.derive_commit(rpriv, wpub, rpub, wpub, secret, ek, ct, nr, nw)
        row = server.KEYS.get(MAC)
        self.assertEqual((row["key"], row["colors"]), (key, colors))
        self.assertNotEqual(key, adoption.derive_hybrid(rpriv, wpub, rpub, wpub, secret, ek, ct)[0])

    def test_v3_the_firmwares_vector(self):
        # firmware-arm/tests/vectors_kx_pq.py, cm_* (Le Terrier's
        # test_naboot_commit_kx holds kx.derive_commit to the same inputs).
        rpriv = bytes(range(100, 132))
        wpriv = bytes((250 - 7 * i) & 0xff for i in range(32))
        rpub, wpub = adoption.public_key(rpriv), adoption.public_key(wpriv)
        ek, _ = mlkem.keygen(bytes(range(32)), bytes(range(32, 64)))
        secret, ct = mlkem.encaps(ek, bytes(range(100, 132)))
        nr, nw = bytes(range(100, 132)), bytes(range(10, 42))
        self.assertEqual(adoption.derive_commit(wpriv, rpub, rpub, wpub, secret, ek, ct, nr, nw),
                         adoption.derive_commit(rpriv, wpub, rpub, wpub, secret, ek, ct, nr, nw))

    def test_without_v2_the_answer_is_the_old_one(self):
        rpub = adoption.public_key(bytes.fromhex(EXCHANGES[0]["rpriv"]))
        self.assertEqual(len(self._get(f"/vl/kx.jsp?m={MAC}&p={rpub.hex()}")), 64)

    def test_a_ciphertext_nobody_asked_for_or_misshapen_is_refused(self):
        port = self.http.server_port
        self.assertEqual(_post(port, f"/vl/kx.jsp?m={MAC}&c=1", b"\0" * mlkem.CT_LEN)[0], 409)
        self.assertEqual(_post(port, f"/vl/kx.jsp?m={MAC}&c=1", b"\0" * 10)[0], 400)
        self.assertIsNone(server.KEYS.get(MAC))

    def test_renewal_then_pq_handshake_promotes(self):
        old = self._adopt()
        port = self.http.server_port
        ek = self._get(f"/vl/kx.jsp?m={MAC}&r=1")
        self.assertEqual(len(ek), mlkem.EK_LEN)
        ss, ct = mlkem.encaps(ek)
        # Not under its key: refused, and that offer is spent.
        bad = ct + hmac.new(b"\7" * 32, ct, hashlib.sha256).digest()
        self.assertEqual(_post(port, f"/vl/kx.jsp?m={MAC}&c=2", bad)[0], 409)
        ek = self._get(f"/vl/kx.jsp?m={MAC}&r=1")
        ss, ct = mlkem.encaps(ek)
        code, tag = _post(port, f"/vl/kx.jsp?m={MAC}&c=2",
                          ct + hmac.new(old, ct, hashlib.sha256).digest())
        nxt = adoption.derive_rekey(old, ss, ek, ct)
        self.assertEqual((code, tag), (200, hmac.new(nxt, b"nabrekey ok", hashlib.sha256).digest()))
        self.assertEqual(server.KEYS.get(MAC)["key"], old)      # until a .pq handshake
        # Its boot TLS failed: a plain bc.jsp with &k=7 is sealed with the renewed key.
        sealed = self._get(f"/vl/bc.jsp?m={MAC}&k=7")
        n = int(sealed[5:13], 16)
        self.assertTrue(sealed.endswith(b"Hmac" + hmac.new(
            nxt, sealed[13:13 + n], hashlib.sha256).hexdigest().encode()))
        with _client_ctx(MAC + ".pq", adoption.tls_psk(nxt)).wrap_socket(
                socket.create_connection(("127.0.0.1", self.tls_port))) as s:
            self.assertEqual(s.version(), "TLSv1.3")
            s.sendall(b"GET /vl/bc.jsp?m=" + MAC.encode() + b" HTTP/1.0\r\n\r\n")
            s.recv(16)
        row = server.KEYS.get(MAC)
        self.assertEqual((row["key"], row["next"]), (nxt, None))
        # The old key opens nothing any more.
        with self.assertRaises((ssl.SSLError, ConnectionError)):
            with _client_ctx(MAC, adoption.tls_psk(old)).wrap_socket(
                    socket.create_connection(("127.0.0.1", self.tls_port))) as s:
                s.recv(1)

    def test_only_a_confirmed_key_is_renewed(self):
        with self.assertRaises(urllib.error.HTTPError) as e:
            self._get(f"/vl/kx.jsp?m={MAC}&r=1")
        self.assertEqual(e.exception.code, 409)
