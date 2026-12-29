# v1 Reborn: a Nabaztag v1 as safe as a Naboot rabbit or a Karotz

A v1 whose Wi-Fi is the ESP32-C3 bridge (README.md) can do what its PIC
never could: agree a key with the Terrier, prove itself with it, and keep
its traffic inside TLS. This is the design. It
is released (`v1-bridge-0.4.0`, `v1-reborn-31`), proven in the emulators
(see "Steps"), and Lazare has run it since 2026-12-22 (README.md, "Where it
stands"). Part two, below, is the
hardware, the serial line and the bridge's firmware.

The goal is parity with a Nabaztag:tag under Naboot and with a Karotz:

| | Naboot | Karotz | v1 Reborn |
|---|---|---|---|
| adoption key | X25519 + ML-KEM-768, committed (v3) | X25519 + ML-KEM-768 (v2) | X25519 + ML-KEM-768, committed (v3) |
| the owner checks | five colours, belly | five colours, its LED in turn | five colours, the v1's five LEDs |
| session | TLS 1.3 PSK, identity = MAC | same | same, one handshake a request |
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

## 1. Adoption: Naboot's exchange (v3), done by the bridge

main/kx.c (the step 1 PR). When the PIC opens its first connection to its server and the
bridge holds no key for the rabbit's serial number, it runs adoption v3,
the commit-then-reveal a Naboot with `kx_commit` runs
(`../docs/ADOPTION-KEY.md`, "Adoption v3"), which the Terrier already
speaks:

    GET  /vl/kx.jsp?m=<mac>&p=<X25519 public, 64 hex>&v=3&hw=v1reborn
    200  the Terrier's X25519 public (64 hex), its ML-KEM-768 key (1184 raw),
         C = SHA-256("nabkx3 commit" || Nw) (32 raw)
    POST /vl/kx.jsp?m=<mac>&c=3, body: the ML-KEM ciphertext || Nr (1120 raw)
    200  "ok" || Nw

    key || check = HKDF-SHA-256(salt "nabaztag adoption v3",
                                ikm  X25519 secret || ML-KEM secret,
                                info "nabkx3" || rabbit pub || warren pub || SHA-256(ek) || SHA-256(ct) || Nr || Nw)

36 bytes: the 32-byte key, then 15 bits read as five colours of 0-7, the
first LED's in the highest bits. The same bytes as Naboot's
`nab_kx_derive_commit` and the Terrier's `kx.derive_commit`. Nr and Nw are
32 random bytes each. The Terrier commits to its nonce before it sees the
bridge's, and holds the bridge's ciphertext and nonce before it reveals
its own: somebody in the middle chooses last on neither side, so cannot
grind an answer until the two sets of colours agree (v2 let them, in
32,768 tries on average, `../tools/kx-grind.py`). They get one try in
32,768, and a failed one shows the owner two sets of colours.

X25519 is TweetNaCl's, ML-KEM-768 (encapsulation only) is mlkem-native
(`../vendor/mlkem-native`, as Naboot and the Karotz client), HKDF and
SHA-256 are Mbed TLS's.

- **No way down.** Only an offer of exactly the three parts is taken: 64
  digits alone (v1), or with an ML-KEM key and no commitment (v2), keeps
  no key. A revealed nonce that is not the committed one keeps no key.
- **A lost answer.** The Terrier keeps the key when it answers the POST;
  the bridge can derive it only with that answer's nonce. If the answer is
  lost the Terrier holds a pending key the bridge does not: the bridge is
  refused a new one (409), shows no colours, and the owner's "no, they
  differ" on the page frees the way. As a Naboot rabbit.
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
- Cost, measured in QEMU: 18 KB of stack for the exchange (ML-KEM-768's
  encapsulation; a task of its own, 32 KB), 5 KB of heap.

## 2. The colours, on the rabbit

The owner compares the rabbit's five LEDs (top, three in the middle,
bottom) with the five on the rabbit's page, and answers there. They must be
shown by the rabbit itself: the bridge's page travels over the house's
network in the clear and proves nothing.

**The line** (step 2, `LINK_VERSION` 3; 2 is the Terrier's ring, which
took the ninth byte meanwhile): the answer to `S` grows by three bytes
after the ring's, twelve in all: the key's state (0 none, 1 pending, 2
confirmed, 3 refused by the Terrier) and the 15 bits of colours, high byte
first. A PIC that reads only the first eight or nine bytes is unaffected,
and so is this one behind an older bridge.

**The PIC** (`../v1-native/src/app/main.c`, `leds_key`): while the state
is 1, the five LEDs show the colours instead of the network's and of the
breath, top first, in frame 12's order; the Terrier's orders for the LEDs
are not taken meanwhile. It reads the state in every `S` it already asks
(when the bridge comes up, then every 5 s at rest, four times a second
with the ring's session up), so the colours come with the bridge and go
within 5 s of the bridge learning the owner's answer (15 s in all at
worst). The palette is the page's: 0 red, 1
green, 2 blue, 3 yellow, 4 cyan, 5 magenta, 6 white, 7 orange.

