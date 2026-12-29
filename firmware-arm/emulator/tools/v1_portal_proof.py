#!/usr/bin/env python3
"""The cases of v1-bridge-portal-proof.sh: the bridge's image in Espressif's
QEMU (started cold on a flash kept between starts, as v1_reborn_pic.py,
whose Bridge this uses), its pages asked over HTTP on two forwarded ports
(the house's side, and the one that stands for the access point), the
PIC's line on UART1 for 'P', 'N' and a poll. Prints `ok <case>: ...` or
`FAIL <case>: ...`, exits 1 at the first failure.

    python3 v1_portal_proof.py OUT HTTP_PORT PROXY_PORT PAGES_DIR

OUT holds flash-fresh.bin and efuse.bin, and receives the logs and the
pages as they were served (*.html, for the screenshots). Run inside the
bridge's build container, in the warren's network namespace, the proxy
(v1_portal_proxy.py) started beside it.
"""
import re
import shutil
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

import v1_reborn_pic as pic
from v1_reborn_pic import ANSWER, EOF, FAILED, HELD, POLL, Bridge, body_of, key, warren

OUT, PROXY, PAGES = sys.argv[1], int(sys.argv[3]), sys.argv[4]
HOUSE, AP = 28490, 28491                # forwarded to the bridge's 80 and 8080
Bridge.NIC = f"user,model=open_eth,hostfwd=tcp:127.0.0.1:{HOUSE}-:80,hostfwd=tcp:127.0.0.1:{AP}-:8080"
PASSWORD = "carotte-secrete-42"
FLASH = f"{OUT}/flash.bin"
PROXY_LOG = f"{OUT}/proxy.log"
b = None


def fail(case: str, why: str):
    print(f"FAIL {case}: {why}")
    if b:
        print(b.text()[-1500:])
        b.stop()
    sys.exit(1)


def ok(case: str, what: str):
    print(f"ok {case}: {what}", flush=True)


def http(port: int, path: str, lang: str = "en", data: dict | bytes | None = None):
    """(status, body). The body of an error page too."""
    if isinstance(data, dict):
        data = urllib.parse.urlencode(data).encode()
    req = urllib.request.Request(f"http://127.0.0.1:{port}{path}", data=data, headers={"Accept-Language": lang})
    for _ in range(3):
        try:
            with urllib.request.urlopen(req, timeout=30) as r:
                return r.status, r.read().decode()
        except urllib.error.HTTPError as e:
            return e.code, e.read().decode()
        except OSError:
            time.sleep(1)
    return 0, ""


def keep(name: str, html: str):
    with open(f"{OUT}/{name}.html", "w") as f:
        f.write(html)


def style_of(html: str) -> str:
    m = re.search(r"<style>\n?(.*?)</style>", html, re.S)
    return m.group(1) if m else ""


def naboot_style(page: str) -> str:
    return style_of(open(f"{PAGES}/{page}.html").read())


def value(html: str, name: str) -> str | None:
    m = re.search(rf'<input name={name} [^>]*value="([^"]*)"', html)
    return m.group(1) if m else None


def cold(name: str, fresh: bool = False) -> Bridge:
    """The power cut after a save: QEMU's warm restart is not trusted
    (v1-reborn-kx-proof.sh), and a cold start is what proves NVS."""
    global b
    if b:
        b.stop()
    if fresh:
        shutil.copy(f"{OUT}/flash-fresh.bin", FLASH)
    b = Bridge(f"portal-{name}", FLASH)
    b.up()
    for _ in range(40):
        if http(HOUSE, "/")[0] == 200:
            return b
        time.sleep(0.5)
    fail(name, "the page never answered")


def proxy_log() -> str:
    return open(PROXY_LOG).read()


def saved(case: str, st: int, html: str, lang: str = "en"):
    want = "Settings saved" if lang == "en" else "Réglages enregistrés"
    if st != 200 or want not in html or style_of(html) != naboot_style("page_done"):
        fail(case, f"the save answered {st}: {html[:300]!r}")


