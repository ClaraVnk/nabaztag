# The per-rabbit key

What it is for: authenticating the bytecode the warren serves (HMAC), then
keying TLS 1.3 on the XMPP connection (PSK only — certificate TLS does not
fit, see `../tools/cost/results-2026-11-08.txt`). Until now everything between
a rabbit and its warren travels in clear and unauthenticated.

## The exchange

One X25519 exchange, once per rabbit, run by the **bootloader** — the code in
flash, which only a signed image can replace. Never by the runtime bytecode:
the warren serves that, unauthenticated until this key exists, so it could
show any colours it liked.

1. The rabbit boots, finds no key in its configuration sector, draws 32
   random bytes and computes its public key (TweetNaCl X25519, 2–8 s; the
   ladder feeds the watchdog, step `x25519_wdt`). The bytes come from the
   entropy pool (`../crypto/nab_rng.h`, step `entropy_pool`), and only once it
   holds 128 bits of credit: `kxBegin` answers nil before that and the
   bootloader asks again on its next pass, for `KX_WAIT` seconds at most.
2. It sends its public key to the warren and receives the warren's.
3. Both sides run `nab_kx_derive` / `kx.derive`: HKDF-SHA-256 over the
   shared secret, salt `nabaztag adoption v1`, info `nabkx ‖ rabbit_pub ‖
   warren_pub`, 36 bytes out. The first 32 are the key. The next 15 bits are
   five colours, 3 bits each.
4. The rabbit stores the key and lights the five colours on its belly. The
   warren's page — HTTPS, behind the owner's login — shows the five colours it
   computed and asks "does the belly show these?".
5. The owner confirms. From then on the warren signs that rabbit's bytecode.

A party in the middle of step 2 ends up with one secret with the rabbit and
another with the warren: the colours differ unless it guessed 1 in 32 768 on
its single try. The spoken adoption code cannot play this role: the rabbit's
voice is audio the warren sends, which that party could replace. The spoken
code stays, to find the rabbit in the warren.

## Rabbits already adopted

No re-adoption. A rabbit without a key runs the exchange by itself on its
first boot with the new firmware; the warren shows the logged-in owner a
banner with the colours. Until the owner confirms, the bytecode is served as
today, without an HMAC. Once confirmed, the HMAC is required for that rabbit.
Later, on a date the project sets, the warren stops serving rabbits without
a key; the announcement mail explains what to do.

## Where the key lives

The configuration sector (`conf.bin`) is 208 bytes for the bootloader, and
the runtime keeps its XMPP password right after it, at 208 ("d" and 12
characters, to 220; `main.mtl`). The key goes past that: key at 224 (32
bytes), flag at 256 ('K' agreed, 'C' confirmed), colours at 257 (5). Once
the bootloader has handed over, the interpreter returns zeros for bytes 224
to 256 to `load`: the key can be used through the HMAC opcode but never read.

The first layout put the key at 208. On Nabazprout, 2026-11-08, the rabbit
then had no password, asked the warren to register, got no answer, and sat
with its belly blue; the emulator's warren speaks no XMPP and could not have
shown it. The warren now answers registration (Terrier), and the key moved.

## TLS on the XMPP connection

Once a rabbit has a confirmed key, its XMPP connection runs inside TLS 1.3
(RFC 8446) keyed from it. The smallest client that interoperates,
`../crypto/nab_tls.c`:

- **One suite**, TLS_AES_128_GCM_SHA256. GCM is the bit-serial GHASH from
  `../tools/cost/`, measured at 849 k instructions per KB, on cmac.c's AES block,
  which the WPA3 modes already link.
- **`psk_ke` only**: no (EC)DHE, so **no forward secrecy** -- whoever obtains
  the adoption key later can read a recorded session. The alternative,
  `psk_dhe_ke`, is one X25519 per connection: 2-8 s on this ARM7 with the
  ladder feeding the watchdog, at every reconnect. What `psk_ke` buys is that
  nobody without the key can read or forge the connection, which today is
  everyone on the path; the key itself never travels. OpenSSL refuses
  `psk_ke` unless told `SSL_OP_ALLOW_NO_DHE_KEX`, which the Terrier sets.