**Orange, by dot correction** (decided): the seven others are on/off
mixes of the TLC5922's outputs; orange is red with green at half (0x40 of
0x7F, the page's #ff8000), set by the dot correction of that LED's green
alone (`leds_dc`, which the base's breath already used). The value is to
be looked at on a real rabbit.

Cost on the PIC, measured: the `LINK=esp` application goes from 25,018 B
to 25,814 B (+796 B) of 40,960 B, the same on the 18F6525 and the 18F6627,
and 2 B of RAM. The card's build, which has no room left, is unchanged
(40,964 B): the code is the bridge's build's only. The loader is not
touched.

**Knowing the owner answered** (`main/conn.c`, `ask_state`): the bridge
asks, inside a session on the key, `GET /vl/kx.jsp?m=<mac>&s=1&bv=<bridge
version>` once after each start and every ten seconds while pending,
between the PIC's connections and never beside one; the answer is
`pending` or `confirmed`. "Confirmed" is kept in NVS, so a confirmed
rabbit does not show its colours at each start. A rejected key is refused
at the handshake: the bridge then says 3 (no colours), and the third
refusal leads to a new exchange and new colours.

## 3. The session: TLS 1.3 on the key

main/psk.c and `main/conn.c`. Every connection the PIC opens to its server
(port 80: the poll `/vl/<lang>/p3.jsp`, a sound `/vl/v1/snd`, its own image
`/vl/v1/fw`) is made by the bridge to the Terrier's TLS port (5223) instead:

- TLS 1.3 only, external PSK = HKDF-SHA-256(salt "nabaztag tls v1", the
  key, info "nabtls psk"), identity = the MAC in lower-case hex: the
  Terrier's `kx.tls_psk`.
- **psk_dhe_ke only** (an X25519 share): psk_ke is not built into the image.
- No certificate on that port: the key is the proof, both ways.
- **One handshake a request** (decided, for now), as the PIC's HTTP/1.0:
  handshake, the PIC's bytes as they are, the answer back through `R`. The
  Terrier's port already takes one HTTP request in a session (a Naboot's
  bc.jsp). Whether a session is kept open for several requests is to be
  settled with the bench's numbers (step 4); the PIC's side would not
  change.
- The end of an answer is the Terrier's **close_notify**. A connection cut
  without it reads as broken (`LINK_RESET`), not ended, so nobody on the
  path chooses where a sound or an image stops.
- The PIC's code does not change for this: same requests, same frames.

## 4. What the Terrier's core needs

One grouped core change, **deployed before any bridge that runs the
exchange is released** (before it, `hw=v1reborn` was unknown to kx.jsp:
the row would have been taken for a v2's, and nothing answered a poll on
the TLS port). Deployed on 2026-12-22, before Lazare was adopted.

1. **kx.jsp**: `hw=v1reborn` marks the row a v1 (`hw: v1`, so every page
   and service of a v1 applies) with `v1_reborn: true`; never `unmark`.
   The exchange is v3 (`v=3`, then `c=3`), which the Terrier already
   speaks for Naboot and already carries `hw=` through; for this kind of
   rabbit v1 and v2 are refused, as the bridge never asks for them.
2. **The TLS port, for a row marked so**: an HTTP request is served whether
   the key is confirmed or pending (today: confirmed only), never XMPP.
   Allowed there: `/vl/<lang>/p3.jsp`, `/vl/v1/snd`, `/vl/v1/fw`,
   `/vl/kx.jsp?s=1`; each for the MAC the handshake proved (`sn`/`m` must
   equal it, else 403).
3. **Held**: while the key is pending the poll's answer is the poll
   interval and what pairing needs (the spoken code), nothing else; no
   sound, no service, no update.
4. **The poll itself stays the site's** (decided; `nabv1.py` is not in
   the core): the core hands the request to the site with the proved MAC
   and the key's state, so a v1 change does not restart the core. Nothing
   changes for the bridge.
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
- a downgrade: neither side falls back to the clear, and the bridge takes
  no exchange older than v3;
- somebody in the middle of the adoption itself, even with a certificate
  the bundle accepts or with HTTPS unticked: the exchange is
  commit-then-reveal, so they get one try in 32,768 at making both sets of
  colours agree, and the owner sees the failed one.

Not covered:

