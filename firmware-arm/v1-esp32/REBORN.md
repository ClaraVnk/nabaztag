# v1 Reborn: a Nabaztag v1 as safe as a Naboot rabbit or a Karotz

A v1 whose Wi-Fi is the ESP32-C3 bridge (README.md) can do what its PIC
never could: agree a key with the Terrier, prove itself with it, and keep
its traffic inside TLS. This is the design; nothing here is released, and
only step 1 is proven (in the emulator, see "Steps").

The goal is parity with a Nabaztag:tag under Naboot and with a Karotz:

| | Naboot | Karotz | v1 Reborn |
|---|---|---|---|
| adoption key | X25519 + ML-KEM-768 | X25519 + ML-KEM-768 | X25519 + ML-KEM-768 |
| the owner checks | five colours, belly | five colours, its LED in turn | five colours, the v1's five LEDs |
| session | TLS 1.3 PSK, identity = MAC | same | same, one connection a request |
| refused in the clear once confirmed | yes | yes | yes |
| its own updates | signed .sim | signed .sim | PIC: per-rabbit HMAC; bridge: Ed25519 + ML-DSA-65 |

## Who does what

- **The PIC** stays the rabbit: LEDs, ears, sound, the poll and its frames,
  its own updates (checked by its loader with the HMAC key in its EEPROM,
  `../v1-native/DESIGN.md` 7 and 8). It does no cryptography and never
  holds the adoption key. It shows the colours.
- **The bridge** does the network and all of the cryptography: the
  exchange, the key in NVS, TLS. The PIC's requests go through it unchanged.
- **The wire between them** (J3, inside the rabbit) is trusted: whoever
  can clip onto it has the rabbit open on a table.

## 1. Adoption: the Karotz's exchange, done by the bridge

main/kx.c (the step 1 PR). When the PIC opens its first connection to its server and the
bridge holds no key for the rabbit's serial number:

    GET /vl/kx.jsp?m=<mac>&p=<X25519 public, 64 hex>&hw=v1reborn&e=<ML-KEM-768 key, 2368 hex>
    200 "<the Terrier's X25519 public, 64 hex> <ML-KEM ciphertext, 2176 hex>"

    key || check = HKDF-SHA-256(salt "nabaztag adoption v2",
                                ikm  X25519 secret || ML-KEM secret,
                                info "nabkx2" || rabbit pub || warren pub || SHA-256(ek) || SHA-256(ct))

36 bytes: the 32-byte key, then 15 bits read as five colours of 0-7. The
same bytes as the Karotz client's `kx_derive_hybrid` and the Terrier's
`kx.derive_hybrid`. X25519 is TweetNaCl's, ML-KEM-768 is mlkem-native
(`../vendor/mlkem-native`, as Naboot and the Karotz client), HKDF and
SHA-256 are Mbed TLS's.

- The request goes in **HTTPS checked against the IDF's bundle** (the
  bridge's default); in the clear only if the owner unticked HTTPS on the
  bridge's page.
- The key is **saved in NVS before it is used** (namespace `kx`: serial
  number, key, colours), and the place is tried before the Terrier is
  asked: a key the Terrier keeps and the bridge lost locks the rabbit out.
  A serial number changed on the page is another rabbit: its key is not
  loaded.
- **409** (the Terrier holds a pending or confirmed key): the bridge keeps
  what it has and asks again no sooner than ten minutes later. Only the
  owner's "no, they differ" frees the way.
- **Three handshakes refused in a row** (not network failures): a new
  exchange, as the Karotz client.
- **No way back to the clear.** A bridge that holds a key, or was refused
  one, opens nothing else to that server. Only a server that answers 404
  to kx.jsp (not a Terrier) is spoken to as before.
- Cost, measured in QEMU: 22.7 KB of stack for ML-KEM-768's key pair and
  decapsulation (a task of its own, 32 KB), 10 KB of heap for the exchange.

## 2. The colours, on the rabbit

The owner compares the rabbit's five LEDs (top, three in the middle,
bottom) with the five on the rabbit's page, and answers there. They must be
shown by the rabbit itself: the bridge's page travels over the house's
network in the clear and proves nothing.

**The line** (step 2, `LINK_VERSION` 2): the answer to `S` grows by three
bytes after the signal: the key's state (0 none, 1 pending, 2 confirmed, 3
refused by the Terrier) and the 15 bits of colours. A PIC that reads only
the first eight bytes is unaffected.

**The PIC**: while the state is 1, the five LEDs show the colours instead
of the network's; `leds_order` already lights five LEDs from five bytes
(frame 12). Red, green, blue, yellow, cyan, magenta and white are on/off
mixes of the TLC5922's outputs; **orange** (colour 7) needs its green at
about half, by the dot correction `leds_dc` already uses for the base's
breathing. Room: the `LINK=esp` build is 24,358 B of 40,960 B; the cost is
to be measured in step 2, a few hundred bytes expected.

**Knowing the owner answered**: the bridge asks, inside its session, `GET
/vl/kx.jsp?m=<mac>&s=1&bv=<bridge version>` at each start and every ten
seconds while pending; the answer is `pending` or `confirmed`. A rejected
key is refused at the handshake, which leads to a new exchange and new
colours.

## 3. The session: TLS 1.3 on the key

main/psk.c and `main/conn.c`. Every connection the PIC opens to its server
(port 80: the poll `/vl/<lang>/p3.jsp`, a sound `/vl/v1/snd`, its own image
`/vl/v1/fw`) is made by the bridge to the Terrier's TLS port (5223) instead:

- TLS 1.3 only, external PSK = HKDF-SHA-256(salt "nabaztag tls v1", the
  key, info "nabtls psk"), identity = the MAC in lower-case hex: the
  Terrier's `kx.tls_psk`.
- **psk_dhe_ke only** (an X25519 share): psk_ke is not built into the image.
- No certificate on that port: the key is the proof, both ways.
- **One connection a request**, as the PIC's HTTP/1.0: handshake, the
  PIC's bytes as they are, the answer back through `R`. The Terrier's port
  already takes one HTTP request in a session (a Naboot's bc.jsp).
- The end of an answer is the Terrier's **close_notify**. A connection cut
  without it reads as broken (`LINK_RESET`), not ended, so nobody on the
  path chooses where a sound or an image stops.
- The PIC's code does not change for this: same requests, same frames.

## 4. What the Terrier's core needs

Not written yet; one grouped core PR, **deployed before any bridge that
runs the exchange is released** (today `hw=v1reborn` is unknown to
kx.jsp: the row would be taken for a v2's, and nothing answers a poll on
the TLS port).

1. **kx.jsp**: `hw=v1reborn` marks the row a v1 (`hw: v1`, so every page
   and service of a v1 applies) with `v1_reborn: true`; never `unmark`.
2. **The TLS port, for a row marked so**: an HTTP request is served whether
   the key is confirmed or pending (today: confirmed only), never XMPP.
   Allowed there: `/vl/<lang>/p3.jsp`, `/vl/v1/snd`, `/vl/v1/fw`,
   `/vl/kx.jsp?s=1`; each for the MAC the handshake proved (`sn`/`m` must
   equal it, else 403).
3. **Held**: while the key is pending the poll's answer is the poll
   interval and what pairing needs (the spoken code), nothing else; no
   sound, no service, no update.
4. **The poll itself stays the site's** (`nabv1.py` is not in the core):
   the core hands the request to the site with the proved MAC and the
   key's state, or answers with its own copy of `nabv1`. To be chosen in
   that PR; the first keeps a v1 change from restarting the core.
5. **Refused in the clear**: `p3.jsp`, `snd` and `fw` on the plain ports
   for a `v1_reborn` row whose key is confirmed, or pending and proved
   lately (as `_auth_refusal` does for XMPP), with a rate-limited event.
6. **close_notify** at the end of every answer on that port.
7. **A handshake every poll** (every ten seconds a rabbit): the connection
   caps, the "TLS ... PSK identity" log line and `kx_proved`'s write are
   sized for a session a boot; they need a quieter path for these.
8. **Pages**: the colours' form on a v1's page; the kind "v1 Reborn" in the
   admin's lists and filters; an admin tile: the key (state, dates), the
   PIC's version (`v1_version`), the bridge's (`bv=`), TLS (last proved).
9. Tests fed with the bridge's real requests (the proof's warren logs them).

## 5. What this covers, and what it does not

Covered, once the owner has confirmed the colours:

- reading or changing the rabbit's traffic on the Wi-Fi, the house's
  network or the way to the Terrier;
- claiming to be the rabbit (its polls, its button, its sounds) or to be
  the Terrier for it;
- recording today to decrypt later: the adoption needs X25519 and
  ML-KEM-768 broken, and each session has its own X25519 share. That share
  alone is not post-quantum: a session recorded today falls to whoever
  later breaks X25519 **and** holds the key, which the hybrid adoption
  protects;
- a downgrade: neither side falls back to the clear.

Not covered:

- **A v1 without the bridge** (the Prism card, Violet's or our firmware):
  open or WEP Wi-Fi, HTTP in the clear, no key. Nothing here changes it,
  and the Terrier goes on answering it in the clear.
- **Somebody in the middle of the adoption itself, with a certificate the
  bundle accepts** (or HTTPS unticked): the exchange is one round, so they
  can pick their answer to the rabbit until its colours equal the page's
  (32,768 tries on average, off line). Naboot closed this with adoption v3
  (commit then reveal, `kx_commit`); see the first open question.
- **Hands on the rabbit**: the key is in the C3's flash in the clear (as a
  Karotz's file); a USB cable reads it or writes any firmware. NVS
  encryption needs an eFuse key, burnt once.
- The bridge's set-up access point is open (README.md).
- The PIC's own image is still vouched for by its per-rabbit HMAC key,
  which the Terrier holds: a different secret, unchanged.

## Steps

1. **The exchange, the key in NVS, the session** in the bridge: proven in
   QEMU by the emulator's tools/v1-reborn-kx-proof.sh (docs/RUNBOOK.md).
   Not on an ESP32, not against the Terrier.
2. The colours: `S` version 2, the PIC's LEDs, the state request.
3. The Terrier's core (section 4), then a bridge release.
4. On the bench and on Lazare: handshake time on a real C3, the poll's
   pace with a handshake each.

## Open questions

1. **Adoption v3 for the Reborn?** The Terrier already speaks it for
   Naboot (`v=3`: it sends an ML-KEM key and a commitment, the rabbit
   encapsulates and sends a nonce). The bridge has the room. It would make
   the colours worth their 15 bits even against a forged certificate.
2. **Orange**: by dot correction as above, or a v1 palette without it
   (the page would then show a v1 seven colours and a dark LED)?
3. **Who answers the poll behind the TLS port**: the site (handed over by
   the core) or the core's own copy of `nabv1`?
4. **One handshake a poll**, or one session kept open for several
   requests (the PIC's side would not change)? To decide on the bench's
   numbers.
5. **NVS encryption** (an eFuse, irreversible) for the key at rest?