- **Identity** = the rabbit's MAC, twelve hex digits, what the warren keys
  `rabbit_keys` by and what every frame it sends already carries. **PSK** =
  HKDF-SHA-256 of the adoption key, salt `nabaztag tls v1`, info `nabtls psk`
  (`nab_tls_psk`, `kx.tls_psk`): the bytecode's HMAC uses the key itself, TLS
  uses this child, and neither can be turned against the other.
- **max_fragment_length 2^12** (RFC 6066) is asked for and OpenSSL honours
  it, so the receive buffer is one 4 KB record plus one 1460-byte TCP
  segment, 7 KB of external RAM (`.extbss`); nothing lands on the 16 KB
  internal SRAM. A longer record is `record_overflow`.
- Refused with a fatal alert: HelloRetryRequest, a key_share, any other
  suite or version, certificates, KeyUpdate. NewSessionTicket is skipped
  unread; close_notify is sent and understood.

### The seam

The TCP/IP stack and the XMPP client are Metal bytecode (`tcp.mtl`,
`main.mtl`), so TLS cannot sit under the socket. It sits where the XMPP gate
reads and writes it: step `tls_psk` adds five opcodes, numbered after the
adoption ones (158-162 in `lean-wpa3-tls`), and `bytecode/patch_tls.py`
calls them at the three places `main.mtl` touches its socket -- the port in
`XmppTcpOpen`, `XmppTcpSend`, `XmppTcpRead`. Every record, key, secret and
nonce stays in C; the bytecode moves bytes.

| opcode | does |
|---|---|
| `tlsStart id` | the ClientHello record for PSK identity `id`; nil without a key |
| `tlsIn bytes` | feed what the socket read; the next decrypted application record, nil when none is complete |
| `tlsOut bytes` | records for the bytes; with nil, handshake output and alerts waiting to be written |
| `tlsState` | -1 no key, 0 idle, 1 handshake, 2 ready, 3 failed, 4 closed |
| `tlsClose` | close_notify |

### How the rabbit decides

`locate.jsp` adds `xmpp_tls <port>` for a rabbit whose owner confirmed its
key (the Terrier, port 5223 beside 5222) and for no other -- a pending key
would fail the handshake. The bytecode opens that port when the line is
there **and** `tlsState` says the bootloader handed a key over; otherwise the
plain port, as before. Stock bytecodes ignore the line. There is no fallback
from a failed handshake to plain: the gate reconnects, over TLS again.
Whoever can break the handshake can already cut the cable, and the warren
decides per rabbit what it serves; the plain port stays for every rabbit
during the transition.

**The line can be removed.** `locate.jsp` is plain HTTP, and whoever owns a
hop on the path can drop `xmpp_tls` from the answer: the rabbit then opens
the plain port, where the Terrier refuses a confirmed MAC (the rabbit is
offline) -- or where the attacker answers as the warren, in the clear
(audit T6). So the runtime bytecode carries a policy the warren sets and
the HMAC covers. `patch_tls.py` compiles in the literal `xmpp-tls:0`, once;
for a rabbit whose owner confirmed the key, the Terrier flips the digit to
`1` before it signs (`mint.require_tls`, then `sign_bytecode`). With a key
and that digit, `XmppTlsSelect` opens the TLS port whatever `locate.jsp`
said: the port it named when it did, 5223 (`XMPP_TLS_DEFAULT_PORT`) when it
did not, never the plain one. The bytecode an unconfirmed rabbit gets has no
HMAC and keeps the `0`: its pending key would fail the handshake, and
anybody on the path could rewrite it anyway. One build, one file on the
warren's disk; what differs per rabbit is one byte under the signature,
which is why the decision is the warren's and not a second bytecode's: a
second file would have to be served to the right rabbits by the same
Terrier logic and rebuilt in step with the first at every change.