- **A v1 without the bridge** (the Prism card, Violet's or our firmware):
  open or WEP Wi-Fi, HTTP in the clear, no key. Nothing here changes it,
  and the Terrier goes on answering it in the clear.
- **Hands on the rabbit**: the key is in the C3's flash in the clear (as a
  Karotz's file); a USB cable reads it or writes any firmware. NVS
  encryption needs an eFuse key, burnt once and for good: not done
  (decided), since nothing here may keep an owner from going back.
- An owner who confirms colours that differ, or without looking.
- The bridge's set-up access point is open (part two, "The bridge's firmware", "Setting up").
- The PIC's own image is still vouched for by its per-rabbit HMAC key,
  which since 0.4.0 only its bridge uses, after it checked the image's two
  signatures (section 6).

## 6. Updates and restart, from the rabbit's page (0.4.0)

Until 0.4.0 the bridge took an image from its own page only, on the access
point's side; the PIC's images were signed by the Terrier with a key per
rabbit that somebody typed on its host; and nothing restarted a v1 but its
plug (Clara, 2026-12-22: "il manque la tuile de màj OTA du firmware ? et le
bouton pour le redémarrer ?"). Every update stays the owner's click, and an
older version can always be chosen (no anti-rollback).

**Both firmwares are signed twice by the release workflow**, Ed25519 and
ML-DSA-65, each with a pair of keys of its own (Bao and the CI's `release`
environment; `../keys/bridge_pubkey.h` and `../keys/reborn_pubkey.h`) and a
domain of its own (`nabaztag v1-bridge image 1`, `nabaztag v1-reborn image
1`), so that a signature of one is none of the other twice over. **The
bridge checks both**, its own images with the bridge's pair and the PIC's
with the PIC's (Clara: "signé comme le pont, deux clés, pas la clé HMAC par
lapin"; 2026-12-23: "des clés dédiées"). The first cut signed both with the
bridge's pair, a domain each: that pair leaked would have signed PIC
firmware too, and could not be replaced for one without the other. A bridge
built without the PIC's public keys refuses every PIC image.

Why the bridge and not the PIC, measured on the PIC18LF6525:

| | the PIC has | a check needs |
|---|---|---|
| boot block (the loader, written by a PICkit only) | 8,192 B, 8,144 used by SHA-256 + HMAC | Ed25519 alone is several times that on an 8-bit core; ML-DSA-65 tens of KB |
| RAM | 3,968 B in all (the loader uses 1,408) | one ML-DSA-65 signature is 3,309 B, its public key 1,952 B; the two checks take 43 KB of stack on the C3 |
| time | 10 MIPS, no multiplier wider than 8x8 | the C3 checks both in under a second |

On the bridge the check was there already for its own images (`sig.c`):
the PIC's costs it no new signature code, and 2,032 B of flash for its own
pair, 1,984 of them the two public keys. Measured in the proof's build
(QEMU, v1-bridge-update-proof.sh): this whole section is +8,544 B of flash
(835,632 to 844,176 B, 57% of the slot free); a 28 KB PIC image fetched and
checked in 0.97 s of the bridge's clock; the check's task uses 43 of its
56 KB of stack for that second; the heap's low mark while the image is kept
and checked is 90 KB (175 KB without). On the PIC: +342 B (27,630 to
27,972 B, `K` and frame 1A; before the choreography loop of the same day).

**The bridge asks; the Terrier never pushes** (`main/upd.c`). Inside its
session on the adoption key, on the path the core already hands to the site
for a proven MAC (so the core does not change), and only once the key is
confirmed:

    GET /vl/v1/fw?sn=<mac>&bo=<version>[&bf=<version>.<why>]
                          [&pb=<the PIC's board>][&ph=<version>][&pf=<version>.<why>]
        -> "none" | "restart" | "update <version> <bytes>" | "pic <version> <bytes>"
    GET /vl/v1/fw?sn=<mac>&bi=<version>              -> the bridge's signed image (NBS1, as the page's)
    GET /vl/v1/fw?sn=<mac>&pi=<version>&pb=<board>   -> the PIC's (NBS1, the PIC's domain)

It asks 20 s after its Wi-Fi came up, every ten minutes, when the PIC tells
its key (so: after each start of the PIC), and when the MQTT ring's payload
starts with `b` (`main/push.c`; the ring still carries no order, only
"ask": whoever could publish it gains a question, nothing more).

- **update**: the image is fetched through the same reader as the page's
  (`ota_take`): both signatures checked before the slot is chosen, the
  bootloader back to the old image if the new one does not hold 30 s. The
  session is not what vouches for the image: a Terrier that served anything
  else would be refused as anybody. What failed is said at the next
  question (`bf=`: 1 download, 2 signature, 3 not an image, 4 it did not
  stay up and the bootloader came back; the version tried is kept in NVS,
  `upd/tried`, until the new image has run its 30 s), and a version that
  failed is not fetched again before a restart.
- **pic**: the bridge fetches the PIC's signed image into RAM, checks both
  signatures, then that the image says this board and that version; says
  it holds it (`ph=`) or why not (`pf=`, as `bf=`). The Terrier offers the
  PIC that version (frame 10) only once the bridge holds it. The PIC then
  asks for its image as it always did (`GET /vl/v1/fw?`), and **the bridge
  answers that request itself** (`conn.c`): never forwarded, 404 when it
  holds nothing. The copy is freed when the PIC starts again.
- **the PIC's key**: the loader takes an image only under the HMAC of the
  32 bytes in its data EEPROM (v1-native/DESIGN.md 7), and cannot be
  changed without a PICkit. That key no longer leaves the rabbit: the PIC
  tells it to the bridge at each start (`K`: the board, the key; line
  version 5; not while the EEPROM is blank), the bridge keeps it in RAM
  and makes the loader's HMAC for the image it checked. It is the last
  link inside the rabbit, on the wire between two chips; what decides is
  the two signatures. The Terrier needs no key of any rabbit: `set-key`
  is not used for a Reborn any more.
- A PIC that told no key is a build from before: its request goes out as
  before, to a Terrier that holds its key or to a 404. That is how such
  a PIC (Lazare's of 2026-12-22, v30) gets its first image that says `K`,
  with no PICkit: tools/v1-reborn-first-ota-proof.sh.
- **restart**: the bridge restarts 3 s later. The PIC is told apart, by
  frame 1A in its poll's answer (`cp=` bit 20), and restarts after that
  poll, never before its third answered one (a Terrier that said it with
  every answer would still leave it two polls each time).

What this changes in section 5: a Terrier that is taken can no longer give
a Reborn's PIC an image (it could, for every rabbit whose key it held), nor
its bridge one. Left as before: hands on the rabbit (the wire between the
two chips carries the PIC's key at each start; a PICkit or a USB cable
writes anything).

Proven in QEMU and the v1 emulator (docs/RUNBOOK.md, "A v1 Reborn's
updates"): tools/v1-bridge-update-proof.sh, tools/v1-reborn-update-proof.sh,
tools/v1-reborn-release-proof.sh. Not proven together: the PIC's firmware
taking an image from the bridge's image (the bridge's answer is compared
byte for byte with what the PIC's loader takes in the emulator, each on
its side). Not on an ESP32-C3: the heap while an image is kept or written
with the MQTT session up, the restart itself (QEMU's warm restart is not
the chip's: the proof's build stops and is started again), and the PIC and
the bridge restarting together on a rabbit.

## 6. A serial number typed after a first adoption

A bridge starts under its own MAC and adopts at the PIC's first poll. Its
owner may then type the label's serial number on the page (to keep a
rabbit already adopted under it): for the Terrier that is another rabbit,
and the first one stayed, nobody's, on a pending key nobody would ever
confirm (Lazare, 2026-12-22: adopted as the bridge's MAC at 21:14:58, as
the label's number at 21:15:55; the first row was deleted by hand).

- **The bridge** (`main/kx.c`): when a new key replaces one agreed under
  another serial number that its owner never confirmed, the old one is
  kept apart in NVS (`was`). Once the new serial number has its key, the
  bridge says so inside a session on it (`main/conn.c`, `tell_moved`),
  between the PIC's connections:

      GET /vl/p3.jsp?m=<new>&was=<old>&wt=<64 hex>

  `wt` = HMAC-SHA-256(the old serial number's adoption key, "nabv1 moved"
  || old (6 bytes) || new (6 bytes)). On the poll's path because that is
  what the Terrier's core already hands to its site: nothing changes in
  the core. Any HTTP answer ends it (`gone` or `kept`) and `was` is
  erased; no session or a cut answer, and it is said again a minute later.
  A key the bridge knows confirmed is never kept apart: nothing is said
  of that rabbit.
- **The Terrier's site** (its `nabv1.py`, `bridge_moved`): the old row goes,
  with its key, its pairing codes, its events and its queued sound, only
  if it is a v1 Reborn **nobody owns**, its key is **pending**, and the tag
  is that key's. Anything else is `kept`, one answer for every reason.
- **Why a proof**: a serial number is printed on a label and sent in the
  clear by every v1 without a bridge. Named alone (`was=` with no tag, or
  a `bm=` in the exchange), anyone could make a rabbit that waits for its
  owner vanish with its adoption code. The old key is known to the bridge
  that agreed it and to the Terrier, nobody else; and even that bridge
  cannot drop a rabbit somebody adopted or confirmed.
- **Not covered**: a bridge released before this (it says nothing), one
  whose NVS was erased between the two serial numbers, and a new serial
  number that never gets a key (409: the Terrier holds one for it). Their
  first row stays until an operator removes it.

Proven in QEMU by the emulator's tools/v1-bridge-portal-proof.sh (cases
`moved` and `stays`, docs/RUNBOOK.md), and on the Terrier by its own
tests, fed the bridge's request. Not on an ESP32.

## Steps

1. **The exchange (v3), the key in NVS, the session** in the bridge:
   proven in QEMU by the emulator's tools/v1-reborn-kx-proof.sh
   (docs/RUNBOOK.md), with OpenSSL's primitives and with the Terrier's own
   `kx.py`. Not on an ESP32, not against a running Terrier.
2. **The colours**: `S` version 3 and the state request in the bridge
   (the same proof, case `state`), the PIC's LEDs in the v1 emulator
   (tools/v1-reborn-colours-proof.sh), and the two together, the PIC's
   firmware on the line of the bridge's image
   (tools/v1-reborn-rabbit-proof.sh): the LEDs show the colours the
   warren holds for the page, and go when the owner confirms. Not on a
   rabbit, where orange is to be looked at, nor the LEDs' order against
   the page's drawing of a v1.
3. The Terrier's core (section 4): deployed 2026-12-22. Then a bridge
   release.
4. On the bench and on Lazare: handshake time on a real C3, the poll's
   pace with a handshake each.

## Decided (2026-12-22)

1. **Adoption v3 for the Reborn**, as Naboot's `kx_commit` (section 1):
   the colours are worth their 15 bits even against a forged certificate.
2. **Orange by dot correction** (`leds_dc`), the page's palette unchanged
   (section 2).
3. **The poll behind the TLS port is the site's**, handed over by the core
   (section 4, 4).
4. **One handshake a request** for now; kept sessions to be settled with
   the bench's numbers (section 3).
5. **No NVS encryption by eFuse**: irreversible, and the rule is never to
   keep an owner from going back. Listed as not covered (section 5).

# Part two: the hardware, the line and the bridge

Moved here from README.md on 2026-12-23, so that the README stays the
owner's quick start. Paths are relative to this directory.

Why the Wi-Fi leaves the PIC: the v1's card (Prism 2.5) knows WEP and open
networks, and WPA2 does not fit beside the rest in the PIC18LF6525
(measured: +9,440 B for 530 B free). So the ESP32-C3 on the rabbit's
serial header does the whole network (WPA2, WPA3, DHCP, DNS, TCP, TLS),
the PIC keeps the rabbit (its poll of the Terrier, the sounds, the lights,
the ears, its own updates) and asks the bridge for a connection when it
wants one.

## The rabbit's free pins

Read on Violet's schematic of this very board ("LAPIN LOW COST", 1 December
2005, PIC 18LF6525: `../vendor/newbaztag/doc/schematics/schematics-630159.pdf`),
and J3 confirmed on Lazare on 2026-12-22 (its numbering reads 4 to 1 seen
from the front):

