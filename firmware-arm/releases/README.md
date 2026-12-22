# Naboot — shipped releases

> **Note (2026-11-08):** every image here was rebuilt. Two defects made signed
> flashing impossible until tonight: the signature covered the obfuscated
> `.sim` payload while the rabbit verifies the plain image, and — the blocking
> one — `crypto_sign_open` was called with one buffer as both input and output,
> so `verifySig` never once returned 1. Both are fixed, and these builds carry
> the fix plus the radio repairs of the same evening. A rabbit running an
> older build cannot install any of this over the air; it needs the recovery
> bytecode the warren now serves, or JTAG.

> **Note (2026-12-13):** every image in `archive/` now carries the second
> signature (SLH-DSA, `../signing/resign-slh.sh`, workflow `resign-slh`) after
> its Ed25519 one, so a rabbit on 1.2.1.7 or later can go back to it; the
> image itself is unchanged and older bootloaders read the first signature
> only. The sha256 below are those of the twice-signed files.

> **Flashing is done at your own risk** — no warranty, no liability. A failed
> flash can leave the rabbit unable to re-enter config mode, recoverable only
> over JTAG. See [`../docs/RECOVERY.md`](../docs/RECOVERY.md). Flashing is optional: a
> stock rabbit works fine with the Home Assistant add-on.

This folder holds the firmware we ship: the hardware-verified release the
community downloads (1.2.1.8). Every earlier release, and the old `minimal`
rescue build, is in `archive/`. Each is reproducible and signed. Test / dev /
experimental builds stay out of git (see `../.gitignore`).

## `naboot-1.2.1.8.signed.sim` — the release

| | |
|---|---|
| **Hardware** | Nabaztag:tag v2 (2006 — mic + RFID) |
| **Build mode** | `naboot-1.2.1.8` (`firmware-arm/apply-mods.py`), built from main and signed by the release workflow (run 50991681456) |
| **Firmware version** | `1.2.1.8` |
| **Size** | 123 692 of 126 976 bytes |
| **Signature** | Ed25519 (`../keys/signing_pubkey.h`) and SLH-DSA-SHAKE-128s (`../keys/slh_pubkey.h`); older bootloaders read the first only |
| **sha256** | `d29e6a99dafacecdc3628c0bd3523e05106b21397de2d7d3dfb8f22318fea3ad` (the `.sim`); the plain image is `63d88ef9e188…` |

**What changed since 1.2.1.7:**

- Forward secrecy for the session with the Terrier: each session draws a
  fresh X25519 share (`psk_dhe`), so a key taken later cannot open a
  recorded session; RSA certificates dropped (`no_rsa`).
- Adoption v3: the Terrier commits to its nonce before the rabbit sends its
  own, so a party in the middle can no longer grind the five colours
  (`kx_commit`).
- The image's Ed25519 signature is checked in place, without a copy
  (`verify_inplace`); 3,392 bytes won back (`tweetnacl_small_consts`,
  `small_mem`, `poly_arm`, `shared_zero32`, `aes_one_schedule`,
  `rate_tables`); 12 and 18 Mb/s sent at their own rate (`rate_12_18`).
- A proxy needs a press of the head; the pinned host never goes through
  it; the owner's unlock ends with the boot (2026-12-20 review).

**On a rabbit (2026-12-22):** Nabazprout took this image over the air from
Le Terrier at 08:01, signature checked, flashed without error, back in its
TLS 1.3 session at 08:02; the Terrier reads the same sha256 and the CI's
build mark (2612220635). This is the image it runs, not a rebuild.
Emulator, the same day: XMPP session (one challenge, one answer, a sound),
adoption v3 against the Terrier's image (14 checks: a wrong reveal and a
v2-only server refused), and the update from 1.2.1.7 in the session. A
local build of main differs from the CI's in its two build-mark bytes only.

`naboot-1.2.1.7-slh` is archived below.

## `archive/naboot-1.2.1.7-slh.signed.sim` — archived (the previous release)

| | |
|---|---|
| **Hardware** | Nabaztag:tag v2 (2006 — mic + RFID) |
| **Build mode** | `naboot-1.2.1.7-slh` (`firmware-arm/apply-mods.py`), built and signed by the release workflow (run 48744003174) |
| **Firmware version** | `1.2.1.7` |
| **Size** | 126 964 of 126 976 bytes |
| **Signature** | Ed25519 (`../keys/signing_pubkey.h`) and SLH-DSA-SHAKE-128s (`../keys/slh_pubkey.h`); older bootloaders read the first only |
| **sha256** | `2855c535b5a559e770e503ab0d7b8f3f711aa394fa85b8ddf3c26a7ab957e4b2` (the `.sim`); the plain image is `8fabc9ddb936…` |

**What changed since 1.2.1.4:**