What is left to an attacker on the path, once the owner confirmed: the
host in `xmpp_domain` and the port in `xmpp_tls`. Either rewritten, the
rabbit does a TLS handshake with something that does not hold its key, the
handshake fails (`tlsState` 3), `XmppGateStreamClosed` reconnects, over TLS
again (`XmppTlsSelect` never picks the plain port with the digit at 1) --
for ever, nothing in the clear, which is the DoS the attacker already had
by cutting the cable. The rabbit cannot remember the TLS port across boots
without a flash write, so 5223 is a constant; a warren on another port
names it in `locate.jsp` and loses only this one fallback.

**A rabbit whose key the warren forgets.** The Terrier refuses to replace
a confirmed key (`kx_offer`); an operator who deletes the row by hand, or
points the rabbit at a warren that never knew it, gets a rabbit whose
bootloader (`conf` flag `C`) refuses every bytecode without a valid HMAC
-- it does not get as far as the TLS policy. That was true before this
change and this change adds nothing to it: a confirmed rabbit depends on
its warren holding the key. The way back is the configuration mode's reset
page: head button held at power-up, `http://192.168.0.1/reset` (the
bootloader's `confReset`, any URI starting with `r`), which rewrites the
configuration sector from its defaults -- Wi-Fi, server, key and flag all
gone; the next boot runs a fresh exchange, the owner confirms the colours
again. Saving the Wi-Fi alone (`updateconf`) edits the sector in place and
keeps the key, so a rabbit moved to another network stays adopted. A JTAG
flash of the configuration sector does the same as the reset page. On the
Terrier, `kx_offer` takes a new exchange for a MAC whose key is absent or
rejected and refuses one while a key is pending or confirmed, so a rabbit
reset this way needs its old row deleted or rejected first -- which is the
operator's deliberate act, as it should be: the row is what stops a
stranger from re-adopting someone else's rabbit.

### Proven

Against stacks we did not write, `firmware-arm/tests` (`make tls`):

- `openssl s_server 4.1.0 -tls1_3 -psk -allow_no_dhe_kex -rev` and Python
  3.15's `ssl` with `set_psk_server_callback` (what the Terrier runs, on
  OpenSSL 4.1.0 locally, 3.5.5 in its Rocky 10 container with Python
  3.13.16): handshake, 13 and 9,000 bytes both ways, close_notify exchanged.
- The OpenSSL session recorded (`../tests/session_openssl.dump`) and replayed
  offline by `test_tls.c`: with a fixed random the ClientHello, the Finished,
  the application record and the close_notify come out byte for byte as
  OpenSSL accepted them, at 1460, 7 and 1 bytes per segment; then with a
  flipped Finished, a HelloRetryRequest, another suite, a key_share, a
  flipped application record and a 16,401-byte record, each ends in a fatal
  alert and no plaintext.

Flash: `lean-wpa3-tls` is 117,172 of 126,976 bytes, 9,804 spare
(`lean-wpa3-kx` was 111,764: TLS costs 5,408). The runtime bytecode with
`patch_tls.py` is 107,119 bytes and type-checks with `../tools/mtl_comp.py --check`.

In the emulator, 2026-11-08, against a real Terrier (its container, Python
3.13.16, OpenSSL 3.5.5) on the host, `../emulator/scenarios/vm/xmpp-tls.txt`
under the `lean-wpa3-tls` bootloader, the runtime fetched from the Terrier
each time, `--realtime`:

1. fresh eeprom: kx.jsp agrees a key (pending), colours for a minute,
   bytecode without HMAC, `locate.jsp` names no TLS port; the runtime opens
   port 5222 (15222 there), registers, binds, "ready for commands".
2. the owner confirms (`kx_decide`), same eeprom: bytecode with its HMAC,
   `xmpp_tls` in locate; one connection to the TLS port, the Terrier logs
   `TLS TLSv1.3 with 127.0.0.1, PSK identity 0019db00beef`, and the whole
   XMPP session -- stream, SASL, bind, session -- runs inside it; registered
   and bound.