| header | pin | net | PIC |
|---|---|---|---|
| J3 "UART", 4 pins, above J2 | 1 | 3.3v | |
| | 2 | GND | |
| | 3 | RX, through R38 (100 Ω) | RC7/RX1, pin 32 |
| | 4 | TX, through R37 (100 Ω) | RC6/TX1, pin 31 |
| J2 "PROG", 5 pins (the PICkit) | 1 | MCLR | pin 7 |
| | 2 | 3.3v | |
| | 3 | GND | |
| | 4 | PGD | RB7, pin 37 |
| | 5 | PGC | RB6, pin 38 |

- **J3 is the PIC's hardware UART1**, with the supply beside it: the bridge
  goes there, four wires, and the PIC needs no bit-banging. The 100 Ω in
  series are already what one puts between two 3.3 V parts.
- **J2 stays the PICkit's.** RB6 and RB7 go nowhere else on the board, so
  they could carry a clocked, bit-banged bus (the PIC clocking on RB6, data
  on RB7); but a PICkit drives both lines and puts up to 13 V on MCLR, so
  the bridge would have to be unplugged for every flash (or held in reset
  behind series resistors, and never anywhere near MCLR), and the PIC would
  pay for the bit-banging in flash and in time. With J3 there, nothing
  justifies it: bridge on J3, PICkit on J2, both at once.