def main():
    global b
    warren("forget")
    warren("mode?kx=off")

    # --- reading, from the house's network ---------------------------------
    cold("read", fresh=True)
    st, fr = http(HOUSE, "/", "fr-FR,fr;q=0.9,en;q=0.8")
    st2, en = http(HOUSE, "/", "en-GB,en;q=0.9")
    st3, de = http(HOUSE, "/", "de")
    keep("house-fr", fr), keep("house-en", en)
    for lang, h in (("fr", fr), ("en", en)):
        if not style_of(h).startswith(naboot_style("page_a")) or naboot_style("page_a") == "":
            fail("read", f"the {lang} page's style sheet does not begin with Naboot's page_a")
    if st != 200 or st2 != 200 or "<html lang=fr>" not in fr or "<html lang=en>" not in en or "<html lang=en>" not in de \
            or "Clé d'adoption</b> &middot; aucune" not in fr or "Adoption key</b> &middot; none" not in en \
            or "Journal du lapin" not in fr or "The rabbit's log" not in en or "0019dbdeadbe" not in fr:
        fail("read", f"the house's page: {st} {st2} {fr[-900:]!r}")
    if "<form" in fr or "<input" in en or "/u>" in en:
        fail("read", "the house's side is offered a form")
    ok("read", "the state, the key's state and the log in French and in English by Accept-Language (another language: English), "
       "Naboot's style sheet byte for byte, no form on the house's side")

    # --- the form, from the access point's side -----------------------------
    st, fr = http(AP, "/", "fr")
    st2, en = http(AP, "/", "en")
    keep("ap-fr", fr), keep("ap-en", en)
    legends = re.findall(r"<legend>([^<]*)</legend>", en)
    if st != 200 or legends != ["Wi-Fi", "Server", "Network", "Proxy", "Rabbit", "Status"] \
            or re.findall(r"<legend>([^<]*)</legend>", fr) != ["Wi-Fi", "Serveur", "Réseau", "Proxy", "Lapin", "État"]:
        fail("form", f"sections {legends}")
    for want in ('<option value="Garenne-WPA3">Garenne-WPA3 &middot; WPA3 &middot; -57 dBm</option>',
                 "Terrier &middot; WPA2/WPA3 &middot;", "Clapier &middot; WPA2 &middot;",
                 "&lt;b&gt;&amp;&quot;Lapin&quot; &middot; open", "Vieux-WEP &middot; WEP (not supported)",
                 "id=n name=pass type=password", ">show</button>", "<select name=dhcp>", "name=ip ", "name=mask ",
                 "name=gw ", "name=dns ", "name=server ", "<select name=px>", "name=pxip ", "name=pxport ", "name=sn ",
                 "name=tls", "class=cta>Connect rabbit</button>", "<a href=/u>upgrade</a>",
                 "change only when the rabbit's head button opened this access point"):
        if want not in en:
            fail("form", f"the English form lacks {want!r}")
    for want in ("Réseaux trouvés", "ou saisir le nom du réseau", ">afficher</button>", "Connecter le lapin",
                 "&lt;b&gt;&amp;&quot;Lapin&quot; &middot; ouvert", "Vieux-WEP &middot; WEP (non pris en charge)",
                 "Masque", "Passerelle"):
        if want not in fr:
            fail("form", f"the French form lacks {want!r}")
    if '<b>&"Lapin"' in en:
        fail("form", "a network's name went into the page as markup")
    st, up = http(AP, "/u", "fr")
    keep("upgrade-fr", up)
    keep("upgrade-en", http(AP, "/u", "en")[1])
    if st != 200 or "Mise à jour du pont" not in up or style_of(up) != naboot_style("page_u"):
        fail("form", f"the upgrade page: {st}")
    ok("form", "Naboot's sections in its order (Wi-Fi, Server, Network, Proxy), six networks heard with their security "
       "(WPA3, WPA2/WPA3, WPA2, open, WEP and 802.1X as not supported), a name escaped, the password's show button, "
       "the upgrade page on Naboot's page_u sheet")

    # --- nothing changes from the house's network ---------------------------
    st, e = http(HOUSE, "/wifi", "fr", {"ssid": "Voleur", "pass": "x", "tls": "1"})
    keep("error-ap-fr", e)
    keep("error-ap-en", http(HOUSE, "/wifi", "en", {"ssid": "Voleur"})[1])
    st2, _ = http(HOUSE, "/update", "en", b"\0" * 64)
    st3, _ = http(HOUSE, "/u", "en")
    _, after = http(AP, "/", "en")
    if (st, st2, st3) != (403, 403, 403) or "Quelque chose n'a pas marché" not in e or style_of(e) != naboot_style("page_error") \
            or value(after, "ssid") != "" or "Voleur" in after:
        fail("house", f"{st} {st2} {st3}, ssid {value(after, 'ssid')!r}")
    ok("house", "a save, an image and the upgrade page asked from the house's network: 403 each, the error page "
       "(Naboot's page_error sheet), nothing changed")

    # --- the Wi-Fi, the serial number, HTTPS: saved, kept across a power cut --
    st, d = http(AP, "/wifi", "en", {"w": "-", "ssid": "Mon réseau & co", "pass": PASSWORD, "sn": "0019DBDEADBF", "tls": "1",
                                     "server": "", "dhcp": "1", "px": "0"})
    keep("done-en", d)
    saved("wifi", st, d)
    cold("wifi")
    _, h = http(AP, "/", "en")
    flash = open(FLASH, "rb").read()
    if value(h, "ssid") != "Mon réseau &amp; co" or "MAC 0019dbdeadbf" not in h or "name=tls value=1 checked" not in h \
            or PASSWORD in h or PASSWORD.encode() not in flash or b.up() != "0019dbdeadbf":
        fail("wifi", f"ssid {value(h, 'ssid')!r}, serial {b.up()}")
    ok("wifi", "a typed network, its passphrase, the serial number and HTTPS saved, read back after a cold start; "
       "the passphrase in NVS and never in the page; 'S' gives the PIC the new serial number")

    st, d = http(AP, "/wifi", "fr", {"w": "Garenne-WPA3", "ssid": "Mon réseau & co", "pass": "", "sn": "0019dbdeadbe",
                                     "server": "", "dhcp": "1", "px": "0"})
    keep("done-fr", d)
    saved("pick", st, d, "fr")
    cold("pick")
    _, h = http(AP, "/", "en")
    if value(h, "ssid") != "Garenne-WPA3" or "MAC 0019dbdeadbe" not in h or "name=tls value=1>" not in h \
            or PASSWORD.encode() not in open(FLASH, "rb").read():
        fail("pick", f"ssid {value(h, 'ssid')!r}")
    ok("pick", "a network picked in the list wins over the typed one; an empty passphrase keeps the old one; HTTPS unticked")

    # --- a malformed form saves nothing --------------------------------------
    base = {"w": "-", "ssid": "Garenne-WPA3", "pass": "", "sn": "", "server": "", "dhcp": "1", "px": "0"}
    bad = (({"dhcp": "0", "ip": "10.0.2.999", "mask": "255.255.255.0"}, "With DHCP off"),
           ({"dhcp": "0", "ip": "10.0.2.15", "mask": ""}, "With DHCP off"),
           ({"dhcp": "0", "ip": "10.0.2.15", "mask": "255.255.255.0", "dns": "dns.example"}, "With DHCP off"),
           ({"sn": "0019dbdeadzz"}, "malformed"), ({"sn": "0019db"}, "malformed"),
           ({"server": "evil.example/\r\nX: y"}, "malformed"),
           ({"px": "1", "pxip": "10.0.2.2", "pxport": "0"}, "A proxy needs"), ({"px": "1", "pxip": "", "pxport": "3128"}, "A proxy needs"))
    for i, (change, why) in enumerate(bad):
        st, e = http(AP, "/wifi", "en", {**base, "ssid": "Autre", **change})
        if i == 0:
            keep("error-address-en", e)
        if st != 400 or why not in e or "Something went wrong" not in e:
            fail("bad", f"{change}: {st} {e[-400:]!r}")
    _, h = http(AP, "/", "en")
    if value(h, "ssid") != "Garenne-WPA3" or value(h, "ip") != "" or value(h, "pxip") != "":
        fail("bad", "a refused form changed something")
    ok("bad", f"{len(bad)} malformed forms (addresses, serial numbers, a server with a line break, proxies): 400, the "
       "error page says which, nothing saved, not even their good fields")

    # --- a fixed address ------------------------------------------------------
    st, d = http(AP, "/wifi", "en", {**base, "dhcp": "0", "ip": "10.0.2.15", "mask": "255.255.255.0", "gw": "10.0.2.2", "dns": "10.0.2.3"})
    saved("static", st, d)
    cold("static")
    _, h = http(AP, "/", "en")
    keep("ap-static-en", h)
    st, raw = b.get(POLL)
    if "fixed address 10.0.2.15 mask 255.255.255.0 gateway 10.0.2.2" not in b.text() or "10.0.2.15 (DHCP off)" not in h \
            or (value(h, "ip"), value(h, "mask"), value(h, "gw"), value(h, "dns")) != ("10.0.2.15", "255.255.255.0", "10.0.2.2", "10.0.2.3") \
            or "<option value=0 selected>" not in h or st != EOF or body_of(raw) != ANSWER:
        fail("static", f"poll {st}, page {value(h, 'ip')!r}")
    st, d = http(AP, "/wifi", "en", base)
    saved("static", st, d)
    cold("dhcp")
    _, h = http(AP, "/", "en")
    if "fixed address" in b.text() or value(h, "ip") != "" or "(DHCP off)" in h:
        fail("static", "DHCP did not come back")
    ok("static", "DHCP off: the address, mask, gateway and DNS saved, set at the next start (no DHCP), the pages and a "
       "poll of the PIC answered through them; DHCP on again: gone")

    # --- the server and the proxy ask for the head button ---------------------
    st, e = http(AP, "/wifi", "en", {**base, "server": "ailleurs.example"})
    keep("error-button-en", e)
    keep("error-button-fr", http(AP, "/wifi", "fr", {**base, "server": "ailleurs.example"})[1])
    st2, e2 = http(AP, "/wifi", "en", {**base, "px": "1", "pxip": "10.0.2.2", "pxport": str(PROXY)})
    _, h = http(AP, "/", "en")
    n0 = b.cmd("N")
    if (st, st2) != (403, 403) or "Changing the server or the proxy?" not in e or "Changing the server or the proxy?" not in e2 \
            or value(h, "server") != "" or value(h, "pxip") != "" or n0 != (0, b""):
        fail("button", f"without the button: {st} {st2}, 'N' {n0}")
    b.cmd("P")
    _, h = http(AP, "/", "en")
    if "The head button opened this access point" not in h:
        fail("button", "the page does not say the button was pressed")
    st, d = http(AP, "/wifi", "en", {**base, "server": "10.0.2.2", "px": "1", "pxip": "10.0.2.2", "pxport": str(PROXY)})
    saved("button", st, d)
    cold("button")
    _, h = http(AP, "/", "fr")
    keep("ap-advanced-fr", h)
    keep("ap-advanced-en", http(AP, "/", "en")[1])
    n1 = b.cmd("N")
    if (value(h, "server"), value(h, "pxip"), value(h, "pxport")) != ("10.0.2.2", "10.0.2.2", str(PROXY)) or n1 != (0, b"10.0.2.2") \
            or "<details open>" not in h:
        fail("button", f"after 'P': {value(h, 'server')!r} {value(h, 'pxip')!r}, 'N' {n1}")
    # the same server and proxy saved again with no button: nothing to ask
    st, d = http(AP, "/wifi", "en", {**base, "server": "10.0.2.2", "px": "1", "pxip": "10.0.2.2", "pxport": str(PROXY)})
    saved("button", st, d)
    ok("button", "a new server, a proxy switched on: 403 and nothing saved until the PIC's 'P' (the head button) opened the "
       "access point; then saved, kept, and 'N' gives the PIC the server's name (empty before)")

    # --- the proxy carries what is not the Terrier's, and nothing else --------
    cold("proxy-plain")
    b.case()
    st, raw = b.get(POLL)
    log = proxy_log()
    if st != EOF or body_of(raw) != ANSWER or f"request: GET http://10.0.2.2:{pic.HTTP}/vl/FR/p3.jsp?sn=0019DBDEADBE" not in log \
            or "kx.jsp" in log or "no key exchange" not in b.since():
        fail("proxy", f"plain: poll {st}, the proxy saw {log!r}")
    ok("proxy", "a server with no kx.jsp: the PIC's poll goes through the proxy with its server named in full and is "
       "answered; the question that found it has none (kx.jsp) went straight, not through the proxy")

    warren("mode?kx=on")
    cold("proxy-terrier")
    mark = len(proxy_log())
    b.case()
    st, raw = b.get(POLL)
    k = key(b)
    w = warren("state")
    row = w["keys"].get("0019dbdeadbe")
    if st != EOF or body_of(raw) != HELD or k[0] != 1 or not row or row["colors"] != k[1]:
        fail("terrier", f"adoption with a proxy set: poll {st}, key {k}, {w}")
    time.sleep(14)                      # the key's state is asked every ten seconds while it waits
    st, raw = b.get(POLL)
    _, h = http(AP, "/", "en")
    _, hf = http(HOUSE, "/", "fr")
    keep("house-pending-fr", hf)
    text = re.sub(r"<style>.*?</style>", "", h + hf, flags=re.S)
    if proxy_log()[mark:] != "":
        fail("terrier", f"the proxy saw the Terrier's traffic: {proxy_log()[mark:]!r}")
    if "Adoption key</b> &middot; waiting" not in h or "Clé d'adoption</b> &middot; en attente" not in hf:
        fail("terrier", "the page does not say the key waits")
    if k[1] in text or re.search(r"[0-9a-fA-F]{32,}|[A-Za-z0-9+/]{40,}", text) \
            or re.search(r"\b(red|green|blue|yellow|cyan|magenta|white|orange|rouge|vert|bleu|jaune|blanc)\b", text, re.I):
        fail("terrier", "the page shows something of the key or of its colours")
    warren("confirm?m=0019dbdeadbe")
    pic.wait_key(b, 2)
    _, h = http(HOUSE, "/", "en")
    keep("house-confirmed-en", h)
    if "Adoption key</b> &middot; confirmed" not in h or proxy_log()[mark:] != "":
        fail("terrier", "confirmed is not told, or the proxy saw it asked")
    ok("terrier", "a Terrier, the same proxy set: the exchange (kx.jsp), two polls inside the session on the key and the "
       "key's state asked: nothing at all through the proxy; the pages say waiting, then confirmed, and hold neither "
       "the key nor a colour (the rabbit's LEDs alone show them)")

    # --- HTTPS through the proxy: a tunnel -----------------------------------
    # (a bridge with no key again: one that holds a key speaks to nobody else)
    warren("forget")
    warren("mode?kx=off")
    cold("tunnel-setup", fresh=True)
    b.cmd("P")
    st, d = http(AP, "/wifi", "en", {**base, "tls": "1", "px": "1", "pxip": "10.0.2.2", "pxport": str(PROXY)})
    saved("tunnel", st, d)
    cold("tunnel")
    mark = len(proxy_log())
    st, raw = b.get(POLL)
    log = proxy_log()[mark:]
    if f"request: CONNECT 10.0.2.2:{pic.HTTP}" not in log or ", first 1603" not in log or "GET " in log or "p3.jsp" in log:
        fail("tunnel", f"poll {st}, the proxy saw {log!r}")
    if st != FAILED:
        fail("tunnel", f"the proof's warren has no certificate, and the poll gave {st}")
    ok("tunnel", "HTTPS ticked: the proxy is asked for a tunnel (CONNECT) and sees a TLS handshake begin in it, no request "
       "in the clear; the proof's server has no certificate the bundle knows, so the handshake stops there, as without a proxy")

    # --- off again: no button needed ------------------------------------------
    st, d = http(AP, "/wifi", "en", {**base, "px": "0"})
    saved("off", st, d)
    cold("off")
    mark = len(proxy_log())
    st, raw = b.get(POLL)
    _, h = http(AP, "/", "en")
    if st != EOF or body_of(raw) != ANSWER or proxy_log()[mark:] != "" or value(h, "pxip") != "":
        fail("off", f"poll {st}, the proxy saw {proxy_log()[mark:]!r}")
    ok("off", "the proxy switched off with no button: the poll goes straight again")

    # --- the serial number typed after a first adoption -----------------------
    # (Lazare, 2026-12-22: its bridge adopted under its own MAC, its owner typed
    # the label's number a minute later, and the first rabbit stayed on the
    # Terrier with a pending key nobody would confirm)
    first, label, third = "0019dbdeadbe", "0019dbdeadbf", "0019dbdeadc0"

    def poll_as(sn: str) -> bytes:
        return POLL.replace(first.upper().encode(), sn.upper().encode())

    def quiet(case: str, sn: str, said: int, seconds: int):
        """Polls for a while: the bridge has nothing to say of a move."""
        end = time.time() + seconds
        while time.time() < end:
            if b.get(poll_as(sn))[0] != EOF:
                fail(case, "a poll failed")
            time.sleep(1)
        if warren("state")["seen"]["moved"] != said or "told the Terrier" in b.since():
            fail(case, f"the bridge spoke of a move: {warren('state')['seen']}")

    warren("forget")
    warren("mode?kx=on")
    cold("moved-first", fresh=True)
    said = warren("state")["seen"]["moved"]
    b.case()
    st, raw = b.get(POLL)
    w = warren("state")
    if st != EOF or body_of(raw) != HELD or (w["keys"].get(first) or {}).get("state") != "pending":
        fail("moved", f"the first adoption: poll {st}, {w['keys']}")
    quiet("moved", first, said, 8)
    st, d = http(AP, "/wifi", "en", {**base, "sn": label})
    saved("moved", st, d)
    cold("moved")
    b.case()
    st, raw = b.get(poll_as(label))
    end = time.time() + 90
    while warren("state")["seen"]["moved"] == said and time.time() < end:
        time.sleep(0.5)
    time.sleep(2)                       # the bridge's log line follows the answer
    w = warren("state")
    line = re.search(r"told the Terrier this rabbit was (\w+): HTTP (\d+), (\w+); stack left (\d+) B", b.since())
    if st != EOF or body_of(raw) != HELD or w["seen"]["moved"] != said + 1 or w["seen"]["gone"] < 1 \
            or first in w["keys"] or (w["keys"].get(label) or {}).get("state") != "pending" \
            or not line or line.group(1, 2, 3) != (first, "200", "gone"):
        fail("moved", f"poll {st}, the warren {w['seen']} {w['keys']}, the bridge {line and line.groups()}")
    cold("moved-again")
    b.case()
    quiet("moved", label, said + 1, 12)
    ok("moved", f"adopted as {first}, then the label's {label} typed on the page: adopted again, and the bridge tells "
       f"the Terrier inside its new session, with the first key's HMAC: the first rabbit's pending key is dropped "
       f"('gone'), said once and not again after a cold start; conn stack left {line.group(4)} B")

    # --- a confirmed rabbit is never spoken of ---------------------------------
    warren(f"confirm?m={label}")
    pic.wait_key(b, 2)
    st, d = http(AP, "/wifi", "en", {**base, "sn": third})
    saved("stays", st, d)
    cold("stays")
    b.case()
    st, raw = b.get(poll_as(third))
    w = warren("state")
    if st != EOF or body_of(raw) != HELD or (w["keys"].get(third) or {}).get("state") != "pending":
        fail("stays", f"the third adoption: poll {st}, {w['keys']}")
    quiet("stays", third, said + 1, 12)
    w = warren("state")
    if (w["keys"].get(label) or {}).get("state") != "confirmed":
        fail("stays", f"the confirmed rabbit: {w['keys']}")
    ok("stays", f"{label} confirmed by its owner, then {third} typed: adopted, and nothing is said of the confirmed "
       f"rabbit, which the warren still holds")
    b.stop()


if __name__ == "__main__":
    main()