- Every image is flashed only if both signatures hold: Ed25519 and
  SLH-DSA-SHAKE-128s (FIPS 205, post-quantum) (1.2.1.7: `verify_slh`).
- Post-quantum adoption: X25519 + ML-KEM-768, the rabbit only
  encapsulates; a rabbit adopted with X25519 alone renews its key once,
  by itself (1.2.1.6: `adoption_pq`).
- On a network with several access points under one name, the rabbit tries
  the next one when one declines it (1.2.1.5: `bss_fallback`).

**On a rabbit (2026-12-11):** Nabazprout took this image over the air from
Le Terrier at 12:03, both signatures checked, flashed without error, and
runs it since; its key was renewed post-quantum. This is the image it runs,
not a rebuild. Emulator proofs: RUNBOOK, Naboot 1.2.1.7 and 1.2.1.6.

`naboot-1.2.1.4` is archived below.

## `archive/naboot-1.2.1.4.signed.sim` — archived (the previous release)

| | |
|---|---|
| **Hardware** | Nabaztag:tag v2 (2006 — mic + RFID) |
| **Build mode** | `naboot-1.2.1.4` (`firmware-arm/apply-mods.py`) |
| **Firmware version** | `1.2.1.4` |
| **Build mark** | `z=2611230928` |
| **Size** | 118 768 of 126 976 bytes |
| **Signature** | Ed25519, by the Naboot project key (`../keys/signing_pubkey.h`) |
| **sha256** | `59574a074a253350adbff13c2aef6f1b9dde83e40fb8e2825991e115f15c71ab` (the `.sim`); the plain image is `79a7d0c961ad…` |

**What changed since 1.2.1.2:**

- Three short presses of the head open config mode, on its server or
  offline, without unplugging (1.2.1.3: `triple_press`, `config_boot`; online,
  the runtime calls `configBoot` when the warren says the firmware has it).
- Config mode closes by itself: ten minutes with nobody on the setup page and
  the rabbit restarts as an unplug would (1.2.1.4: `config_timeout`).

**On a rabbit (2026-11-23):** Monsieur Lapin on 1.2.1.3: three presses opened
config mode, and a double click woke it from sleep. Nabazprout and Monsieur
Lapin took 1.2.1.4 over the air inside their sessions at 10:40 and 10:41 and
came back alone; on 1.2.1.4, the access point opened by three presses
closed by itself after ten minutes (Clara). Emulator: `../emulator/tools/config-idle.sh` (closes at
626 s; a phone on the page keeps it open; the 1.2.1.3 control stays open).
This is the image they run, not a rebuild.

`naboot-1.2.1.2` was archived below at the time.

## `archive/naboot-1.2.1.2.signed.sim` — archived (the previous release)

| | |
|---|---|
| **Hardware** | Nabaztag:tag v2 (2006 — mic + RFID) |
| **Build mode** | `naboot-1.2.1.2` (`firmware-arm/apply-mods.py`) |
| **Firmware version** | `1.2.1.2` |
| **Build mark** | `z=2611210631` |
| **Size** | 118 344 of 126 976 bytes |
| **Signature** | Ed25519, by the Naboot project key (`../keys/signing_pubkey.h`) |
| **sha256** | `b0e24bd2103589a6db21aee48174d34b44d45171f93458c33826db078cb8dfff` (the `.sim`); the plain image is `6799df98bba2…` |