- The PIC's second UART (RG1/TX2, RG2/RX2, pins 4 and 5) is not routed
  anywhere: 0.5 mm pins of the TQFP, not a place to solder.
- Everything on the board is 3.3 V (an LF part): no level shifting.

### Power

`ALIM_8V_1A` → two 1N4001 → "7v" → three more 1N4001 → REG1, an
LM1117DT-3.3 (800 mA) → 3.3v, with 47 µF on it. That rail feeds the PIC, the
serial flash and **the PCMCIA card**, whose transmit peaks are of the same
order as an ESP32-C3's (about 350 mA at full power). So the bridge takes the
card's place on the rail as well as on the network: **card out, bridge in**,
not both. Lazare runs its bridge on J3 with no capacitor (2026-12-22). The
bridge's start reason reaches the Terrier in its polls (event `v1_bridge_boot`):
a brownout there is the sign the rail sags. If it does, the fallback is a
small 3.3 V buck module fed from the 7v net, and J3 pin 1 left unconnected.

## The line

115,200 baud, 8N1. The PIC asks, the bridge answers, and never speaks
otherwise: the PIC's firmware has no interrupts, and reads its port only
while it waits for an answer.

    PIC → bridge   01 seq cmd len payload… crc16
    bridge → PIC   02 seq sta len payload… crc16

CRC-16/CCITT-FALSE over seq…payload, high byte first; at most 240 bytes of
payload. No answer within 300 ms, or a wrong CRC: the PIC sends the same
frame again, same seq, three times in all. The bridge answers a seq it has
already served with the answer it kept, without doing the thing again: a
read's bytes are not lost, a write is not sent twice. A frame whose bytes
stop for 50 ms is dropped. The PIC's log is on the same wire: whatever is
outside a frame is log, kept by the bridge and shown on its page (the v1
never had a log one could read).

| cmd | | answer |
|---|---|---|
| `S` | state | sta 0 Wi-Fi up, 1 joining, 2 waiting to be set up; payload: the serial number (6), the protocol's version, the signal (dBm), and since version 2 the Terrier's ring (bit 0 rung since the last `S`, bit 1 its session up), since version 3 the adoption key (its state, its colours), since version 4 twelve bytes of the bridge's own state (below) |
| `O` | open: flags (bit 0: TLS), port (2), the server's name | at once; the connection is made behind |
| `W` | write | 0, or why not |
| `R` | read, at most payload[0] bytes | sta 0 open (the payload may be empty), 1 connecting, 2 closed by the server, 3 failed, 4 broken, 5 no Wi-Fi |
| `C` | close | |
| `P` | open the set-up access point | |
| `N` | the server's name set on the bridge's page (since 0.3.0) | the name, no NUL: the page's, or `terrier.cyberloutre.fr` when the owner named none (since 2026-12-22: an empty one left the PIC on its build's `p.nabaztag.com`); empty only from an older bridge, and then the PIC keeps its own. The PIC asks `N` each time the bridge comes up: at its start, and again after the bridge restarted or lost its Wi-Fi |
| `K` | the PIC's image key, at each start of the bridge or the PIC (line version 5, bridge 0.4.0; never while the EEPROM is blank) | the board (1: 25 or 27), the key (32) | status 0; kept in RAM: the loader's HMAC for an image the bridge checked, both signatures (REBORN.md 6) |

The code of the bridge's side is `main/link.c`, with no ESP32 in it: the v1
emulator compiles the same file (`../emulator/v1/esp.c`). The PIC's side is
`../v1-native/src/app/esp.c`.

## The PIC's side

`make LINK=esp` in `../v1-native`: `../v1-native/src/app/esp.c` replaces the card's driver,
and `../v1-native/src/app/net.c` loses ARP, IP, ICMP, UDP, DHCP, DNS and TCP; the poll, the
answer's frames and the two downloads are the same code as with the card.
Measured on the 18LF6525 (application: 40,960 B):

| build | flash | RAM |
|---|---|---|
| card (`make`) | 40,840 B | 2,368 B |
| bridge (`make LINK=esp`) | 24,894 B | 2,182 B |

15,946 B of flash come back (measured 2026-12-21, the ring included). The
card build is unchanged by the bridge's work.

The rabbit's serial number, the MAC it gives the Terrier, is the bridge's
to keep: its own MAC, or the old card's typed into its page, so the rabbit
stays the same rabbit for the Terrier.

## The bridge's firmware

ESP-IDF v5.4.1, for the ESP32-C3, built in a container (Rocky):

    ./build.sh          # out/v1-bridge.bin and what goes with it

- **Wi-Fi**: WPA2 or WPA3 (SAE, both ways to the password element), DHCP,
  DNS, all the ESP32's own.
- **Setting up, no PICkit**: with no network known, the bridge opens the
  access point `Nabaztag-xxxx`; a phone that joins it is taken to the page
  (network, passphrase, serial number, HTTPS). Later: unplug the rabbit,
  plug it in again holding its head button, and the access point is back
  for ten minutes. It is open (the rabbit has no screen for a password),
  which is why it is never opened without that button once a network is
  known, and why a network that does not answer is retried, not replaced.
- **HTTPS**: the rabbit's firmware speaks HTTP on port 80; the bridge sends
  the same requests in TLS on 443, checked against the IDF's certificate
  bundle. On by default since 0.2.0 (2026-12-21; before, only when ticked);
  the page can still untick it. The PIC is the same either way.