3. fresh eeprom, same MAC: kx.jsp refuses a new exchange (409), no key;
   `locate.jsp` still says `xmpp_tls`, `tlsState` says -1, the runtime opens
   the plain port; registered and bound.

The run found two bugs on the way: the key sat on the runtime's XMPP
password slot (fixed on main the same evening, #87), and the gate's
hand-off after the handshake compared Metal constructors with `==`, which
never matches -- the handshake completed and the gate timed out two seconds
later, every three seconds.

The TLS policy, 2026-11-09, same bootloader, `../emulator/tools/xmpp-tls-proof.sh`
with `../emulator/tools/locate_strip.py` dropping the `xmpp_tls` line between boot 1
(exchange, pending, plain) and boot 2 (owner confirmed), real Terrier
containers:

- control, Terrier `main` and the production runtime (rebuilt from source,
  byte for byte the deployed `baseline-tls`): boot 2 opens the plain port,
  three times in the run; the Terrier answers `XMPP auth refused ...
  confirmed adoption key: TLS port only` each time. Offline.
- fix, the Terrier of the same date and the runtime with the policy
  (107,199 bytes, the literal once): boot 2 opens 5223 with no line to tell
  it to, `TLS TLSv1.3 with ..., PSK identity 0019db00beef`, bound.
- fix without the attacker: the port `locate.jsp` named, TLS, bound.
- fix with the attacker rewriting `xmpp_tls` to the plain port: four
  ClientHellos to the plain port, no XMPP, no fallback.

## The boot over TLS (Naboot 1.0.0.2)

Until 1.0.0.2 the first request of every boot, `bc.jsp`, went in the clear:
the bytecode carried its HMAC, so nobody could change it, but anyone on the
path could read it and the query that came with it. Step `boot_tls`
(`../boot-mods/boot_tls.mtl`) moves it inside the same TLS 1.3 PSK as XMPP:

- **When:** the configuration says the key is confirmed (flag `C` at 256).
  A rabbit learns that from the HMAC on a bytecode, so the first boot after
  the owner confirms the colours is still plain; the next ones are not.
- **Where:** the warren's TLS port, 5223. The Terrier keeps one listener: after
  the handshake, an HTTP verb as the first bytes goes to its boot handler,
  with the MAC the PSK proved (a different `m=` is refused); anything else is
  XMPP as before. Only `bc.jsp` and `locate.jsp` are answered there.
- **Free context:** the firmware holds one TLS session. At boot the runtime's
  XMPP has not started, so the bootloader uses it and lets it go; the runtime
  starts its own handshake.
- **Records:** the rabbit's receive buffer holds one 4 KB record, so the
  Terrier writes the answer in 1 KB records. The 107 KB runtime comes through
  in about four seconds in the emulator.
- **Fallback:** one attempt per boot. A failed handshake, a closed connection
  or no answer within `BOOT_HTTPTIMEOUT` (10 s) sends this boot to plain
  `bc.jsp`. The bytecode keeps its HMAC either way, so a forced fallback costs
  privacy, not integrity.

Proven in the emulator (`emulator/tools/xmpp-tls-proof.sh --tls-port 5223
--third`, a real Terrier container, three boots): boot 3 logs `HTTP over TLS
… PSK identity 0019db00beef`, the runtime is served inside the session, the
rabbit accepts it and opens XMPP over TLS 4.5 s later. Against a Terrier
without the HTTP side, the GET goes unanswered and the rabbit boots in the
clear 10 s later. The first build sent its identity with colons (the
bootloader's `webmac`); the warren refused it and the fallback hid nothing:
the log said so, and `kx_hex` fixed it.

## What else the rabbit tells the warren, and how

Once the XMPP session runs TLS, what travels inside it is authenticated by
the key; what the runtime still sends over plain HTTP is not. The runtime
(`main.mtl`, built by `bytecode/build-bytecode.sh`) sends these requests of
its own:

| request | when | side effect on the warren | now |
|---|---|---|---|
| `locate.jsp` | boot, before XMPP | none (read; the TLS policy under the HMAC makes it harmless, above) | HTTP |
| `rfid.jsp` | a tag on the reader | **yes**: the owner's mapped action | **inside the session** |
| `record.jsp` (POST, a WAV) | a long press of the head button (`_controlrecord`) | would be | **not sent by a confirmed rabbit**: the long press goes inside the session as `<clic>3</clic>` (`bytecode/patch_btn_in_session.py`, policy `xmpp-btn`); still HTTP on a plain session, not served by the Terrier |
| `itmode.jsp` (start, btn, ear, rfid, reco, done) | interactive mode, entered on a server command the Terrier never sends | would be | HTTP, not served by the Terrier |
| `sendMailXMPP.jsp` | XMPP register/login failure reports | none | HTTP, not served by the Terrier |
| `violet:nabaztag:button`, `violet:nabaztag:ears` | head, ears | yes | XMPP already, so inside TLS since `patch_tls.py` |
| sounds, choreographies, OTA images | commands | none (downloads) | HTTP, out of scope |
| any URL (`CU` command) | a command from the warren | whatever that URL does; the warren chose it | HTTP |
| BOSH (`/http-bind`, POST) | the gate's fallback after three failed TCP opens | the session itself | HTTP, not served by the Terrier |

Stage A, `bytecode/patch_rfid_xmpp.py` (2026-11-09): the one live side
effect moves. `controlrfid` sends the tag as a `<message>` stanza,
`violet:nabaztag:rfid`, the button's shape, through `xmpps_sendStanza` --
when the socket runs TLS (`XmppTlsOn`) and the warren asked for it: the
literal `xmpp-rfid:0`, which the Terrier flips to 1 together with
`xmpp-tls:N`, for a confirmed rabbit, under the HMAC. The Terrier fires the
action for the rabbit whose key opened the session (`tls_mac`), never for a
MAC read out of the stanza, and records at the boot that it told this rabbit
so (`bc_rfid_session`): a plain `rfid.jsp` in that rabbit's name is then
ignored, from any address. Everywhere else `rfid.jsp` goes out as before: no
key, a pending key, a warren without a TLS listener, and a Terrier from
before this change, which never flips the literal and so never receives a
stanza it would drop. A confirmed rabbit on the runtime from before keeps the
address check of the Terrier's `vouch`.

Measured in the emulator, `tools/xmpp-tls-proof.sh --scenario
scenarios/vm/xmpp-rfid.txt` (boot 2, the owner having confirmed; a tag on
the reader from 120 s to 124 s; the directive `at <ms> rfid <16 hex>` and
rabbit-vm's `--port80`, which sends the ping server's connections to the
Terrier's HTTP port, are new), four runs side by side:

- control, the production runtime (`2d1eebe3`, rebuilt byte for byte) and
  the Terrier's `main`: TLS session up, the tag goes out as four
  `GET /vl/rfid.jsp?sn=...&t=d0021a0b0c0d0e0f` (a held tag repeats every
  second) on new plain connections, vouched for by address, action fired.
- fix, the runtime with the patch (`4d711512`, 107,429 bytes, each literal
  once) and the Terrier of this change: four `<message
  from='<mac>@warren.test/idle' to='rfid@xmpp.objects.violet.net/rfid'
  id='16'><rfid xmlns="violet:nabaztag:rfid"><tag>d0021a0b0c0d0e0f</tag>`
  inside the TLS session, `rfid over the session` and the action fired for
  the session's key, no HTTP connection opened for the tag.
- the Terrier of this change with the production runtime: as the control.
- the Terrier's `main` with the new runtime: nothing flips `xmpp-rfid:0`,
  so `rfid.jsp`, vouched for, as the control.

Not yet: the interactive mode, which the Terrier does not serve, and
`record.jsp` for a rabbit on a plain session (a confirmed one sends its long
press inside the session instead, `patch_btn_in_session.py`); an HTTP request an attacker forges in a rabbit's name for them is
answered 404 or 501 today. Stage B would carry them the same way if the
Terrier ever serves them.

## Code

| piece | where | state |
|---|---|---|
| X25519 + HKDF + colours | `../crypto/nab_kx.c`, tests `make kx` | done, against OpenSSL |
| X25519 watchdog | step `x25519_wdt` | done, 509 ticks per multiplication |
| warren side | Terrier: kx.py and its tests | done, same vectors |
| opcodes, key storage, hiding | steps `adoption_kx` | done |
| bootloader flow and belly colours | step `adoption_boot`, `../boot-mods/adoption.mtl` | done, emulator |
| warren endpoint and confirmation page | Terrier | done |
| bytecode HMAC | `kxCheck`, `adoption.mtl`; Terrier `sign_bytecode` | done, emulator |
| TLS 1.3 PSK | `../crypto/nab_tls.c`, step `tls_psk`, `bytecode/patch_tls.py`; Terrier xmpp.py | done, OpenSSL and Python ssl; emulator against a real Terrier |
| RFID report inside the session | `bytecode/patch_rfid_xmpp.py`; Terrier xmpp.py, protocol.py | done, emulator against a real Terrier |

## Adoption v2: X25519 + ML-KEM-768 (adoption_pq, 2026-12-04)

Clara, 2026-12-04: "travaille sur le chiffrement post quantique de naboot".
Whoever records an adoption today and breaks X25519 later holds the
rabbit's key, and with it every TLS session and bytecode HMAC after. The
answer is the hybrid exchange the Karotz runs since client 0.1.25 (terrier
#639): both secrets into one HKDF, so the key falls only if both do.

The flash decides who does what. A key pair plus a decapsulation does not
fit in what Naboot 1.2.1.4 leaves; an encapsulation does. So on a v2 the
warren makes a fresh ML-KEM-768 key pair per adoption and the rabbit
encapsulates to it -- the reverse of the Karotz, the same key derivation
(the Terrier's `kx.derive_hybrid`, `nab_kx_derive_hybrid` here):

    GET  kx.jsp?m=<mac>&p=<X25519, 64 hex>&v=2
         <- the warren's X25519 key (64 hex), then its ML-KEM-768
            encapsulation key, 1184 raw bytes
    rabbit: kxEncap ek -> ciphertext; kxFinish -> key + colours
    POST kx.jsp?m=<mac>&c=1, body: the ciphertext (1088 bytes)
         <- "ok": the warren holds the same key (pending, as before)

    ikm  = X25519 secret || ML-KEM secret
    info = "nabkx2" || rabbit pub || warren pub || SHA-256(ek) || SHA-256(ct)
    salt = "nabaztag adoption v2"

- The colours commit to everything both sides saw, the ML-KEM key and
  ciphertext included: a party in the middle still shows the owner two
  different sets.
- The rabbit keeps the key and lights the colours only on "ok". Anything
  else ends the attempt (`&k=6`); no answer is the usual second try.
- An answer that offers ML-KEM is never finished with X25519 alone: a key
  kxEncap refuses (FIPS 203 7.2) makes kxFinish refuse too (`&k=4`).
- A warren before v2 (the Home Assistant add-on) answers 64 hex digits to
  `&v=2` and gets the X25519 exchange it always had.
- Rabbits adopted before keep their key. Renewing it in session, as the
  Karotz does, is the next step.

What it costs, measured (tools/cost `naboot_encaps`, the file the image
links): 4,814 bytes of code, 4.2 M instructions (an X25519 is 50.6 M),
1.6 KB of stack, 45 watchdog ticks with at most 0.65 M instructions
between two. Its 13.4 KB of buffers are a VM string for the call
(`NAB_MLKEM_SCRATCH`), wiped after: 15 KB of stack would not fit the 4 KB
user stack. Keccak is a loop (`nab_keccakf1600`, 476 bytes) instead of
mlkem-native's unrolled 3,596: with it the first image was 532 bytes over
the flash. naboot-1.2.1.4-pq: 125,684 of 126,976 bytes, 1,292 spare (renewal included).

Proofs:

    make -C firmware-arm/tests kx-pq     # nab_mlkem.c + nab_kx_derive_hybrid against OpenSSL
    firmware-arm/emulator/tools/adoption-pq-proof.sh <out> --emulator emu-pq \
        --elf firmware-arm/bin/naboot-1.2.1.4-pq/Nab.elf [--terrier <image>]

### Adoption v3: the warren commits first (kx_commit, 2026-12-20)

The 2026-12-20 review: "A party in the middle ... holds a different secret
with each side, so the colours differ unless it guessed 1 in 32 768 on its
single try" was not true. In v2 the party in the middle answers the
rabbit with its own X25519 and ML-KEM keys and reads the rabbit's
ciphertext: the rabbit's colours are then fixed, and it knows them. It then
asks the warren in the rabbit's name and grinds the ciphertext it sends
until the warren's colours are the same: 32,768 encapsulations on average,
a few seconds (`../tools/kx-grind.py`: three attacks, three matches, after
24,722, 48,502 and 1,658 tries). v1 is the same with its X25519 key. The
owner then confirms two keys that are both the attacker's.

The answer is the commit-then-reveal of the pairing protocols (Bluetooth's
numeric comparison, ZRTP): a nonce from each side in the colours, and the
side that reveals last commits first.

    GET  kx.jsp?m=<mac>&p=<X25519, 64 hex>&v=3
         <- the warren's X25519 key (64 hex), its ML-KEM-768 key (1184),
            C = SHA-256("nabkx3 commit" || Nw), 32 raw bytes
    rabbit: kxEncap ek || C -> ct || Nr; Nr from the entropy pool
    POST kx.jsp?m=<mac>&c=3, body: ct || Nr (1120 bytes)
         <- "ok" || Nw (34 bytes)
    rabbit: kxFinish w || Nw: Nw against C, then the key

    ikm  = X25519 secret || ML-KEM secret
    info = "nabkx3" || rabbit pub || warren pub || SHA-256(ek) || SHA-256(ct) || Nr || Nw
    salt = "nabaztag adoption v3"

Facing the rabbit, the attacker commits to its nonce before it sees Nr;
facing the warren, it sends its ciphertext and nonce before it sees Nw. On
each side its last choice comes before what fixes that side's colours, in
whichever order it plays them: one try in 32,768 (`kx-grind.py`: no match
in 500 attempts each way). A failed try costs it the rabbit's attempt, and
the warren keeps one pending key per rabbit.

- **No downgrade on the rabbit.** An image with kx_commit sends `&v=3` and
  takes only an answer with a commitment: a v2 or v1 answer ends the
  attempt (`&k=4`), a reveal that is not the committed nonce too (`&k=6`),
  and kxFinish derives nothing for a commitment without its reveal
  (`nab_kx_vm.c`, `NAB_KX_COMMIT`). Otherwise the attacker would answer v2
  and grind as before.
- **The warrens first.** Such a rabbit adopts only with a warren that
  speaks v3: the Terrier (`core/kx-commit`) and the add-on 0.21.0. Before
  them it boots without a key, as with a warren that has no kx.jsp. The
  Terrier must be deployed before an image with kx_commit is released, or
  the rabbit's `&v=3` is read as v1 and leaves a pending key behind.
- **Rabbits on an older Naboot** keep adopting with v1/v2, which the
  warrens keep: the released images cannot be changed. Whoever is in the
  middle can still speak v2 to the warren in a v3 rabbit's name and grind
  there; the rabbit then refuses, but the warren holds a pending key the
  owner may confirm. `TERRIER_KX_REQUIRE_COMMIT=1` closes that once every
  Nabaztag:tag can run v3. The Karotz's exchange (it encapsulates to the
  rabbit's key, `e=`) has the same weakness and is not changed here.
- Renewal (kxRenew) is unchanged: authenticated by the old key, no colours.

Cost: naboot-1.2.1.8 with kx_commit is 123,884 bytes (+640; 3,092 left of 126,976). Proofs:

    make -C firmware-arm/tests kx-commit        # nab_kx_derive_commit and the VM flow, against OpenSSL
    python3 firmware-arm/tools/kx-grind.py      # the attack on v2, and on v3
    firmware-arm/emulator/tools/adoption-pq-proof.sh <out> --emulator <emu> --elf <Nab.elf> \
        --modes "commit badreveal v2only on" --v3 [--terrier <image>] [--addon]

### Renewing a key agreed with X25519 alone (kxRenew, 2026-12-05)

A rabbit adopted before v2 keeps a key whose only secret is X25519's:
whoever recorded that exchange and one day breaks X25519 has it. The same
image renews it once, as the Karotz does in its session (karotz.rekey), on
the first boot that finds a confirmed key ('C' at byte 256):

1. `GET kx.jsp?m=<mac>&r=1`: the warren answers a fresh ML-KEM-768 key
   (1184 raw bytes), only for a confirmed key.
2. The rabbit encapsulates, derives the renewed key with the Terrier's
   `kx.derive_rekey` (HKDF, salt "nabaztag rekey v2", the old key and the
   ML-KEM secret in, "nabrekey" with sha256(ek) and sha256(ct) as info),
   and `POST kx.jsp?m=<mac>&c=2` the ciphertext followed by its
   HMAC-SHA-256 under the old key: that HMAC is what says it is this
   rabbit, since the request is in the clear.
3. The warren keeps the renewed key beside the old one (`next_key`) and
   answers HMAC(renewed key, "nabrekey ok"). On that tag, and only then,
   the rabbit writes the renewed key and the flag 'Q' (81).
4. From then on its TLS identity is `<mac>.pq`. The first handshake on it
   proves the renewed key and the Terrier drops the old one.

A lost answer leaves the rabbit on its old key, which the Terrier still
holds; the next boot tries again. A rabbit holding a renewed key says so in
a plain `bc.jsp` with `&k=7`, so that a boot whose TLS failed before the
promotion still gets a bytecode sealed with the key it holds (the first
emulator run looped on a bytecode sealed with the old one). Someone on the path cannot pass a key of
theirs: the renewed key also hashes the old one in, and the tag needs it.
Pending ('K') keys are not renewed: the owner has not confirmed them yet.
Proof: `../tests/test_kx_pq.c` (the Karotz's vector and a whole round
against OpenSSL), the Terrier's test_naboot_hybrid_kx.py (the same
bytes), and the two `renew` boots of `adoption-pq-proof.sh --terrier`.

## Post-quantum: what ML-KEM-768 costs on the rabbit (measured 2026-12-04)

Before any design, the cost on the rabbit's CPU, with the cost harness
(`tools/cost`, cases `mlkem_keygen`, `mlkem_enc`, `mlkem_dec`, each built
with only its side of mlkem-native v2.1.0, `vendor/mlkem-native`, and
checked against terrier/tests/test_mlkem.py's values):

    podman run --rm -v $PWD:/m:Z -w /m -e MLKDEF=-DMLK_CONFIG_SERIAL_FIPS202_ONLY \
      -e OPT=-Os localhost/nab-qemu bash -c "NOSIZES=1 bash run.sh nop x25519 mlkem_enc naboot_encaps"

Code is the linked text less the key/ciphertext blobs that case reads.
The first version of this table subtracted all three blobs, including one
the linker had already dropped, and showed every case 1,088 to 2,400 bytes
smaller than it is; the first image said otherwise (532 bytes over). These
are the corrected numbers.

| Case (serial Keccak) | -O1 code | -O1 instructions | -Os code | -Os instructions |
|---|---|---|---|---|
| key pair | 7 644 | 1 445 097 | 6 604 | 1 364 169 |
| encapsulation | 8 644 | 1 676 816 | 7 588 | 1 537 519 |
| decapsulation | 9 252 | 2 048 055 | 8 060 | 1 884 886 |
| encapsulation, compact Keccak (`naboot_encaps`) | | | 4 814 | 4 185 687 |

So only the encapsulation, with Keccak as a loop, fits; see "Adoption v2"
above for the shape that follows.