**What changed since 1.2.1.0 (issue #163):**

- The replies of the WPA2 handshake declare the length they carry. They
  declared 28 bytes more: hostapd lets that through, a Livebox 4 does not
  (`eapol_exact_body`).
- An access point offering WPA and WPA2 together (a MikroTik in
  `wpa-psk,wpa2-psk`) is scanned as WPA2. It was taken for WPA, then refused
  as WPA or skipped as WPA2 (`scan_prefers_rsn`).
- Two counters on the Wi-Fi diagnostic line, `m` and `n`: messages 1 and 3
  of the handshake received (`eapol_diag`).

**On a rabbit:** Lapinou, behind a Livebox 4 (1.2.1.1, 2026-11-20 23:39)
and a MikroTik in WPA+WPA2 (this image, 2026-11-21 12:20), both joined at
the first try; neither ever had. Emulator: `../emulator/scenarios/vm/livebox-wpa2-strict-eapol.txt`
and `../emulator/scenarios/mikrotik-wpa-wpa2.txt` fail without the steps and pass with
them. This is the image Lapinou ran, not a rebuild.

`naboot-1.2.1.0` is archived below.

## `archive/naboot-1.2.1.0.signed.sim` — archived (the previous release)

| | |
|---|---|
| **Hardware** | Nabaztag:tag v2 (2006 — mic + RFID) |
| **Build mode** | `naboot-1.2.1.0` (`firmware-arm/apply-mods.py`) |
| **Firmware version** | `1.2.1.0` |
| **Build mark** | `z=2611201305` |
| **Size** | 118 288 of 126 976 bytes |
| **Signature** | Ed25519, by the Naboot project key (`../keys/signing_pubkey.h`) |
| **sha256** | `c0856e4180d271500471fc744b960e1e4977676f4ba2e36f81c55e27e8e65948` (the `.sim`); the plain image is `3e8751a18153…` |

**What changed since 1.2.0.1:**

- A reset sends the rabbit back to the Terrier, not to Violet's old server;
  the config page offers the Terrier or an empty field.
- A press of the head, then a minute, to change the server from the config
  page without unplugging.
- No server: the belly and nose blink purple instead of the Wi-Fi amber.
- Config mode is a captive portal: a phone opens the setup page by itself.
- A stopped USB host restarts the rabbit after 5 s (reset reason 5) instead
  of leaving it amber until the mains.
- Wi-Fi telemetry with each session, and a failed boot keeps one diagnostic
  line in flash, shown on the config page and sent with the next boot.
- The fixes of the 2026-11-18 review (`../docs/SECURITY-FINDINGS-2026-11.md`),
  and the XMPP bind bug they first caused, caught by its proof.
- Room: gzipped pages, unreachable code pruned, the crypto at `-Os`,
  ChaCha20-only TLS.

**On a rabbit (2026-11-20, Nabazprout):** four updates inside the session,
three installed at the first try and came back alone in 72 to 81 s; one,
sent from the JTAG test image, was dropped before the signature check and
installed when sent again. After each update the first Wi-Fi attempt fails
at 29 s and the next one succeeds: under study for 1.2.1.1.


## `archive/naboot-1.2.0.1.signed.sim` — archived (the previous release)

| | |
|---|---|
| **Hardware** | Nabaztag:tag v2 (2006 — mic + RFID) |
| **Build mode** | `naboot-1.2.0.1` (`firmware-arm/apply-mods.py`): 1.2.0.0 with `kx_report` |
| **Firmware version** | `1.2.0.1` |
| **Build mark** | `z=2611132047` |
| **Size** | 126 952 of 126 976 bytes |
| **Signature** | Ed25519, by the Naboot project key (`../keys/signing_pubkey.h`) |
| **sha256** | `519958997985bbb83817bf96c9880d74c2dd9729246f4de5750ad149ef003fe9` (the `.sim`); the plain image is `9fb7be88acda…` |

**Why:** a rabbit flashed straight to 1.2.0.0 never got its adoption key
(Bunny, 2026-11-13). Its key exchange runs over HTTPS since 1.2.0.0, and on
the real ARM7 that takes 18 s, against the 10 s it was given, once per boot;
it then booted without a key, in silence. The emulator could not see it: its
clock does not charge the crypto.

**What changed:** the exchange waits up to 60 s and tries twice, and the boot
URL says how it went (`&k=`: 0 the rabbit already has its key, 1 no entropy,
2 no answer in time, 3 the request failed, 4 not a key, 5 a key; `&kt=` the
seconds it took), so a stuck adoption tells a firmware bug from an owner's
slip.

**On a rabbit (2026-11-13 22:03):** flashed from the config page, its
configuration wiped, it ran the exchange over HTTPS in 18 s (`k=5&kt=18`),
showed its colours, and booted with the confirmed key.

`naboot-1.2.0.0` is archived below.

## `archive/naboot-1.2.0.0.signed.sim` — archived (the previous release)

| | |
|---|---|
| **Hardware** | Nabaztag:tag v2 (2006 — mic + RFID) |
| **Build mode** | `naboot-1.2.0.0` (`firmware-arm/apply-mods.py`): 1.0.0.3, plus the fixes of the 2026-11 security review and the safer flash writer (first shipped as the 1.1.0.0 beta, see `../docs/SECURITY-FINDINGS-2026-11.md`), HTTPS with the certificate checked (`tls_certs`), the first boot over HTTPS, and the owner's way out (`owner_unlock`). **No WEP.** |
| **Firmware version** | `1.2.0.0` (the boot URL says `v=1.2.0.0`) |
| **Size** | 126 696 of 126 976 bytes |
| **Signature** | Ed25519, by the Naboot project key (`../keys/signing_pubkey.h`) |
| **sha256** | `fb26f171ba61510e85aa…` (the `.sim`); the plain image, `naboot-1.2.0.0.bin` on the GitHub release, is `ea1187fed55f…` |

What it brings:

- **The first boot over HTTPS.** Before the adoption key exists, the rabbit
  fetches its bytecode on port 443 and checks the Terrier's chain against one
  root built into the firmware (ISRG Root X2), no fallback to plain HTTP.
  Certificates are refused if they expired before the build date.
- **Updates from GitHub** (held back since 2026-11-13: it failed on the first real rabbit; updates go through the warren). A Terrier can send the rabbit to this release's
  `.bin`: the rabbit downloads it over HTTPS itself and checks our signature,
  which comes with the order, before it writes a byte.
- **Sounds and streams from any `https://` URL**, the certificate checked.
- **The owner's way out.** Start the rabbit with its head pressed, press it
  again while the image is sent, and it accepts one we did not sign: you can always
  leave Naboot for another firmware. Without the button, only our signature.

**In the emulator:** the HTTPS first boot (and the real Terrier's four-certificate
chain, checked by the same C code on the host), the owner's way out with and
without the button, the GitHub update, and the upgrade to this image from the
stock Violet firmware (config page), from a stock rabbit adopted on the
Terrier (over the air), and from 1.0.0.3 (inside the session).

**On a rabbit (2026-11-13):** installed over the air on 1.0.0.3 at 15:07; it
plays `https://` streams and fetches its runtime over TLS.

`naboot-1.0.0.3` is archived below: flash it back if this one gives you trouble.

## `archive/naboot-1.0.0.3.signed.sim` — archived (the previous release)

| | |
|---|---|
| **Hardware** | Nabaztag:tag v2 (2006 — mic + RFID) |
| **Build mode** | `naboot-1.0.0.3` (`firmware-arm/apply-mods.py`): 1.0.0.2, with the WPA3 password exchange (SAE hunting-and-pecking) in constant time — the same work whatever the password, so its timing says nothing about it |
| **Firmware version** | `1.0.0.3` (the boot URL says `v=1.0.0.3`) |
| **Size** | 123 564 of 126 976 bytes |
| **Signature** | Ed25519, by the Naboot project key (pubkey embedded in the firmware: `../keys/signing_pubkey.h`) |
| **sha256** | `b7324ce48cc5373356748b9bfecd39180d7b5a8ea877529c5eb60a530a7e9fed` |

**Measured before it was flashed** (`../tools/cost/ct.sh`, qemu-arm, the
firmware's own sources and flags): the password element costs 161 060 360
instructions whether the first point is found at round 1 or at round 12
(167 150 792 against 167 065 465 before), and decompressing a valid or an
invalid x differs by one instruction, outside the crypto. Instructions, not
cycles: the ARM7TDMI multiplier still finishes early on small operands.

**In the emulator:** every Wi-Fi scenario (35 of 35), and the whole rabbit
booting three times against a Terrier image — pending key, confirmed key with
the warren vanishing under the TLS session (back in 49 s later), then
`bc.jsp` over TLS.

**Installed over the air (2026-11-10 16:56):** this exact file, sent by the
warren to a rabbit running 1.0.0.2. It restarted by itself, announced
`v=1.0.0.3` with `r=3.0.3.3.3.0`, fetched its bytecode inside TLS 1.3 and
opened its XMPP session over TLS 11 s later.

**H2E is still beta**, and everything said under 1.0.0.2 below about WPA3 →
WPA2 holds.

`naboot-1.0.0.2` below stays as the previous release: flash it back if this
one gives you trouble.

## `archive/naboot-1.1.0.0-beta.signed.sim` — archived (a beta, never the release)

| | |
|---|---|
| **Status** | Archived 2026-11-13. A beta that only Nabazprout ran; never offered to everyone. Its fixes are all in 1.2.0.0. |
| **Hardware** | Nabaztag:tag v2 (2006 — mic + RFID) |
| **Build mode** | `naboot-1.1.0.0` (`firmware-arm/apply-mods.py`): 1.0.0.3 with the fixes of the 2026-11 security review, the safer flash writer and 15 KB of dead code removed. **No WEP.** |
| **Firmware version** | `1.1.0.0` |
| **Build mark** | `z=2611121004` |
| **Size** | 112 572 of 126 976 bytes (14 404 free) |
| **Signature** | Ed25519, by the Naboot project key (`../keys/signing_pubkey.h`) |
| **sha256** | `0b74780f092f7a2c5bf8363753608c76de0318c9e499119c4b70d124c503d0cf` |

## `archive/naboot-1.0.0.2.signed.sim` — archived (the previous release)

| | |
|---|---|
| **Hardware** | Nabaztag:tag v2 (2006 — mic + RFID) |
| **Build mode** | `naboot-1.0.0.2` (`firmware-arm/apply-mods.py`): everything in 1.0.0.0, plus an entropy pool behind every SAE, adoption and TLS secret; no plaintext data on a protected link; the four-way handshake hardened (no new pairwise key from a forged message 1, bounded MIC length, no group-key reinstall, no pairwise TKIP); a WPA3 network stays WPA3 (no downgrade to WPA2); SAE hash-to-element (H2E, **beta**); and `bc.jsp` over TLS 1.3 for a rabbit whose adoption key is confirmed |
| **Firmware version** | `1.0.0.2` (the boot URL says `v=1.0.0.2`) |
| **Size** | 123 420 of 126 976 bytes |
| **Signature** | Ed25519, by the Naboot project key (pubkey embedded in the firmware: `../keys/signing_pubkey.h`) |
| **sha256** | `8bfbb511af7f8433db1f3d72a76bed8ea814d3dd57f3751396c19a4ff9d2f629` |

**Installed over the air (2026-11-09 15:05):** this exact file, sent by the
warren to a rabbit running 1.0.0.1. It restarted by itself and, on that very
first boot, fetched its bytecode inside a TLS 1.3 session on port 5223
(`r=3.0.2.2.2.0`), accepted it, and opened its XMPP session over TLS 18 s
later. Earlier the same day the 1.0.0.1 part of it (with H2E) associated over
WPA3 on a UniFi access point that offers H2E: the access point answered with
status 126, hash-to-element.

**H2E is beta:** it has joined an access point that offers H2E next to
hunting-and-pecking, never yet one set to H2E-only. If yours is, please say
whether the rabbit joins.

**Behaviour to know:** once a rabbit has joined a network over WPA3, it refuses
that network over WPA2. If WPA3 is turned off there, it stays orange until its
Wi-Fi settings are saved again in config mode (see the main README,
*Troubleshooting*).

**Which way in:** as for 1.0.0.0 below — the warren's update button from
1.0.0.0, `naboot-stable` or `naboot-minimal` of 2026-11-08, the config page
from a stock rabbit; an older Naboot needs a replug first, for the recovery
bytecode.

`naboot-1.0.0.0` below is the release before it.

## `archive/naboot-1.0.0.0.signed.sim` — archived

| | |
|---|---|
| **Hardware** | Nabaztag:tag v2 (2006 — mic + RFID) |
| **Build mode** | `naboot-1.0.0.0` (`firmware-arm/apply-mods.py`): WPA3-SAE (WPA3-only and WPA2/WPA3 transition; H2E-only access points are not supported), the adoption key and its five belly colours, HMAC-signed bytecode, XMPP over TLS 1.3 PSK, binary OTA, crash report in the boot URL, self-recovery when the access point forgets the rabbit, live JTAG telemetry |
| **Firmware version** | `1.0.0.0` (the boot URL says `v=1.0.0.0`) |
| **Size** | 118 344 of 126 976 bytes |
| **Signature** | Ed25519, by the Naboot project key (pubkey embedded in the firmware: `../keys/signing_pubkey.h`) |
| **sha256** | `335d052ce50436304e71f5d6dd77a3211e2837127d30e35fb5c6cefe038c9f6c` |

**Installed over the air (2026-11-08 23:47):** this exact file, sent by the
warren as bytes to a rabbit running the `lean-wpa3-tls` build. It verified,
wrote, restarted by itself — no unplugging — announced `v=1.0.0.0` with
`r=3.0.1.1.1.0` (one signature check, passed; one flash write, no error),
and opened its XMPP session over TLS 1.3 eleven seconds later.

**From the config page.** Measured in the whole-rabbit emulator
(`../emulator/scenarios/vm/config-upload.txt`): uploaded through the config
page of `naboot-stable` and of the stock bootloader (0.0.0.10 and 0.0.0.13
bytecode), it reaches `flashFirmware` with the heap at most at 66 %. The
config page holds the image about three times, where the old hex OTA path
held it six times and could not take an image this size.

**Which way in.**
- A stock rabbit, or one on `naboot-stable`/`naboot-minimal` of 2026-11-08:
  the config page (blue mode), or the warren's update button.
- A rabbit on a Naboot build from before 2026-11-08: its signature check
  never passes, on the config page too. Unplug and replug it — the warren
  then serves it the recovery bytecode — and use the update button.

1.1.0.0 (a beta), 1.0.0.2, 1.0.0.0, `naboot-stable` (0.0.0.13) and `naboot-lean-wpa2` (the same
file as stable under another name) are **archived** (2026-11-13) in
[`archive/`](archive/): no longer offered, kept so a rabbit can still be
rolled back to them. Every new rabbit goes to 1.0.0.3.

**The rule:** this folder holds the release, nothing else. When a release
ships, the one before it moves to `archive/` in the same change.

`naboot-minimal` is archived too (2026-11-13): it never ran on a rabbit, it
predates the fixes of 2026-11-08 (a rabbit on it cannot take an update from
the Terrier), and since 1.0.0.0 the setup page takes any signed image, so a
rabbit that misbehaves is flashed again with the release itself. A rabbit
whose bootloader no longer answers is a JTAG case, minimal or not.

## `archive/naboot-stable.signed.sim` — archived

| | |
|---|---|
| **Hardware** | Nabaztag:tag v2 (2006 — mic + RFID) |
| **Build mode** | `lean` (modernized config UI + Ed25519-gated OTA + mDNS announcer **and resolver** + `--gc-sections`, with the surgical `.bss`/audio-FIFO fix) |
| **Firmware version** | `0.0.0.13` |
| **Signature** | Ed25519, by the Naboot project key (pubkey embedded in the firmware: `../keys/signing_pubkey.h`) |
| **sha256** | `6a45816aea74403de7f594ce46998b897f38a2664a8dd47bdc50be804b9b2fdc` |

**Installed over the air (2026-11-08 14:09):** this exact file was sent by
the warren to a rabbit running the previous lean build, downloaded in a
second, verified, written, and the rabbit came back 54 s later announcing
`&z=2611081305&s=1` — the mark of *this* image, not of the one that had been
in flash. The warren logged `boot URL changed across the flash … confirmed
running`. First OTA to install in five months.

**Which images it can be installed from.** Only from a build dated
2026-11-08 or later. Every earlier `lean`/`full` resets inside `verifySig`:
the Ed25519 check of a 107 KB image is ~248 million instructions, one
opcode, and the 2.09 s watchdog is fed only between opcodes. Earlier
images also refuse signed uploads from the config page (the
`crypto_sign_open` alias bug). A rabbit on one of those leaves it through
the recovery bytecode the warren serves it, or over JTAG — see
`../docs/RECOVERY.md`. Three firmware fixes make this build installable *from*:
`verify_wdt` (the signature check feeds the watchdog), the `OPverifySig`
operands re-read after the allocation that can move them, and
`sign_open_alias`.

**Correction to what this section used to claim.** It said a signed OTA had
been flashed over the air and recovered cleanly, on 2026-06-21. That was not
true, and could not have been: `verifySig` has never returned 1 on any
rabbit, because the firmware's wrapper passed one buffer as both the input and
the output of `crypto_sign_open` (`b8f6dd1`). Every signed image was refused,
in silence, by every rabbit with a signature gate — which is why five months
of flashes reported success and wrote nothing. The June image is gone from
this folder for that reason: a rabbit flashed with it could never be updated
over the air again. `minimal` is the parachute.

If the first belly light is still orange a minute after it reboots, unplug it, wait ten seconds, plug it back in. Since the 2026-11-08 builds this is the exception: an over-the-air install was watched end to end that day and the rabbit came back on its own, 54 s after the download, with nobody at the plug. Earlier builds leave the 2006 radio asleep after the post-flash reset and need the mains every time.

## `archive/naboot-lean-wpa2.signed.sim` — archived (lean + the WPA2 group-key fix)

> Byte-identical to `naboot-stable.signed.sim` as of 2026-11-08: the WPA2
> group-key fix is in `lean`, so stable *is* this build. Two names, one
> file, kept so existing links still resolve.

| | |
|---|---|
| **Size** | 215 970 bytes (`Nab.bin` 107 904) |
| **sha256** | `6a45816aea74403de7f594ce46998b897f38a2664a8dd47bdc50be804b9b2fdc` |
| **Build mode** | `lean` (`apply-mods.py`) + `firmware-arm/patches/wpa2-scanned-ciphers.patch` |
| **Built from** | nabgcc `2c05b53f` (wpa2 HEAD) + uplg/nabgcc's `aes128.c` and `eapol_install_msg3_gtk` (MIT, `upstream/UPLG-LICENSE`) |

**What it fixes.** Upstream's `aes128.c` is an empty stub, so on a WPA2/CCMP
network the group key was never decrypted and `eapol_input_msg3()` dropped the
GTK that WPA2 delivers in message 3 — a rabbit deaf to every broadcast and
multicast frame. This build carries a real AES-128, the RFC 3394 unwrap with
its integrity check, and the GTK KDE parser, wired into message 3 and the
group rekey. PR #20 has the full story and the test suite.

**Replaced on 2026-10-27.** This is the build that stops the internal RAM
being laid out by accident, and it closes pacifox's #25 and #27.

Every `.bss.*` is zeroed at boot now. Until this image, `-fdata-sections` gave
each variable its own section, the linker script collected only `*(.bss)`, and
85 sections sat past `__bss_end__` where the startup loop never reached them:
`pmk`, `ptk`, `gtk`, `anonce`, `snonce`, `replay_counter`, the scan cipher
cache. They booted holding whatever the SRAM held at power-on, so whether an
association succeeded was partly a dice roll and every replug re-rolled it.
Collecting them needs somewhere to put 8 KB of pure scratch, so `audioFifoPlay`
and vlog's `buffer_temp` move to a NOLOAD `.extbss` in external RAM, below the
USB pool at `0xD0008000`. Ported from RedoXyde/nabgcc `6303737` (Léonard,
uplg) — his linker script, his section attributes, his save and restore of the
location counter around the ExtRAM section.

The user stack goes from 1 916 to **10 104 bytes** of headroom, which was
finding 1; the newlib heap no longer starts on `counter_timer`, which was
finding 2. Seven radio failures go with it (#25 findings 3, 4 and 5): the 8051
start request is checked, a failed enumeration returns NULL instead of being
reported as success, reception is re-armed after a failed allocation, a USB
error no longer arrives looking like a short frame, the ComRAM leak on every
failed transmit is closed, its busy-loop is bounded, and a transient receive
error no longer kills the radio until the next power cycle.

**Hardware-validated on 2026-10-27** by OTA on a Nabaztag:tag v2: sent
09:14:24, downloaded 245 ms later, and after the power cycle `bc.jsp`
09:21:42, `locate.jsp` 09:21:57, operational 09:22:02 — then a spoken
sentence fetched at 09:22:22 **and heard**, and both MIDI jingles after it,
also heard.

Those last two clauses are the whole reason this image took two attempts. The
first flash, on 2026-10-26, was called mute on the strength of one 119-byte
MIDI jingle that nobody heard — a sound of well under a second, on a build
that had moved the audio FIFO to external RAM, which made the explanation feel
obvious. It was not evidence. Rolled back, then re-flashed and tested properly
against a control: the same sentence through the same path on the previous
image first, so that silence and "I heard it" could be told apart. Both the
MP3 path and the MIDI decoder — separate decoders in the VS1003, and the MIDI
one is what every owner hears at connect — were checked by ear before this
image was offered to anyone else.

The image it replaces, `2f35637bce320d23…`, is kept on the warren as the
rollback.

**Previously replaced on 2026-10-25.** It added the three waits that used to feed the
watchdog while they hung: the two VS1003 DREQ waits and the RT2501 bring-up
loops (#25, #27). A wedged codec or a radio that never reports ready used to
stop the rabbit with nothing left to rescue it, because the waits kept
clearing the watchdog that exists for exactly that.

**Hardware-validated on 2026-10-25** by OTA on a Nabaztag:tag v2: sent
21:42:45, downloaded 384 ms later, and after the power cycle `bc.jsp`
21:45:06, `locate.jsp` 21:45:20, operational — then a sound fetched and
played at 21:49.

Worth being exact about what that validates, since the fix itself cannot be
staged: both failures it addresses need a wedged codec or a radio that will
not come up. So the flash shows that nothing broke — which, given the DREQ
waits sit on the audio path, is the thing most at risk. The fix is only
visible the day one of those happens and the rabbit comes back instead of
staying dark. It is one you hope never to see work.

The image it replaces, `4f400a581ff897d2…`, is kept on the warren as the
rollback.

**Previously replaced on 2026-10-23.** That image carries the cold-state
guards (#30), the EAPOL group-key acknowledgement (#37), the group cipher and
the pairwise rekey (#44), the interpreter's store bounds-check (#47) and the
audio half-duplex fix (#52). It passes all fifteen `preflight.py` checks.

**Hardware-validated on 2026-10-23** on a Nabaztag:tag v2 by OTA: sent
23:10:38, downloaded 384 ms later, and after the power cycle `bc.jsp`
23:12:48, `locate.jsp` 23:13:04, operational 23:13:08 — then a sound pushed
from the warren, fetched, and **heard**.

That last clause is there because the build before it was not. An earlier
attempt included an amplifier change that plays a sound perfectly on the wire
and produces silence in the room; it took a flash to find out, and it is why
"operational" is no longer the bar for calling one of these validated. See
`audio_ampli` in `apply-mods.py`.

The 2026-10-21 image it replaces was `c8148bf9c5560e59…`, validated the same
way minus the sound: sent 13:22:38, operational 13:25:21.

**And the fix actually runs.** An earlier build carried only the group-key
work, which was dormant: the bytecode hands the driver the raw config byte
(`IEEE80211_CRYPT_WPA2 = 0x40`) with **no cipher bits**, so the
`switch(encryption & 0x0F)` selecting the CCMP path hit `default` — and worse,
message 2 installed the pairwise key as **TKIP** on a CCMP network, which
works only because access points tolerate it. `firmware-arm/patches/wpa2-scanned-ciphers.patch`
(uplg's `ieee80211.c` change, verbatim) remembers the cipher suites each AP
advertises in its beacon and fills them in at association time. This image
therefore associates with a correct RSN IE, installs the pairwise key as AES,
and exercises the RFC 3394 group-key unwrap.

**Flashing it — read step 3.**

1. Config mode (hold the head button while plugging in → belly blue) →
   `192.168.0.1` → *firmware upgrade* → upload this file. Or send it over the
   air from the Terrier.
2. Do not unplug during the ~30 s install. The rabbit then reboots by itself.
3. **It comes up with the first belly light blinking orange. That is normal.
   If it is still orange a minute later, unplug it, wait ten seconds, plug it
   back in.** Builds before 2026-11-08 need that every time (their post-flash
   reset leaves the 2006 radio asleep); from the 2026-11-08 builds on, the
   rabbit comes back by itself — measured on an OTA, 54 s download to boot URL.
   Three "failed" flashes in a row were exactly this — including
   `naboot-stable`, the image that had run since June.

**Running ServerlessNabaztag?** You do not need this image. ServerlessNabaztag
is bytecode on top of RedoXyde/nabgcc's `wpa2` C firmware, which has the same
stub. Replace its `src/net/aes128.c` with uplg/nabgcc's (`wpa23-gtk-r2`) and
wire `eapol_install_msg3_gtk` as `apply-mods.py` does here, rebuild, and keep
your bytecode.

## `archive/naboot-minimal.signed.sim` — archived

| | |
|---|---|
| **Hardware** | Nabaztag:tag v2 (2006 — mic + RFID) |
| **Build mode** | `minimal` (rescue / rollback: C side only — TweetNaCl + `nab_sig` + the `OPverifySig` opcode, with `linker_keep`, `audio_fifo_data`, `cold_state`, the EAPOL and interpreter fixes, and `--gc-sections`). `boot.0.0.0.13.mtl` is **byte-identical to vanilla wpa2 HEAD** (`2c05b53f`), so the bootloader UI and the `httpflash` upload flow behave exactly like the stock 2006 firmware. No modernized pages, no signature-gated `httpflash`, no mDNS. |
| **Firmware version** | `0.0.0.13` |
| **Signature** | Ed25519, by the Naboot project key (pubkey embedded in the firmware: `../keys/signing_pubkey.h`) |
| **sha256** | `c824bbd271b6ac5e6d8fbe42d501aece50e70334d3cfaa7da4cc69ede3fe0997` |
| **Built** | 2026-11-08, and it passes `preflight.py` — see below |

**When to use it:** flash this when a build (`lean`/`full`) left the rabbit in a
state where config mode still answers but the modernized UI misbehaves, or when
you simply want back to stock bootloader behavior. It keeps the `verifySig`
opcode in place, so signed OTAs stay possible afterwards. It is **not**
hardware-verified the way `naboot-stable.signed.sim` is — it's the parachute,
built from the same pinned sources. See `../docs/RECOVERY.md`.

**Replaced on 2026-10-23, and why it matters.** The file shipped here until
that date was built on 2026-10-20 from a step list that read

```
vbc,vinterp,stdlib,strip_tweetnacl,makefile,linker_keep,gc_sections
```

`linker_keep` without `audio_fifo_data`, which is the combination that leaves
`play_w` and `play_r` uninitialised in a `.bss.*` section the zero-loop does
not reach. One of them read as garbage is an out-of-bounds load into the audio
FIFO, a Data Abort, and a dead-loop in the vector — the 2026-06-20 brick,
whose trigger was the connection jingle. So the parachute carried the fault it
exists to rescue from. pacifox found it by running `preflight.py` before
flashing anything (#45); nobody flashed one.

The file here now passes every `preflight.py` check. Being a parachute, it is
still a build nobody has put on hardware — but between two unflashed images,
this is the one that is not known to be faulty.

## Flashing it

First flash is from the rabbit's config-mode upload page (hold the head button
on power-up → blue belly → join `Nabaztag-XXXX` → `http://192.168.0.1` →
*firmware upgrade* → upload this file). The simple step-by-step guide lives on
**Le Terrier** (`/naboot`). After this first flash, updates are **OTA** — signed,
over the air, no opening the rabbit again. See `../docs/RECOVERY.md` for the full
flash + recovery procedure and `../docs/BRICK_FORENSICS.md` if anything goes wrong.

## Reproducing it

```sh
# on the dev VM (NEVER build on the HA host) — signing happens locally on the Mac
./build.sh --mode lean --remote <user@dev-vm> --runtime podman
```

```sh
# the minimal rescue build, same way
./build.sh --mode minimal --remote <user@dev-vm> --runtime podman
# → bin/minimal/firmware0.0.0.13.signed.sim, copied here as naboot-minimal.signed.sim
```

The build is deterministic: a fresh rebuild is byte-identical to these files
(same sha256), with the Dockerfile of the release's own commit. Since
2026-12-20 the Dockerfile is Rocky 9 + Arm GNU Toolchain 12.2.Rel1, the
compiler Debian's image repackaged: on a release built with Debian, it gives
the same code at the same addresses, the linker's ARM/Thumb veneers in
another order (naboot-1.2.1.8: 829 of 123,244 bytes);
`firmware-arm/tools/cmp-builds.sh <a/Nab.elf> <b/Nab.elf>` shows that. For
the sha256, the Debian image: `git show <release commit>:firmware-arm/Dockerfile`. Only these two builds — the verified `lean` stable and the
`minimal` rescue — are committed; the other modes (`full`, `max`, `mdns-only`,
`phase8-rom`) build the same way but stay under the ignored `bin/`.