- **The bridge's own updates**: a signed image (`v1-bridge.signed`, in
  `out` after a build with the keys) sent from the page, on the access
  point's side only (the house's network can read the page, not change
  anything); two slots, and the bootloader returns to the old image if the
  new one does not hold 30 s. The first flash is by USB:
  `sh ../v1-c3/c3.sh flash reborn` (Python only, Mac or Linux or Pi; the
  local out/ or the release), or `./flash.sh out` (esptool in a container).

  Since 0.2.0 an image is taken only signed twice, Ed25519 and ML-DSA-65
  (FIPS 204), both over `nabaztag v1-bridge image 1\n` and the image's
  SHA-256, both checked before the slot is chosen (`main/ota.c`,
  `main/sig.c`; the Karotz client's scheme, Clara: "hybride
  post-quantique"). Before, any image was taken: whoever was near the open
  set-up access point held the bridge. `tools/sign-bridge.py` makes the
  keys (`keys`), signs (`sign`) and checks (`verify`); the public halves
  are built in from `../keys/bridge_pubkey.h`, the private ones never enter
  the repository: they are secrets of the `release` environment and in Bao
  (`apollo/nabaztag/v1-bridge-keys`). The PIC's images have a pair of their
  own (`keys-pic`, `../keys/reborn_pubkey.h`, section 6): the bridge's
  keys sign none. A release: bump `BRIDGE_VERSION` in
  `main/bridge.h`, push the tag `v1-bridge-<version>`; the workflow
  `release-v1-bridge` builds, signs and leaves a draft release. A USB cable still writes anything: the owner's, by hand.
- **Updates and restart from the Terrier's page** (0.4.0; section 6,
  `main/upd.c`): the bridge asks the Terrier what is wanted of it, inside
  its session on the adoption key, and takes from there the same signed
  image as from its page, checked the same way; restarts when asked; and
  checks the PIC's images, signed twice as its own but with their own pair of keys, before the PIC is
  given them (the PIC cannot). Releases are picked up by the
  Terrier from GitHub (`v1-bridge-<version>` here, `v1-reborn-<N>` for the
  PIC: `release-v1-reborn`), and installed only on the owner's click.
- **The adoption key and the session** (0.3.0, not released; design in
  section 1 above): at the PIC's first connection the bridge agrees a key with
  the Terrier (`/vl/kx.jsp`, X25519 + ML-KEM-768, `v=3`, `hw=v1reborn`:
  Naboot's adoption v3, where the Terrier commits to its nonce before it
  sees the rabbit's, `main/kx.c`), keeps it in NVS, and from then on
  makes every connection the PIC opens to its server inside TLS 1.3 on that
  key (`main/psk.c`: psk_dhe_ke only, identity = the serial number, the
  Terrier's port 5223), never in the clear again. A server that does not
  know kx.jsp (404) is spoken to as before. **Not to be released before
  the Terrier's core answers a v1 on that port** (section 4); it does
  since 2026-12-22, and Lazare runs this bridge from `main`.
- **The colours** (section 2): the answer to `S` says the key's state
  and its colours (`LINK_VERSION` 3, twelve bytes; an older PIC reads its
  nine), and a PIC that knows shows them on the rabbit's five LEDs while
  the key waits for its owner. Meanwhile the bridge asks the Terrier,
  inside a session on the key, whether the owner answered (`/vl/kx.jsp?s=1`,
  once after each start, every 10 s while pending, never beside one of the
  PIC's connections); "confirmed" is kept in NVS.
- **The pages** (`main/portal.c`) are Naboot's set-up pages for a v1: the
  same style sheets, taken from `../pages` at build time
  (`tools/mkstyle.py`), the same sections, in French or in English as the
  browser asks. From the access point: the networks heard with what
  protects each (WPA3, WPA2/WPA3, WPA2; WEP, WPA and 802.1X named as not
  supported), or a typed name; the passphrase with its "show" button;
  under "Advanced" the server, HTTPS, a fixed address (IP, mask, gateway,
  DNS) in place of DHCP, a proxy, the serial number; a page for the
  bridge's own update; "saved" and "error" pages. From either side, to
  read only: the Wi-Fi's state, the adoption key's (none, waiting for its
  owner, confirmed, refused: never the key, never its colours, which the
  rabbit's LEDs alone show), the ring's, the line's counters, the PIC's
  log.
- **What the bridge says of itself** (`LINK_VERSION` 4, `main/main.c`
  `h_tel`): twelve bytes at the end of the `S` answer, which the PIC does
  not read and sends on to the Terrier in every poll (`bt=`, after the
  signal): their format (1), the bridge's version, the Wi-Fi channel, the
  times the Wi-Fi was lost since the start, the minutes since the start,
  why it started (`esp_reset_reason`), the line's frames with a wrong CRC,
  its repeated commands, the connections that failed. So the rabbit's page
  on the Terrier can say how its Wi-Fi is doing, where until now only the
  bridge's own page could. An older PIC reads its twelve bytes of `S` and
  nothing changes for it.
- **mDNS** (`main/mdns.c`, 2026-12-22). The bridge says its own name on
  the house's network, "nabaztag-xxxx.local" (the xxxx of its access
  point's name), as Naboot says "naboot.local": unasked when the network
  comes up and every minute, and in answer to a question for it; so its
  page is found without looking for an address on the router. And a server
  named "something.local" (a Home Assistant add-on's) is found there too:
  lwIP asks the group for a name that ends in ".local", and for no other.
  The Terrier's name is never asked there; a ".local" server is the
  house's, and whoever is on the house's network can answer for it, as for
  any name the router serves (untick HTTPS for it: it has no certificate
  of the bundle's). The adoption key's session is checked by the key
  whatever answered.
- **The server** set on the page is told to the PIC (`N`), which opens it
  and names it in its requests in place of its own.
- **The server and the proxy need the head button**, as on Naboot since
  its review of 2026-12-20: they change only while the access point is one
  the PIC asked for (`P`: three presses on the head button, or the button
  held at power-on), not one the
  bridge opened by itself for want of a network. Anybody can join an open
  access point; only somebody with the rabbit in hand can aim it at
  another server. Switching the proxy off asks nothing.
- **The proxy** (an HTTP proxy's address and port) carries only what is
  not the Terrier's, as Naboot's never carries its pinned host: the
  exchange (`kx.jsp`), the session on the key, the key's state and the
  ring go straight, always. What is left for it is a server that has no
  `kx.jsp`: in the clear, the PIC's request with its server named in full
  (`GET http://host:port/...`); with HTTPS, a `CONNECT` tunnel and the
  handshake inside it, checked against the bundle as without a proxy.

QEMU's ESP32 has no Wi-Fi: its radio, its scan and its access point have
not run. Its pages have, on its Ethernet (below).

## Proven in the emulator

`../emulator/tools/v1-esp32-proof.sh` (PASS on 2026-12-03): the native
firmware built with `LINK=esp`, on the emulated 18LF6525, its UART1 timed
at 115,200 with the real part's two-byte receiver, the bridge's `link.c`
on the other end with this machine's sockets to a warren:

- polls answered through the bridge; a 12 kB sound fetched, written to the
  serial flash and played, its CRC the file's at the three places the
  firmware takes it, the OKI's bytes the file's; no receive overrun;
- the same with an answer lost, an answer with a bit flipped and a command
  with a bit flipped, all during the download;
- the Wi-Fi gone for 25 s: the polls stop and come back;
- the bridge answering in 40 ms instead of 2: no repeat;
- the PIC's own update to v31 through the bridge, the loader's 9600 baud
  on the line in the middle;
- the card build still polls through the emulated card.

`../emulator/tools/v1-reborn-kx-proof.sh` (PASS on 2026-12-22): the
bridge's real image in Espressif's QEMU for the C3, its network QEMU's
Ethernet (`main/proof_net.c`) since that QEMU has no Wi-Fi, a script as the
PIC on its UART, and a warren that answers kx.jsp and the TLS port with the
Terrier's bytes (OpenSSL's ML-KEM-768 and TLS 1.3, or with `--terrier
<checkout>` the Terrier's own `kx.py`):

- no key: the exchange (adoption v3), the same colours on both sides, the key in NVS,
  the PIC's poll inside TLS 1.3 on it, held while the key is pending;
- `S` tells the PIC pending and the colours; the key's state is asked
  inside the session; the owner confirms: `S` says confirmed, and nothing
  is asked again; a refused key and no key are told too;
- confirmed: the poll answered in full; a 12 kB sound read through the
  line, its SHA-256 the warren's;
- a sound cut with no close_notify reads as broken, not ended;
- after a power cut the key is kept and nothing is asked again;
- a rejected key: three refusals, then a new exchange and other colours;
- a key the warren kept and the bridge lost (409), a ciphertext changed on
  the way, and a warren that refuses: never a poll in the clear;
- an offer without a commitment (v2's, which lets the colours be ground)
  and a revealed nonce that is not the committed one: no key kept;
- a server with no kx.jsp: polls as before.

Measured there: 18 kB of stack for the exchange (ML-KEM-768's
encapsulation; its task has 32 kB), 5 kB of heap. The real image (with
the Wi-Fi and the ring) is 1,107,360 B (1,083,760 B before the
set-up pages of 2026-12-22, + 23,600 B). QEMU's times are not the
chip's: none is given.

`../emulator/tools/v1-bridge-portal-proof.sh` (PASS on 2026-12-23): the
same image in the same QEMU, its pages asked over HTTP, port 8080 standing
for the access point's side (the address test itself is not run there)
and a list for the scan:

- the pages in French and in English, Naboot's style sheets byte for
  byte, its sections in its order; a network's name escaped;
- each field saved and read back after a cold start: a typed network, one
  picked in the list, the passphrase (in NVS, never in a page), the serial
  number (`S` gives it to the PIC), HTTPS, a fixed address (set at the
  next start, the pages and a poll answered through it), the server (`N`
  gives it to the PIC), the proxy;
- a save, an image or the upgrade page from the house's side: 403;
  malformed forms: 400, nothing saved;
- a new server or a proxy with no `P` from the PIC: 403; after `P`: saved;
- with the proxy set: a server with no kx.jsp is polled through it; a
  Terrier's exchange, session and key state never are (the proof's proxy
  writes down everything it is asked); with HTTPS it is asked for a tunnel
  and sees a handshake begin;
- the pages say the key waits, then that it is confirmed, and hold
  neither the key nor a colour;
- a rabbit adopted under one serial number, then another typed on the
  page (section 6): adopted again, and the Terrier is told inside the
  new session with the first key's HMAC, once, so that it drops the first
  rabbit's pending key (`moved`); once the owner confirmed, nothing is
  said of that rabbit (`stays`).

`../emulator/tools/v1-bridge-portal-shots.sh` puts each page beside
Naboot's, at a phone's width and a desktop's.

`../emulator/tools/v1-ring-proof.sh` (PASS on 2026-12-21): the Terrier's
ring (below) modelled by `--esp-ring-at`. Without a session the firmware
polls every 10 s as before; with one, every 30 s, and a ring at 40 s makes
a poll start 7 ms later, also with an answer lost and one corrupted.

## The Terrier's ring

The PIC polls the Terrier every 10 s: it cannot hold a session (about 4 KB
of RAM, no TLS). The bridge can (`main/push.c`, version 0.3.0): it keeps
one MQTT session in TLS 1.3 with the Terrier's broker (port 8883, the
V4's), subscribed to `v1/<serial>/ring`. When something waits for the
rabbit (a sound, asleep or awake, the ears, the base's colour) the Terrier
publishes there; the ring carries nothing. The PIC, idle, asks `S` four
times a second while the session is up (every 5 s otherwise), sees the
ring in the answer's ninth byte and polls at once; with the session up it
polls every 30 s instead of 10. What it receives is the same poll answer
as ever. No session (no account, no broker, an old bridge): it polls as
before.

The account, asked for by the bridge alone: `POST /api/device/v1/claim`
with a code of its own, then `/api/device/v1/token` every 5 s until the
token comes. Granted at once when the claim comes from the address the
rabbit polled from in the last ten minutes (the bridge carries those
polls: same house); otherwise the owner accepts it on the rabbit's page,
which also shows whether the session is up and can forget the bridge. The
token lets `v1/<serial>/ring` in and `v1/<serial>/state` out, nothing
else. The Terrier's name is the one the PIC connects to, kept in NVS. The
bridge's page shows the session's state. The Terrier's side is its
v1push module (private repository).

## On the bench, before the rabbit is opened

What the emulator cannot show is the ESP32's own radio, pages and update.
The bench shows them with nothing but the board on a USB cable: the bench
image carries the PIC's line on the USB port, and the emulator's PIC (the
native firmware built `LINK=esp`) speaks it from this machine.

1. Build both images, on a machine with podman (the dev VM, or here):

       ./build.sh                                 # out/: the rabbit's
       ./build.sh --bench <LAN address>:28199     # out-bench/: the bench's

   `<LAN address>`: this machine's, as the house's Wi-Fi reaches it (the
   bench image sends every connection there, whatever name the PIC asks).
2. Plug the board (USB-C, a data cable), then `./flash.sh out-bench`. It
   appears as `/dev/ttyACM0`; the user needs the group `dialout`. If esptool
   does not reach it: hold BOOT, press RESET, release BOOT, run again.
3. A laptop (it has the file to send; a phone for step 4 only) joins the
   open network `Nabaztag-xxxx`; the page opens (or
   http://192.168.4.1). First the update, while the access point is open
   (with a network known it opens only at the rabbit's head button): send
   out-bench/v1-bridge.bin (the bench build's output, not in git) from the page; the board restarts, the
   access point comes back, the page still answers 30 s later (the image
   kept, not rolled back).
4. Then the house's network, its passphrase, any serial number. The bridge
   restarts on that network; its page (`nabaztag-xxxx.local` since
   2026-12-22, or its address in the router's DHCP list), from the
   house's network, shows
   the Wi-Fi's state, the signal and, once the bench has run, the line's
   counters and the PIC's log.
   A wrong passphrase is retried for ever and the access point does not
   come back (that needs the rabbit's head button): erase the settings,
   `podman run --rm --device /dev/ttyACM0 --group-add keep-groups
   --security-opt label=disable docker.io/library/python:3.13-alpine sh -c
   'pip install -q esptool==4.8.1 && esptool.py --chip esp32c3 --port
   /dev/ttyACM0 erase_region 0x9000 0x6000'`, and start step 3 again.
5. `../emulator/tools/v1-esp32-bench.sh` (the firewall: `sudo firewall-cmd
   --add-port=28199/tcp`, gone at the next reload). PASS: polls and a
   sound over the real radio, its CRC checked at three places.
6. Then `./flash.sh out` (the rabbit's image: the line back on GPIO6/7),
   and the board goes to the rabbit.

The emulator's side of the bench is proven without an ESP32:
`../emulator/tools/v1-esp32-tty-proof.sh` puts the bridge's own `link.c`
on a pseudo-terminal (`../emulator/tools/pty-bridge.c`) in its place.

The boards sold as "ESP32-C3 SuperMini" (2 x 8 pins, USB-C, 4 MB in the
chip: ESP32-C3FH4) have GPIO6 and GPIO7 on their header; GPIO8 is their
blue LED and GPIO9 their BOOT button, both left alone here. Their antenna
is a small ceramic one: the signal shows on the page, worth reading once
the board is in the rabbit's head.

## To measure on the rabbit, before anything is soldered

On Lazare (2026-12-22): 1 measured, 5 done. 4, the rail under load, is
not measured yet.

1. **Which end of J3 is pin 1.** Measured on Lazare (2026-12-22, Clara):
   seen from the front, the numbering is reversed: it starts at 4 and goes
   down to 1. On 2026-11-22, with Violet's 1.4b
   (`../v1-serial/README.md`), "pin 4" was high with short dips and "pin 3"
   low all the time: that is also what 3.3 V and GND look like, read from
   the other end. With a meter: pin 2 has continuity to the adapter's
   negative, pin 1 is at 3.3 V.
2. **That J3 pin 4 is the PIC's TX**: with the native firmware flashed,
   `../v1-serial/listen.sh` must show its log at 9600 baud (`nabv1 native`…).
   This is the one check that says the schematic is this board.
3. R37 and R38: about 100 Ω between J3 pins 4 and 3 and the PIC's pins 31
   and 32 (or simply: the log is readable).
4. The 3.3 V rail under load, card out, bridge in and transmitting: 3.2 V
   or more at the bridge's 3V3 pin, and REG1 not too hot to touch. REG1's
   input should be 4.5 V or more.
5. Then the PIC is flashed (PICkit, J2) with the `LINK=esp` build, once;
   after that both the PIC and the bridge update without a cable.
