# Naboot — runbook

Every tool in this repository, from a shell. Each section gives the commands
in order, then points at the document that explains them in depth.

Placeholders: `<dev-vm>` is a Linux machine with podman (never the Home
Assistant host: a build there starves it and drops the rabbit), `<pi>` the
JTAG station, `<mac>` a rabbit's twelve hex digits. Container bases are
Alpine or Rocky; every Containerfile lives in the repository.

## 0. What is where

| Path | What |
|---|---|
| `firmware-arm/` | the ARM firmware (Naboot): `build.sh`, `apply-mods.py` (every change, as steps and modes), `crypto/`, `preflight.py` |
| `firmware-arm/releases/` | the shipped release; every earlier image in `archive/` |
| `firmware-arm/signing/` | Ed25519 signing of a `.sim` |
| `firmware-arm/tests/` | host tests of the crypto and protocol code (`make`) |
| `firmware-arm/tools/` | the Metal toolchain: compiler, assembler, disassembler (`run-tests.sh`) |
| `firmware-arm/emulator/` | the rabbit without a rabbit: Wi-Fi scenarios, a whole rabbit (`rabbit-vm`), proofs against a real Terrier |
| `firmware-arm/jtag/` | the JTAG station on a Raspberry Pi |
| `bytecode/` | the runtime bytecode: `build-bytecode.sh` and one `patch_*.py` per change |
| `nabaztag-violet/` | the Home Assistant add-on |

## 1. Building a firmware

```sh
cd firmware-arm
./build.sh --mode naboot-1.2.0.0 --remote <dev-vm> --runtime podman
# -> bin/naboot-1.2.0.0/firmware0.0.0.13.sim (unsigned), Nab.bin, Nab.elf
```

- `--mode` picks the list of steps (`python3 apply-mods.py --help` lists the
  modes; `naboot-X.Y.Z.W` are the releases).
- The build runs on the remote, in `firmware-arm/Dockerfile`. Only the build
  context goes there, never the key.
- `preflight.py` checks the image as the build ends: it fits in flash
  (126,976 bytes), the stack, the external RAM, the reset vector. A failed
  check means no image.

**Signing** (only an image you will ship):

```sh
./build.sh --mode naboot-1.2.0.0 --remote <dev-vm> --runtime podman --sign
# -> bin/naboot-1.2.0.0/firmware0.0.0.13.signed.sim, verified by verify_sim.py
python3 signing/verify_sim.py bin/naboot-1.2.0.0/firmware0.0.0.13.signed.sim
```

The key is `~/.nabaztag/signing_key.bin` on the machine that signs; never
print it, never copy it to a remote. Its backups: a password manager
(age/YubiKey) and the OpenBao KV. The CI has it too since 2026-12-10, as a
secret of the `release` environment (section 2): write-only, not a backup. A new machine gets the file back from
there; `firmware-arm/signing/gen_key.py` would make a *different* key, which no rabbit
accepts.

Where the flash goes, and what a change of compiler flags costs
(`firmware-arm/docs/FLASH-MAP.md`): build the mode unsigned, then

```sh
python3 firmware-arm/tools/flash-map.py firmware-arm/bin/<mode>/Nab.elf firmware-arm/bin/<mode>/Nab.bin
# crypto time at another level, in tools/cost's image (see run.sh's header):
OPT=-Os NOSIZES=1 bash run.sh x25519 ed_short p256 aes_block gcm_1k
```

How two builds touch memory, file by file (calls to memcpy/memset, stores
by width), from the images build.sh left on the dev VM; run it there:

```sh
firmware-arm/tools/os-diff.sh localhost/nab-firmware-build:naboot-1.2.0.1 \
    localhost/nab-firmware-build:naboot-1.2.0.2-safe src/net src/usb
```

What the configuration pages serve, as a phone's browser gets them
(`gzip_pages`: stylesheet and fixed pages gzipped), checked answer by
answer; run it on the dev VM with the build's `Nab.elf` and `Nab.bin` side
by side:

```sh
firmware-arm/emulator/tools/config-pages.sh firmware-arm/bin/naboot-1.2.0.1-gz/Nab.elf
```

## 2. Releasing

**By the CI (since 2026-12-10).** Push a tag `naboot-X.Y.Z.W` (the build
mode), or run `release-naboot` by hand with the mode: it builds on GitHub's
runner (`build.sh --remote local`), signs with the key of the `release`
environment (secret `NABOOT_SIGNING_SEED_HEX`, copied from OpenBao), checks
it with `verify_sim.py` and leaves it in a **draft** release with its
sha256. Only Clara's account runs it; the environment takes only `main` and
the release tags. Then the proofs below, then publish the draft. A tag that
already has a published release builds nothing (publishing a draft creates
its tag, which used to rebuild it, 2026-12-13); a tag push beside a draft
builds nothing either: run it by hand to replace the draft's files.

By hand, as before:

1. Build with `--sign` (above).
2. Prove it:
   - in the emulator (section 4), the XMPP session bound included
     (`xmpp-tls-proof.sh`, as many answers as challenges: 1.2.1.0 shipped
     to the test rabbit without it and never answered one, 2026-11-18);
   - on the test rabbit, by OTA from the Terrier as one rabbit's own image
     (the Terrier's own RUNBOOK, "Sending a firmware");
   - from the previous release, as every other rabbit will take it.
3. Copy it as firmware-arm/releases/naboot-X.Y.Z.W.signed.sim, and **move
   the previous release to `firmware-arm/releases/archive/`** in the same change. Write
   its section in `firmware-arm/releases/README.md` (size, sha256, what changed, what was
   proven), and point `firmware-arm/jtag/README.md`'s flash example and `firmware-arm/docs/RECOVERY.md`
   at it.
4. The Terrier's shared image: upload it on the admin page (Firmware image).
   The Terrier's `/naboot` link to GitHub (`GITHUB_SIM` in the Terrier's ui.py)
   names the release file: change it in the same week.

## 3. Host tests

```sh
make -C firmware-arm/tests            # crypto + protocol, under ASan/UBSan
make -C firmware-arm/tests verify-inplace   # verify_inplace: Ed25519 over the image in place == crypto_sign_open (lengths 0-300, 123244, bad bits)
make -C firmware-arm/tests tls-interop   # the TLS client against OpenSSL (python3 cryptography)
make -C firmware-arm/tests kx-pq        # adoption v2: ML-KEM-768 encapsulation + hybrid key against OpenSSL (cryptography >= 46)
make -C firmware-arm/tests kx-commit    # adoption v3 (kx_commit): the commitment, both nonces, against OpenSSL
make -C firmware-arm/tests tls-interop-chacha   # the same, ChaCha20-Poly1305 only (tls_chacha_only)
make -C firmware-arm/tests SAN= tls-interop-dhe # psk_dhe_ke with an X25519 share; the Python half needs Python 3.13 (python:3.13-alpine with gcc musl-dev make openssl binutils)
make -C firmware-arm/tests CFLAGS="-Os -g -std=c99 -Wall -Wextra -Werror -pedantic" TNFLAGS="-Os -g -std=c99 -w"   # the same at -Os, as opt_size_crypto compiles the crypto (2026-11-19)
BEFORE=1 make -C firmware-arm/tests vm_strcmp   # OPstrcmp as shipped before 1.2.1.0: an ASan READ (review S-4)
FIRSTCUT=1 make -C firmware-arm/tests vm_strcmp # S-4's first cut: bounded, and "md5-sess\0" no longer equals "md5-sess" (the 2026-11-18 bind loop)
make -C firmware-arm/tests arm        # the same code built for ARM (gcc-arm-none-eabi)
firmware-arm/tools/cmp-builds.sh <a/Nab.elf> <b/Nab.elf>   # two builds compared by code: bytes, symbols, functions (veneer order aside)
# 2026-12-20, Debian -> Rocky 9 + Arm 12.2.Rel1 (Dockerfile): main's naboot-1.2.1.8, BUILD_MARK=2612200000
# BOOT_FLOOR=202612200000, both images: 123,244 bytes each, 829 differ; no symbol moved, no function differs,
# 22 veneers in another order. Without the _muldi3 rename: 1,643 differ; Alpine 3.18's gcc 12.2.0: 1,709.
firmware-arm/tools/run-tests.sh       # the Metal toolchain against the reference compiler
python3 -m unittest discover -s firmware-arm/tests/apply_mods   # apply-mods' own steps and its mode table
```

apply-mods.py without a compiler: every mode applied to a staged copy of
the vendored tree, a hash of each tree (and one with CRLF read as LF), a
FAIL naming the anchor that broke. The before of a before/after is any
other copy of the script (`--apply`). How the modes differ, as steps:

```sh
firmware-arm/tools/mods-matrix.py --all --out after.txt
git show main:firmware-arm/apply-mods.py > /tmp/apply-main.py
firmware-arm/tools/mods-matrix.py --all --apply /tmp/apply-main.py --out before.txt
firmware-arm/tools/mode-diff.py naboot-1.2.0.2 naboot-1.2.1.0
```

What `-Os` would save on the pure crypto files alone (`opt_size_crypto`),
object by object, inside a build image left on the dev VM:

```sh
ssh <dev-vm> 'flock ~/heavy.lock podman run --rm -i localhost/nab-firmware-build:naboot-1.2.1.0 sh -s' < firmware-arm/tools/os-crypto-size.sh
```

A missing `libasan` (some distributions) means: run them in a Rocky container,

```sh
podman run --rm -v $PWD/firmware-arm:/src:Z -w /src/tests quay.io/rockylinux/rockylinux:10 \
  sh -c "dnf -q -y install gcc make libasan libubsan openssl python3-pip && pip3 -q install cryptography && make"
```

## 4. The emulator

Details: [`firmware-arm/emulator/README.md`](../firmware-arm/emulator/README.md).

```sh
cd firmware-arm/emulator
./run.sh                                  # every Wi-Fi scenario; exit status = failures
./run.sh scenarios/wpa3-sae.txt           # one, with its transcript
./run.sh --steps wpa2_gtk,mdns            # with the firmware steps you choose
```

**A whole rabbit** (bootloader, bytecode, Wi-Fi, a gateway) against your own
Terrier:

```sh
python3 mkconf.py --ssid Terrier --security open --server <warren>:80/vl \
    --ip 10.0.0.42 --gateway 10.0.0.1 --dns 10.0.0.1 -o open.eeprom
./run.sh --vm scenarios/vm/boot-open.txt --eeprom open.eeprom --warren <warren>
```

**Proofs against a real Terrier container** (podman on `<dev-vm>`, nothing
leaves it):

```sh
# the emulator image, with the firmware steps of the build you test
podman build -f firmware-arm/emulator/Containerfile --build-arg MOD_STEPS=<steps> -t emu .
# adoption + TLS session, then whatever you add
firmware-arm/emulator/tools/xmpp-tls-proof.sh \
    --terrier ghcr.io/claravnk/terrier:latest --bytecode <runtime.hybrid> \
    --emulator emu --elf <bin/<mode>/Nab.elf> --out /tmp/proof \
    [--speak-at 110 --speak "Bonjour"] [--ota <signed.sim>] [--scenario <file>] [--third]
```

- `--elf` is the bootloader you test: its `Nab.bin` must sit next to it.
- `--ota` sends that image inside the session and stops at `flashFirmware`:
  there is no flash to write here, and the line says so.
- `--split --web-restart-at 120 --speak-at 150` runs the warren as its two
  containers (core and web, terrier/corelink.py) and restarts the web alone
  while the rabbit is connected: the verdict shows the sound asked through
  the restarted web reaching the rabbit (proven 2026-11-13).
- `BASE=<port>` moves every port, so several proofs can run side by side.
- A proof left running holds its ports: `podman ps`, then `podman rm -f
  terrier-proof-<base>`.

**An ear turned by hand** (the "amoureux" pairing, 2026-11-14).
`at <ms> ear <0|1> <holes>` in a scenario turns a still ear by hand;
`firmware-arm/emulator/scenarios/vm/xmpp-ears.txt` turns each ear five holes and the verdict shows
`ears moved` in the Terrier's log, or nothing.

```sh
firmware-arm/emulator/tools/xmpp-tls-proof.sh --terrier ghcr.io/claravnk/terrier:latest \
    --bytecode <runtime.hybrid> --emulator emu --elf <bin/naboot-1.2.0.1/Nab.elf> \
    --out /tmp/ears --scenario scenarios/vm/xmpp-ears.txt
# the measurement runtime: the ears' state every 30 s inside the session
EARS_TELEMETRY=1 bytecode/build-bytecode.sh <bootcode-tree> \
    firmware-arm/tools/mtl_comp.py /tmp/ears-telemetry.hybrid
```

Served to one rabbit by copying it to the Terrier's `/data/bytecode/` and
choosing `ears-telemetry` in that rabbit's Developer card (admin); the
Terrier logs each `<earsdbg xmlns="violet:nabaztag:telemetry">`. Never the
runtime everyone gets.

**A rabbit of a given release, and a rabbit nobody ever flashed.**

```sh
# the emulator steps of a release (network, crypto, VM: what decides how it behaves)
podman build -f firmware-arm/emulator/Containerfile \
    --build-arg MOD_STEPS=$(python3 firmware-arm/emulator/tools/emu-steps.py naboot-1.2.0.0) -t emu-1200 .
# a release taking an update in its TLS session (scenarios/vm/xmpp-ota.txt, 300 s)
firmware-arm/emulator/tools/xmpp-tls-proof.sh --terrier ghcr.io/claravnk/terrier:latest \
    --bytecode <runtime.hybrid> --emulator emu-1200 --elf <bin/naboot-1.2.0.0/Nab.elf> \
    --out /tmp/ota --speak-at 110 --speak "Bonjour" --ota <naboot-X.signed.sim> \
    --scenario scenarios/vm/xmpp-ota.txt

# Violet's own flash guard (a stock bootloader never calls verifySig)
podman build -f firmware-arm/emulator/Containerfile -t nabaztag-emulator .
podman build -f firmware-arm/emulator/Containerfile.stockflash \
    --build-arg BASE=localhost/nabaztag-emulator -t emu-stockflash firmware-arm/emulator
# a stock rabbit (Violet's boot 0.0.0.10) through its setup page, as a phone uploads
python3 firmware-arm/tools/mtl_comp.py firmware-arm/vendor/nabgcc/mtl/boot/boot.0.0.0.10.mtl -o /tmp/boot-0010.bc
NO_BUILD=1 TAG=emu-stockflash firmware-arm/emulator/tools/config-upload.sh /tmp/boot-0010.bc <naboot-X.signed.sim>
# the same rabbit adopted on a Terrier and updated over the air (otafix, binary path)
firmware-arm/emulator/tools/stock-ota-proof.sh --terrier ghcr.io/claravnk/terrier:latest \
    --runtime <baseline-tls.hybrid> --otafix <baseline-otafix.hybrid> --sim <naboot-X.signed.sim> \
    --emulator emu-stockflash --out /tmp/stock-ota
```

The verdict is the VM's last lines: `asked to flash itself with a N-byte
image`, `flash writes 1`, `resets asked 0`, and the heap at its highest.

**The Home Assistant add-on** (`nabaztag-violet/`, run from the checkout;
port 5223 must be free):

```sh
# adoption, a sentence inside TLS, then bc.jsp over TLS (bootcode.tls)
firmware-arm/emulator/tools/addon-tls-proof.sh --emulator nabaztag-emulator \
    --elf <bin/naboot-1.2.0.1/Nab.elf> --out /tmp/addon-tls
# Naboot 1.2.x: bootcode.https, and an https:// stream the rabbit opens itself.
# Its own image: the https opcodes are the tls_certs step, which neither the
# default MOD_STEPS nor emu-steps.py include. Without it httpsStart is no
# opcode at all, the rabbit writes the root it was given where its
# ClientHello should be and the host answers "wrong version number"
# (2026-11-16, a morning lost to it).
podman build -f firmware-arm/emulator/Containerfile -t emu-https \
    --build-arg MOD_STEPS=$(grep -m1 '^STEPS=' firmware-arm/emulator/run.sh | cut -d= -f2),tls_certs .
PY=<python with cryptography> firmware-arm/emulator/tools/addon-https-proof.sh \
    --emulator emu-https --elf <bin/naboot-1.2.0.1/Nab.elf> --out /tmp/addon-https
```

The same image for `tools/https-proof.sh` (Le Terrier's side).

`--real icecast.radiofrance.fr/fip-midfi.mp3` plays a real station instead of
the test host: a relay passes the rabbit's bytes to the station untouched and
writes `relay.log` (bytes each way, who closed). Proven 2026-11-16: FIP played
for the whole scenario, about 2 MB in two minutes.

Read the add-on's `opens ... itself over HTTPS`, then the rabbit's `https:`
lines and `audio: the rabbit started`.

Where a reset sends the rabbit (`factory_server`, Naboot 1.2.1.0): each
image's bootloader on an empty config page, and the server it writes there,
which is what the config page's reset writes too. 1.2.0.1 first, as the
control:

```sh
cd firmware-arm/emulator
NO_BUILD=1 tools/default-server-proof.sh ../bin/naboot-1.2.0.1/Nab.elf ../bin/naboot-1.2.1.0/Nab.elf
# ../bin/naboot-1.2.0.1/Nab.elf   r.nabaztag.com/vl
# ../bin/naboot-1.2.1.0/Nab.elf   terrier.cyberloutre.fr/vl      (2026-11-17)
```

The setup page of a rabbit that kept Violet's server offers the Terrier
instead (1.2.1.0 = the gzipped pages + factory_server: v.js says it). Keep
the config page the 1.2.0.1 run wrote, then:

```sh
EEPROM=violet-conf.eeprom EXPECT_SERVER=terrier.cyberloutre.fr/vl NO_BUILD=1 \
  tools/config-pages.sh ../bin/naboot-1.2.1.0/Nab.elf
# ok  v.js: offers the server 'terrier.cyberloutre.fr/vl'          (2026-11-18)
# naboot-1.2.0.1-gz-tel, the control: FAIL, it offers r.nabaztag.com/vl
```

**The 2026-11-18 review** (`firmware-arm/docs/SECURITY-FINDINGS-2026-11.md`,
its last section), each with its control, on the dev VM:

```sh
cd firmware-arm/emulator
tools/ie-walk-proof.sh ../bin/naboot-1.2.1.0/Nab.elf   # S-1: the element walks under ASan, with and without ie_walk_bounds
tools/ccmp-enforce-proof.sh               # S-2: scenarios/enforce/* with and without ccmp_no_probation
NO_BUILD=1 tools/config-presence.sh ../bin/naboot-1.2.1.0/Nab.elf   # S-6: who may change the server
# the control: the base image's Nab.elf (before config_presence) takes the stranger's server
# 2026-11-19: a press of the head arms a minute (config-server-head: the save 30 s
# after the press is taken; config-server-head-late: 70 s after, refused)
# 2026-12-20: config-proxy-nohead, a proxy switched on with no press: refused
# (naboot-1.2.1.8 on main, the control: saved, FAIL)
# 2026-12-20: config-reset-nohead, /r and /d with no press: refused (main: reset, FAIL);
# the upload (/c) needs a press too, five minutes for it. With a signed .sim and the
# image's VM built with owner_unlock (STEPS=$(python3 tools/emu-steps.py --tree
# naboot-1.2.1.8),owner_unlock, EMU_TREE=1):
#   SCENARIO=scenarios/vm/config-upload-nohead.txt tools/config-upload.sh ... # verifySig 0 calls, no flash
#   SCENARIO=scenarios/vm/config-upload.txt tools/config-upload.sh ...        # press first: verifySig reached
# A released .signed.sim verifies only against the release SLH-DSA key: SLH_PUBKEY=slh_pubkey.h
# (the Containerfile's default is the test key; before 2026-12-20 config-upload.sh passed neither
# it nor EMU_TREE to the build). releases/naboot-1.2.1.7-slh.signed.sim on main's naboot-1.2.1.8:
#   SLH_PUBKEY=slh_pubkey.h EMU_TREE=1 tools/config-upload.sh ../bin/naboot-1.2.1.8/Nab.elf ../releases/naboot-1.2.1.7-slh.signed.sim
#   # verifySig 1 call, 1 ok, flash writes 1 (the test key, or main's script: 1 call, 0 ok)
# verify_inplace (2026-12-20): the gate allocates no copy of the image. With SLH_PUBKEY=slh_pubkey.h
# (#336) and the released 1.2.1.7-slh: verifySig 1 call, 1 ok, flash writes 1 on both; main's
# run collects (#GC hp=108514) then allocates 31,761 words at the gate (hp=140275); this one
# has no collection at the gate (its hp there is garbage not yet collected).
#   SCENARIO=scenarios/vm/owner-unlock.txt / owner-unlock-nopress.txt        # unsigned: 1 write / 0
NO_BUILD=1 tools/noserver-proof.sh ../bin/naboot-1.2.1.0/Nab.elf   # boot_noserver: the belly with the Wi-Fi up and no warren
STEPS=$(python3 tools/emu-steps.py naboot-1.2.1.0) tools/diag-proof.sh ../bin/naboot-1.2.1.0/Nab.elf   # wifi_diag + boot_diag: the line in flash at 1024, &dg= on the next boot, cleared after
# the control: the image before the step shows amber and green only (its refused run FAILs)
```

**The two flash levers** (`naboot-1.2.1.0` = `-tel` with
`opt_size_crypto` and `tls_chacha_only`, 2026-11-19; the numbers in
`firmware-arm/docs/FLASH-MAP.md` and `SECURITY-FINDINGS-2026-11.md`, O-1 and O-2).
The emulator takes both steps (`emu-steps.py` passes them, its Makefile
reads them off the patched tree: AES-GCM compiled out, the crypto objects
at -Os), so the lean emulator binds its session on the one suite the lean
image offers. The control is `-tel`, every proof run on both:

```sh
cd firmware-arm/emulator
podman build -f Containerfile --build-arg MOD_STEPS=$(python3 tools/emu-steps.py naboot-1.2.1.0) -t emu-1210-ctl ../..
podman build -f Containerfile --build-arg MOD_STEPS=$(python3 tools/emu-steps.py naboot-1.2.1.0) -t emu-1210-lean ../..
# the XMPP session bound, a sound inside it (res:), on each
tools/xmpp-tls-proof.sh --terrier ghcr.io/claravnk/terrier:latest --bytecode <baseline-https.hybrid> \
    --emulator emu-1210-lean --elf ../bin/naboot-1.2.1.0/Nab.elf --out /tmp/lean-bind \
    --speak-at 110 --speak "Bonjour"
# the HTTPS boot through Caddy (ChaCha20-Poly1305 alone offered, Go's TLS 1.3 takes it):
# one bootloader for both, compiled by hand with the proof's host, since the levers change no bytecode
tools/boot-https-proof.sh chain /tmp/https
podman build -f Containerfile --build-arg BOOT_ANCHOR_FILE=proof_boot_anchor.der \
    --build-arg MOD_STEPS=$(python3 tools/emu-steps.py naboot-1.2.1.0),tls_certs,boot_https -t emu-1210-lean-https ../..
NAB_BOOT_HTTPS_HOST=warren.test ../tools/mods-matrix.py naboot-1.2.1.0 --keep /tmp/stage
python3 ../tools/mtl_comp.py /tmp/stage/naboot-1.2.1.0/mtl/boot/boot.0.0.0.13.mtl -o /tmp/boot-proof.bc
tools/boot-https-proof.sh run /tmp/https --terrier ghcr.io/claravnk/terrier:latest --bytecode <baseline-https.hybrid> \
    --emulator emu-1210-lean-https --elf /tmp/boot-proof.bc
# config pages, the reset's server, presence, no-warren: NO_BUILD=1 TAG=emu-1210-lean, as above
# constant time at -Os (tools/cost/ct-levers.sh, qemu-arm): X25519 on three scalars, Ed25519
# verification on three messages, the three tag compares on three tags; equal counts per group
podman run --rm -v $PWD/../..:/m:Z -w /m/firmware-arm/tools/cost localhost/nab-qemu bash ct-levers.sh
# the vectors under qemu-arm at -Os (bench.c checks each result): run.sh's header for the inputs
OPT=-Os NOSIZES=1 bash run.sh x25519 ed_short ed_long p256 aes_block_cmac cp_1k ecdsa_p256 rsa2048_pss
```

**The XMPP session, bound, on every release** (2026-11-18: 1.2.1.0's first
cut of S-4 took the Terrier's DIGEST-MD5 challenge and never answered it,
a TLS bind loop every 30 s on the test rabbit, while the proof above had
bound). The emulator with the release's VM steps, the production runtime,
the production Terrier image; the realm of the proof's Terrier has the
production's shape (19 characters, a padded challenge, `--domain`) because
the shorter `warren.test` hid it. The control first:

```sh
cd firmware-arm/emulator
podman build -f Containerfile --build-arg MOD_STEPS=$(python3 tools/emu-steps.py naboot-1.2.1.0) -t emu-1210 ../..
tools/xmpp-tls-proof.sh --terrier ghcr.io/claravnk/terrier:latest --bytecode <baseline-https.hybrid> \
    --emulator <the previous release's image> --elf ../bin/<previous release>/Nab.elf --out /tmp/bind-control
tools/xmpp-tls-proof.sh --terrier ghcr.io/claravnk/terrier:latest --bytecode <baseline-https.hybrid> \
    --emulator emu-1210 --elf ../bin/naboot-1.2.1.0/Nab.elf --out /tmp/bind
#   sasl (boot 2, realm terrier.warren.test): 1 challenge(s) of 188 bytes, 1 answer(s) from the rabbit, 1 success
# the regression: "2 challenge(s) of 188 bytes, 0 answer(s) from the rabbit, 0 success" (a reconnect at 134 s)
```

`emu-steps.py` lists the release's network, crypto and VM steps (`run.sh`'s
list, which the review's VM steps joined that day). A verdict with fewer
answers than challenges is a release that does not bind.

### Adoption v2: X25519 + ML-KEM-768 (`adoption_pq`, 2026-12-04)

The hybrid adoption (docs/ADOPTION-KEY.md "Adoption v2"): the warren's
ML-KEM key pair, the rabbit's encapsulation. The image, the emulator with
the same opcodes, then four rabbits out of the box against
`tools/kx_warren.py --pq on|badkey|refuse|off` (OpenSSL) and, with
`--terrier`, one against a Terrier image:

```sh
./build.sh --mode naboot-1.2.1.4-pq --remote <dev-vm> --runtime podman
podman build --build-arg MOD_STEPS=$(python3 firmware-arm/emulator/tools/emu-steps.py naboot-1.2.1.4-pq) \
  -t emu-pq -f firmware-arm/emulator/Containerfile .
cd firmware-arm/emulator
tools/adoption-pq-proof.sh /tmp/pq --emulator emu-pq --elf ../bin/naboot-1.2.1.4-pq/Nab.elf [--terrier <image>] [--addon]
#   PASS on: the rabbit's key is the warren's        (bytes 224-256 of its configuration page)
#   PASS on: the belly shows the warren's colours
#   PASS badkey: no ciphertext, no fallback          (never X25519 alone after ML-KEM was offered)
#   PASS renew: the rabbit and the Terrier hold the same renewed key, the old one is gone
#   PASS renew: the next boot renews nothing and keeps the key
#                                                    (--terrier only; needs port 5223 free)
#   PASS addon: the same hybrid key and colours on both sides
#   PASS addon renew: the rabbit and the add-on hold the same renewed key, the old one is gone
#                                                    (--addon: nabaztag-violet/server.py of this
#                                                     checkout in python:3.13-alpine, no image build)
```

The add-on's own suite holds the same exchange to OpenSSL's ML-KEM-768 and
the firmware's vectors: `cd nabaztag-violet && python3 -m unittest discover
-s tests` (Python 3.13 for TLS; the CI's addon.yml runs it).

### Adoption v3: commit-then-reveal (`kx_commit`, 2026-12-20)

The colours a party in the middle can no longer match
(docs/ADOPTION-KEY.md "Adoption v3"). The attack on v2 and on v3, the C
against OpenSSL, then the image in the emulator, with its control:

```sh
python3 firmware-arm/tools/kx-grind.py      # v2: matched every time (~32,768 encapsulations); v3: no match
make -C firmware-arm/tests kx-commit        # nab_kx_derive_commit + the VM flow, the Terrier's vector
./build.sh --mode naboot-1.2.1.8 --remote <dev-vm> --runtime podman
podman build --build-arg MOD_STEPS=$(python3 firmware-arm/emulator/tools/emu-steps.py naboot-1.2.1.8) \
  -t emu-kx3 -f firmware-arm/emulator/Containerfile .
cd firmware-arm/emulator
tools/adoption-pq-proof.sh /tmp/kx3 --emulator emu-kx3 --elf ../bin/naboot-1.2.1.8/Nab.elf \
  --modes "commit badreveal v2only on off" --v3 [--terrier <image of core/kx-commit>] [--addon]
#   PASS commit: kept, the belly shows the warren's colours, the exchange was v3
#   PASS badreveal, v2only, on, off: no key kept by the rabbit
#   PASS terrier / addon: adoption v3, committed, same key and colours; renewals unchanged
# the control: the same run on main's image and emulator (--modes "on v2only" --v3)
# FAILs: main keeps the key a warren answered without a commitment (2026-12-20:
# "FAIL on: a key was kept", "FAIL v2only: a key was kept"). Size: 123,884 bytes (+640).
```

The cost on the rabbit's CPU: `firmware-arm/tools/cost`, case
`naboot_encaps` (size, instructions, the longest stretch between two
watchdog ticks; `MLKDEF=-DSTACKPROBE` for the stack).

### A long press that listens, and the Wi-Fi line

`--long-press echo` maps the owner's long press to "Écoute-toi"; with the
long-press scenario the head is held at 120 s and the verdict shows what the
microphone recorded after a real press, chime included (2026-11-19: 0 bytes
on two real rabbits, where `--api listen` took 12 KB). With a runtime built
from this repo (bytecode/patch_wifi_in_session.py) and a Terrier that flips
`xmpp-wifi`, the Terrier's log also has `wifi` once per connection.

```sh
cd firmware-arm/emulator
tools/xmpp-tls-proof.sh --terrier <image> --bytecode <runtime.hybrid> \
    --emulator emu-1210 --elf ../bin/naboot-1.2.1.0/Nab.elf --out /tmp/lp \
    --scenario scenarios/vm/xmpp-longpress.txt --long-press echo
#   control (Terrier before the fix): microphone: stopped after 0 blocks
#   fix: mic: <mac> captured N bytes of audio
```

### Config mode closes by itself (Naboot 1.2.1.4)

`apply-mods.py config_timeout`: the bootloader notes the time on entering
config mode and on every request to the setup page, and reboots after 600 s
with neither (an unplug, in effect). Mode `naboot-1.2.1.4` = 1.2.1.3 +
config_timeout. From `firmware-arm/emulator` on the dev VM, with an emulator
image carrying the image's opcodes:

```sh
podman build -f firmware-arm/emulator/Containerfile -t emu-1214 \
  --build-arg MOD_STEPS=$(python3 firmware-arm/emulator/tools/emu-steps.py naboot-1.2.1.3) .
TAG=emu-1214 NO_BUILD=1 tools/config-idle.sh <naboot-1.2.1.4 Nab.elf>          # reset at ~626 s, a station at 700 s
PHONE=1 TAG=emu-1214 NO_BUILD=1 tools/config-idle.sh <naboot-1.2.1.4 Nab.elf>  # GET / at 500 s: reset at ~1101 s
TAG=emu-1214 NO_BUILD=1 tools/config-idle.sh <naboot-1.2.1.3 Nab.elf>          # control: still master at 700 s, FAIL
```
(Nab.bin must sit beside Nab.elf: bootbc.py lifts the bootloader from it.)

### Config mode from three short presses of the head (Naboot 1.2.1.3)

Offline (the bootloader: a rabbit that cannot reach its Wi-Fi any more),
`firmware-arm/boot-mods/triplepress.mtl`; online (the runtime on its server),
`bytecode/patch_triple_press.py` and the opcodes of `apply-mods.py
config_boot`, used only when the warren flips `cfg-boot:0` to 1. Build mode
`naboot-1.2.1.3` (1.2.1.2 + triple_press + config_boot); the
emulator image with `config_boot` added to the release's emulator steps.
From `firmware-arm/emulator` on the dev VM:

```sh
# offline: control = the 1.2.1.2 Nab.elf, still a station at 40 s
NO_BUILD=1 TAG=emu-1212 RUNTIME=podman tools/config-triple-press.sh <Nab.elf>
#   fix: "ok   the rabbit is its own access point", GET / 200
podman build -f firmware-arm/emulator/Containerfile -t emu-1213 \
  --build-arg MOD_STEPS=$(python3 firmware-arm/emulator/tools/emu-steps.py naboot-1.2.1.3),config_boot .
# online: the runtime as built (cfg-boot:0) is the control, and a copy with
# the literal flipped to cfg-boot:1 (what the warren serves a 1.2.1.3) the fix
tools/xmpp-tls-proof.sh --terrier ghcr.io/claravnk/terrier:latest --bytecode <runtime.hybrid> \
    --emulator emu-1213 --elf <naboot-1.2.1.3 Nab.elf> --out /tmp/tp \
    --scenario scenarios/vm/xmpp-triple-press.txt
# 2026-11-22: control "controlwait ev=2" (a double click), a station at 170 s;
#   fix "the rabbit restarts after its reset (reason 6...)", master at 170 s, GET / 200

### A sleeping rabbit, its head and its tags

Violet's sleepRun read neither the button nor the reader, so a sleeping rabbit
could only be woken from the server (2026-11-22, on a real rabbit: a double
click, a long press and a tag, nothing on the wire).
bytecode/patch_head_in_sleep.py reports them, in the dark. A runtime built
with and one built without it (the control: skip that line of
build-bytecode.sh), from `firmware-arm/emulator` on the dev VM:

```sh
tools/xmpp-tls-proof.sh --terrier ghcr.io/claravnk/terrier:latest --bytecode <runtime.hybrid> \
    --emulator emu-1212 --elf <naboot-1.2.1.2 Nab.elf> --out /tmp/hs \
    --scenario scenarios/vm/xmpp-sleep-head.txt --at 100 sleep '{"asleep":true}'
#   control: nothing after the `asleep` bind
#   fix: button clic=2 (double_click), button clic=3 (long_click), one
#        `rfid over the session` for a tag resting 4 s, still bound `asleep`
```

### A lossy link keeps its session (TCP backoff)

`at <ms> stall <ms>` in a scenario: nothing passes either way for that long,
the Wi-Fi still associated (the gateway swallows the rabbit's segments and
holds the server's back). What a bad mesh did to Pinkyblack (2026-11-24:
probes up to 9.6 s late, 6 % lost, the session redialled 82 times a day):
the bytecode's tcp.mtl resent every second and closed after ten.
`bytecode/patch_tcp_backoff.py` resends at 1, 2, 4 ... 64 s and gives up at
90 s, before the 150 s liveness.

```sh
tools/xmpp-tls-proof.sh --terrier ghcr.io/claravnk/terrier:latest \
    --bytecode <runtime.hybrid> --emulator <image> --elf <Nab.elf> \
    --out /tmp/st --scenario scenarios/vm/xmpp-stall.txt
# 2026-11-24, 30 s stalled: today's runtime 13 resends, the connection
#   closed, one more session (10, 3 disconnects); with the backoff 6
#   resends and the session kept (8, 2)
```

### The Nabaztag v1 (2005)

`firmware-arm/emulator/v1` runs Violet's own v1 firmware (vendored in
`firmware-arm/vendor/newbaztag`) on an emulated PIC18 with its Prism 2 card,
serial flash and ear sensors; see its README. From `firmware-arm/emulator`,
on the dev VM:

```sh
tools/v1-proof.sh                          # joins, DHCP, DNS, the p3.jsp poll
tools/v1-proof.sh --terrier <terrier checkout>
# the Terrier's own handler (its tools/v1_warren.py): program taken, ears
# 5/10 then 2/3 and stopped, a hand -> sd=8603, a 3 s press -> sd=0004,
# two v1 in "amoureux" following each other. V1_PORT overrides 28080.
V1_FW=1.4b tools/v1-proof.sh --terrier <terrier checkout>
# the same on Clara's own firmware (Lazare, firmware-arm/v1-icsp/dumps,
# a PIC18LF6525 on an AT45DB081B: --hex ... --flash-chip 081).
# 2026-11-24: "PROOF terrier: program taken, ears stop, hand and long
# press reported, amoureux follow", the ears one after the other
# (terrier#476).
```

The 1.4b firmware keeps the PIC's brown-out reset and its watchdog on
(CONFIG2L 0A, CONFIG2H 0F; 2.0b has both off). On Lazare (2026-11-24) the
left ear alone moves, the right one alone restarts the rabbit: with the
brown-out reset turned off (`no-brownout.py`, written over ICSP and
verified) it no longer restarted, and the right ear still did not turn,
in silence -- its motor or its bridge draws current without turning, a
fault of that rabbit, not of the firmware. The original was written back
(verified against the dump): the reset cuts a stalled motor. The
Terrier's program starts the motors one at a time all the same (the
smaller peak). The emulator models the watchdog, not the supply; on
the 161 flash model the 1.4b firmware lost the program it had just written
and never polled again, hence `--flash-chip 081`.

Violet's own v1 programs (`firmware-arm/vendor/violet-platform`, MIT) put
together by Violet's own assembler, and served as Violet's server did, from
the repository root on the dev VM:

```sh
podman build -t violet-vasm -f firmware-arm/emulator/tools/violet-vasm/Containerfile .
podman run --rm violet-vasm Nabaztag_wait.vasm > wait.frame   # the 05 frame, 33747 bytes
podman build -t nabaztag-v1 -f firmware-arm/emulator/v1/Containerfile firmware-arm
python3 firmware-arm/emulator/tools/violet-vasm/violet_warren.py --port 28081 \
    --frame wait.frame --ears 5 10 --after 3 &
podman run --rm --network host nabaztag-v1 --warren 127.0.0.1 --port80 28081 --seconds 120
# 2026-11-22, firmware 2.0b: both ears home at 19 s ("motor stopped, slot 16"),
# then after the order L5 R10 turn and stop at 52-53 s ("slot 4", "slot 9").
# Violet served this same program to firmware 12, 14 and 20; ours reboots a
# real 1.4b at every ear order.
```

Violet's wait program shows the (service, value) sources it is sent on the
belly; the emulator logs the LED driver's dot correction (`leds dc:`, 16
outputs, 7 bits each), which carries the colours. `violet_warren.py --info
TYPE VALUE` fills a source; `v1-violet-info.sh` compares no source, the
weather "sun" and "rain", the air (7 5) and the mail (6 1). With no source
the program still lights the belly in a default colour (@inforst), so each
source must show belly patterns the run without one never has:

```sh
tools/v1-violet-info.sh [seconds]
# 2026-11-23, firmware 2.0b: patterns not seen without a source: sun 10
#   (outputs 3 5 6 8 9 11 at 0x64: red and green, yellow), rain 5, air 10,
#   mail 2; PASS
```

The night: the Terrier sends Violet's asleep program
(`Nabaztag_asleep_v1.0.vasm` with `patches-asleep/`, its homing turn one ear
at a time: `Nabaztag_asleep_terrier.vasm`) when a v1's night begins, and the
wait program back when it ends, both immediate. Before 2026-12-08 the night
only lowered the ears and the belly stayed lit. `violet_warren.py --then
FRAME AT BACK` sends that other program at poll AT and the first one again at
poll BACK:

```sh
cd firmware-arm/emulator && tools/v1-violet-asleep.sh   # dev VM, ~5 min
# 2026-12-08, firmware 2.0b: before brightest 127, asleep brightest 0, after
#   brightest 100; both ears turning at once: 0; PASS. Control (the wait
#   program sent at AT instead, the old night): asleep brightest 100, FAIL.
```

The Terrier's copy of that program, `Nabaztag_wait_terrier.vasm`
(`firmware-arm/emulator/tools/violet-vasm/patches/one-motor-at-a-time.patch`, applied when the
image builds: in `@moveears` the right ear waits while `/dir0` says the left
one turns), against Violet's as the control, on both firmwares:

```sh
firmware-arm/emulator/tools/violet-vasm/one-motor-proof.sh   # repo root, dev VM, ~90 s
# 2026-11-24: PASS. On an order (L5 R10, then L2 R6) Violet's frame starts
# both motors in the same millisecond (2.0b: left 48635 ms, right 48636;
# 1.4b: 48293, 48294); the Terrier's starts the right one the millisecond
# the left one stops (2.0b: left 48635-51980, right 51980-56682; 1.4b: left
# 48555-51767, right 51768-57170), on both orders. st=01 after the program,
# a hand on the right ear reported (sd=9007 on 2.0b, 8E0F on 1.4b, both
# frames alike; the value moves with the second the hand comes, 8204/9004/
# 9010 on Violet's own, so the script checks the report, not its value), a
# click with a message waiting sends sd=0003, the 1.4b watchdog never fires.
# Still both motors at once, in both programs: the acquisition turn
# (@motorturn) at boot and after a hand.
# 2026-11-24, with p2-acquisition-one-motor.patch: PASS again, the homing
# turn at boot and the acquisition turn after the hand now start the right
# motor the millisecond the left one stops too (Violet's: together), on
# both firmwares; the Terrier's frame is 33860 bytes.
```

The review of Violet's program (`firmware-arm/emulator/tools/violet-vasm/REVIEW.md`, 2026-11-24:
findings by value, what was measured, what the Terrier should know) and its
three other patches, each a hang of Violet's program the Terrier can run into,
against Violet's frame as the control, on both firmwares:

The same program without Antoine Schmitt's clip (TaiChiPop, the 26 KB of
animations it plays only when "moves by itself" is on, off by default on the
Terrier): `still.awk`, built as `Nabaztag_wait_terrier_still.vasm`.
`firmware-arm/emulator/tools/violet-vasm/still-proof.sh` (2026-11-24, PASS
on 2.0b and 1.4b): 3,589 bytes instead of 33,860; from the program's
download to the next poll 12.4 s instead of 18.1 s (the poll interval is
11.8 s of it); ears L5 R10, a click (sd=0003) and a hand (sd=8xxx) as with
the full frame.

```sh
firmware-arm/emulator/tools/violet-vasm/review-proof.sh   # repo root, dev VM, ~15 min
# 2026-11-24: PASS. "stall" (--stall 1: ear 1's motor runs, its wheel does
# not turn, as Lazare's right ear; a hand of 9 holes on ear 0 at 70 s):
# Violet's frame starts ear 1 in the acquisition turn and never stops it,
# no hand report; p3-acquisition-timeout.patch stops it 40 s later and
# reports the hand with that ear at 0 (2.0b: the turn from 76.8 s, ear 0
# done at 85.3 s, ear 1 stopped at 124.2 s, sd=8700 on poll 11; the
# firmware's second is about 1.18 s on the emulator's clock, so 40 show
# as 47).
# "click" (a message waiting, a click at 60 s, an order L5 R10 from 96 s):
# both send sd=0003; Violet's frame never moves its ears again (stuck in
# @sendwaitloop waiting for a message program that never comes);
# p4-click-timeout.patch goes back to @startwait 40 s after the click,
# homes the ears again and takes the order (5 and 10 holes). "stall0" (ear
# 0 stalled from boot): Violet's homing deadline lives in r10, which the
# right ear's target overwrites (@reset5); the patched homing (target in
# r13) stops the stalled left motor 40 s after it started. "all14" (eight pairs (14, 1)): Violet's
# frame polls twice in 90 s and never again (the program spins in @info,
# the firmware stops polling, the 1.4b watchdog does not fire);
# p5-info-hops.patch keeps it polling. The 1.4b watchdog never fired in
# any run. The emulator's --stall EAR was added for this proof.
# Other runs of the review, Violet's frame on 2.0b (violet_warren.py
# --source and --down added for them): source 14 = 255 and nothing moves
# in 720 s, the first spontaneous animation at 718 s in a 1400 s run (the
# countdown is 11,776 turns of the wait loop, 59 ms each: 11.5 minutes
# after the ears last moved); the server away for
# polls 6-12 (72-144 s): the firmware re-joins the Wi-Fi at 105 s and 162 s,
# keeps the program, polls on, and takes the next order.
```

A v1 Reborn's PIC from the published release, in one command
(`firmware-arm/v1-icsp/reborn.sh [PIC18LF6525|PIC18LF6627]`, 2026-12-24):
fetches `loader-<board>.hex` and `app-<board>-31.hex`, checks them against
the release's SHA256SUMS, reads the PIC into `~/nabaztag-v1-original.hex`
first, makes `~/nabaztag-v1.key` (`openssl rand -hex 32`, mode 600), builds
the full image with `mkimage.py full` into a temporary file, erases, writes
and reads back (`Verify Succeeded`). The same ipecmd steps wrote Lazare
(1.4b) that day, from an image built from the tag with the key the Terrier
held; the script itself ran against a stub only;
`IPECMD=<a stub>` runs it without a PICkit.

A real v1's firmware, read over ICSP with a PICkit (read only):
`firmware-arm/v1-icsp/README.md`, `firmware-arm/v1-icsp/read.sh <out.hex>
[PIC18LF6525|PIC18LF6627]` (MPLAB X 6.20 on the Mac: 6.30 dropped the
PICkit 3; 2026-11-24, Lazare's 1.4b in `firmware-arm/v1-icsp/dumps`);
`no-brownout.py <in.hex> <out.hex>` clears CONFIG2L's BOREN alone, written
with `ipecmd.sh -P18LF6525 -TPPK3 -M -Y -F<out.hex>` and back with the
dump the same way (check the hex is there first: a missing file writes
nothing); its
serial log on a Raspberry Pi:
`firmware-arm/v1-serial/README.md`.

**The Wi-Fi card's station firmware** (does WPA2 have a chance on the v1:
1.7.0 or later): `firmware-arm/v1-icsp/wifi-probe.py` adds 88 bytes to the
1.4b dump that read the card's station identity (RID FD20) just before the
firmware enables it, and keep it in the PIC's unused data EEPROM (Lazare
writes no serial text, so not the serial port). Proven on the emulator
first, witness included:

```sh
firmware-arm/emulator/tools/wifi-probe-proof.sh    # PASS: 05 20 1F 01 01 07 kept, polls as the dump
# 2026-11-24: witness 10 polls, no EEPROM write; probe 10 polls, EEPROM
# 05 20 1F 01 01 07 00 00 (emulated card 1.7.1); no watchdog in either
```

Then on the rabbit, the PICkit on J2 as for the dump, its own adapter on:

```sh
cd firmware-arm/v1-icsp
./wifi-probe.py dumps/violet-v1-1.4b.hex /tmp/probe.hex && ls -l /tmp/probe.hex
ipecmd.sh -P18LF6525 -TPPK3 -M -Y -F/tmp/probe.hex     # write, verify
# release the PICkit (unplug its USB), let the rabbit boot ~30 s, then:
./read.sh /tmp/after.hex PIC18LF6525
./wifi-probe.py --read /tmp/after.hex                # station firmware X.Y.Z
ipecmd.sh -P18LF6525 -TPPK3 -E                       # erase all: -M leaves the EEPROM bytes
ipecmd.sh -P18LF6525 -TPPK3 -M -Y -Fdumps/violet-v1-1.4b.hex   # the original back, verified
```

`-M` alone skipped the EEPROM's FF bytes and its verify failed on the
probe's (2026-11-24): erase first, then the original reads back identical,
EEPROM included.

### Our v1 firmware for a real rabbit: its network and server built in (2026-11-27)

A plain `make` in `firmware-arm/v1-native` builds the proof's image: no Wi-Fi
network and no server built in. Written to Lazare, such an image stays blue,
looking for nothing; on 2026-11-26 that read as "main does not associate on
hardware", and the slider fix (#288) was blamed with it. Built with the
network, the server and Lazare's own key, main gives byte for byte the image
that works:

```sh
sh firmware-arm/v1-native/build-rabbit.sh "<network>" terrier.cyberloutre.fr ~/.nabaztag/v1-keys/<rabbit>.key /tmp/full.hex
# 2026-11-27: 7cf8c1e built so == lazare-native19's app-30.hex (cmp), the
#   image Lazare ran; a plain make differed in 25 887 bytes.
cd firmware-arm/v1-icsp
ipecmd.sh -P18LF6525 -TPPK3 -E
ipecmd.sh -P18LF6525 -TPPK3 -M -Y -F/tmp/full.hex
```

**Result on Lazare (2026-11-24): station firmware 1.4.2** (EEPROM `05 20 1F
02 01 04`, component 0x1F). Host-side WPA2 needs 1.7.0 or later: not with
this card's firmware, whatever the PIC. The one way left would load a newer
station firmware into the card's RAM at every boot (Intersil's, not free,
about 64 KB from the serial flash): not pursued. Lazare runs its original
firmware again (read back, 0 bytes differ).

**The card itself (FD0B, same day): component 0x800C, hardware 1.0.0**
(EEPROM `05 0B 0C 00 01 00`). 0x800C is among the NIC ids Intersil's
Prism 2.5 station images list (`sf010409.hex`; primary `pk010004.hex`), so
the card could take station 1.7.4 with its matching primary in its own
flash, on a PC with a PCMCIA slot (hostap's `prism2_srec -f`, which checks
compatibility; never the primary alone). The v1's card is a removable
PCMCIA card (BenQ 802.11b). Not done.

The matching Intersil files (primary 1.1.1, station 1.7.4 for flash and for
RAM), not kept here (Intersil's, no licence to redistribute), are fetched
from two mirrors and checked against their hashes:
`firmware-arm/v1-icsp/prism-fw.sh [DIR]` (default `~/.nabaztag/prism-fw`).
Both list NIC 0x800C variant 0 in their own compatibility records. First
try on a PC with a 16-bit PCMCIA slot: the RAM image (`prism2_srec -r`),
gone at power off; the flash (`-f`, primary and station together) only
after.

What could be improved in the v1's firmware, 1.4b and 2.0b, with the
evidence: `firmware-arm/v1-icsp/IMPROVEMENTS.md` (2026-11-24). Its tools:

```sh
cd firmware-arm/v1-icsp
./pic18dis.py dis dumps/violet-v1-1.4b.hex 2170 21D0   # a listing (byte addresses)
./pic18dis.py funcs dumps/violet-v1-1.4b.hex           # call targets, sizes, callers
./pic18dis.py strings dumps/violet-v1-1.4b.hex
./pic18dis.py dead dumps/violet-v1-1.4b.hex            # code no path from the vectors reaches
./pic18dis.py diff dumps/violet-v1-1.4b.hex ../vendor/newbaztag/firmware/original/nabaztag.hex
# 132 functions identical, 89 changed by a few instructions, the rest listed
cd ../emulator
tools/v1-study.sh both /tmp/v1-study          # on the dev VM: the network broken under
                                              # the firmware (server gone, AP gone, no DNS)
                                              # and the OKI registers for a sound at
                                              # 8/16/32 kHz; V1_PORT (28090) and +1
tools/v1-study.sh both /tmp/v1-study sound    # the sound part alone
tools/violet-vasm/v1-audi.py 16000 1.5 a.audi [--low-first]   # a test tone for a real rabbit
```

Can the downloaded program escape Violet's VM and run native PIC code (the
question under "a loader without a PICkit"): `firmware-arm/v1-icsp/VM-ESCAPE.md`
(2026-11-24). **No, on neither firmware.** Measured 2026-11-24/25 on the dev VM:

```sh
cd /tmp/vmesc                                  # a copy of firmware-arm, not local
flock ~/heavy.lock env V1_PORT=28140 sh firmware-arm/emulator/tools/vm-escape-proof.sh
# == 1. static: TBLWT=0 EECON=0 in 1.4b and 2.0b (no native flash-write gadget)
# == 2. 2.0b: vm-audit 6405 stores, destinations A73..CFE, outside arena: 0
#       1.4b: vm-audit 6492 stores, destinations A70..CFE, outside arena: 0
# == 3. control: native code DID write flash row 00100 on the same emulator
# PASS
```

The hostile program (`firmware-arm/emulator/tools/violet-vasm/escape.vasm`) drives every VM store and
load at its largest index; `nabv1 --vm-audit LO HI` records where each lands.
All stay in the VM arena (registers 0xA70-0xA7F, data 0xB00-0xBFF, call stack
0xC00-0xCFF): never an SFR, the hardware stack or EECON1. The emulator now
models the flash self-write (TBLWT holding latches + the EECON1 55h/AAh
unlock, `pic18.c`/`board.c`), which `firmware-arm/emulator/tools/selfwrite_stub.py` exercises as the
control. A loader still needs ICSP (a PICkit) to install the first time.

**A native firmware for the v1, phase 1** (`firmware-arm/v1-native`, its
`DESIGN.md`: architecture, memory map, the serial flash layout, what phase 2
needs): our own C firmware for the PIC18LF6525, SDCC 4.5.0 + gputils 1.5.2
built from pinned sources in `v1-native/Containerfile` (Alpine; no
distribution packages them). Lazare's CONFIG bytes verbatim (watchdog on,
brown-out on), no interrupt, one loop. Emulator only, nothing flashed:

```sh
cd firmware-arm/emulator && tools/v1-native-proof.sh     # dev VM, ~3 min, PASS/FAIL
# builds the toolchain image (15 min the first time, cached after), the
# firmware (out/nabv1native.hex + sizes), the emulator image
# nabaztag-v1-native, runs the image on Lazare's board (--flash-chip 081)
# for 40 s against tools/v1_native_warren.py (answers 7F 03 .. 01 FF 0A),
# then 4 s more on the same serial flash file.
# 2026-11-24: PASS. flash 22 920 / 49 152 bytes (46 %), RAM 1 015 / 3 968
# (25 %). Boot 2 ms, AT45DB081B recognised and page 0 written (boot #1,
# then #2 on the second run), card MAC read, station fw logged, joined at
# 579 ms, DHCP 614 ms, DNS 1 102 ms, first poll 1 592 ms
# (GET /vl/FR/p3.jsp?sn=0019DB00BEEF&v=30&st=00&tc=00000000, Host: added),
# answer parsed (HTTP/1.0 200 OK, 7F, frame 03 len 1 = interval 1, FF),
# then a poll every 10 s (4 in 40 s), each ear 2 holes one after the other
# (880 and 869 ms), the 512 ms watchdog never fired, no unknown opcode.
# LEDs: bottom red at boot, blue card ok, green link, + middle green lease,
# + middle-left green DNS, + top green poll answered.
# Measured on Violet's 1.4b for it (--trace-pins --trace-bus): the serial
# flash's /CS is RB4 (RB3 never moves); before the card's COR write Violet
# pulls RG0 and RG3 low at 3 ms and RF4 low at 284 ms -- copied as is,
# unnamed until the schematic is read (DESIGN.md, risks).
# Since phase 2 the hex is out/18f6525/full.hex (loader + application + the
# test key) and the first boot spends ~10 s seeding slot A before the
# application starts; the proof's budgets were raised accordingly.
# 2026-11-25: PASS on the loader with the hash in assembly, the application
# at 0x2000: first poll at 7.3 s (the 5.7 s seed first); loader 8 144 B,
# application 27 278 B (RAM 1 408 / 1 794).
```

**The v1 loader, phase 2** (`firmware-arm/v1-native`, DESIGN.md section 7;
2026-11-24): a permanent boot block at 0x0000-0x2FFF (12 KB with SDCC: the
HMAC-SHA-256 alone was 4 KB of its output; 0x0000-0x1FFF and 8 144 B since
2026-11-25, below), the application linked from 0x3000 (0x2000 since
2026-11-25), two image slots in the
serial flash (pages 16 and 208), a per-rabbit key in the PIC's data EEPROM
(written at ICSP time, `mkimage.py full`), HMAC-SHA-256 over header and
image, the copy in the part's 8-byte blocks with the 55h/AAh sequence, a
read-back, a two-copy state record (pages 2-3), fallback to the other slot
and a five-boot limit for an image that never reaches the Terrier. The
application fetches an offered image (frame 10 in the poll's answer, then
`GET /vl/v1/fw`) into the other slot and executes `reset`. Emulator only.

```sh
cd firmware-arm/emulator && tools/v1-loader-proof.sh     # dev VM or a Mac with podman, ~12 min, PASS/FAIL
# 2026-11-24: PASS. Builds loader + app-30/31/32/33 (32 signed with
# keys/wrong.key, 33 with -DAPP_BROKEN) and the 2.0b board's pair, the
# emulator image, then six runs on Lazare's board (--pic 6525 --flash-chip
# 081 --pic-flash):
#   1. first boot: slot A seeded from the PIC in 10.0 s (HMAC of 27 712 B),
#      the same HMAC as Python's hmac module over the same bytes;
#   2. v31 offered at 2.0 s, downloaded (27 712 B in 1.4 s) into B, reset,
#      HMAC checked in 9.9 s, 433 rows erased and 3 464 blocks of 8 written
#      and read back in 0.8 s, v31 polling at 16.1 s and confirmed;
#   3. v32 signed with another key: "bad hmac", refused, v31 runs on, no PIC
#      flash write, the refused version not fetched again (skip_ver);
#   4. twelve power cuts (V1_CUTS, V1_SEED), a third each during the
#      download, the HMAC check, the copy and state write: every restart
#      came back on v31 and polled (a cut before the header page is
#      written: the next poll fetches again; during the check or the copy:
#      the pending slot is installed again; after the state write: the PIC
#      equals B);
#   5. a byte of the PIC's application flipped: "PIC differs", reinstalled
#      from B; the same with a byte of slot B flipped too: B fails its HMAC,
#      A installed, v30 polls;
#   6. v33 never feeds the watchdog: installed, five watchdog boots, then
#      "never confirmed", back to A, v30 polls.
# tools/sha256-host.c (gone with the C hash on 2026-11-25): the loader's
# SHA-256 compiled on the host against Python (the two sigma bugs of the
# first build were found there).
# 2026-11-25: PASS again with the hash in assembly and the application at
# 0x2000 (27 328 B, 427 rows): slot A seeded in 5.7 s, the update's HMAC
# checked in 5.4 s, 427 rows and 3 416 blocks written and read back in
# 0.74 s, v31's banner 6.5 s after the reset; the rest as above.
tools/v1-audio-proof.sh                                  # ~4 min, PASS/FAIL
# 2026-11-24: PASS. Violet's 1.4b and our firmware play the same 16 kHz
# Audi tone; the OKI start sequence (45 <- 01, 35 <- 06, 29 <- 01, 33 <- 01),
# the 29 toggles around each burst and the 12 000 data bytes are identical
# (our bursts split at our serial flash page ends: 226 of them to Violet's
# 188); we add 33/29 <- 00 at the end (Violet's stopADPCM, which the
# emulator's silent IRQ never triggers). Nibble order and table: on the
# real rabbit only (OKI_SWAP_NIBBLES).
tools/v1-native-proof.sh                                 # phase 1's proof on the new layout
# 2026-11-24: PASS; first poll at 11.6 s (the 10 s seed first). loader
# 12 014 B, application 27 670 B (RAM 1 470 / 1 793).
```

**The loader's hash in assembly, the loader under 8 KB** (2026-11-25,
`firmware-arm/v1-native/src/loader/sha256.asm`, DESIGN.md section 2 for
the measurements of each lever): SHA-256 and HMAC-SHA-256 in PIC18
assembly behind the unchanged C API (`sha256.h`, SDCC's calling
convention), SDCC's `crt0`, the loader's loops in 64-byte rows, a smaller
state record; loader 12 014 → 8 144 B (8 106 on the 6627), the
application moved from 0x3000 to 0x2000 (40 KB for it, 13.7 KB free), the
seed and the check of a 27 KB image 5.7 s instead of 10. The hash is
checked on the emulated PIC against Python (hashlib, hmac), not on the
host any more (tools/sha256-host.c is gone with the C hash). Emulator
only.

```sh
cd firmware-arm/emulator && tools/v1-sha-proof.sh        # dev VM or a Mac with podman, ~1 min, PASS/FAIL
# builds the loader and the test image (make shatest: src/loader/shatest.c,
# linked like the loader, the watchdog on) for both boards, runs the image
# for 300 PIC seconds on Lazare's board, compares every `sha`/`hmac` line
# of its UART with Python's: SHA-256 of "", "abc", the 448-bit message, a
# 1000-byte pattern, the million 'a'; HMAC-SHA-256 of RFC 4231's cases 1-5
# and of the pattern under a 32-byte key.
# 2026-11-25: PASS, 11 digests equal; the million 'a' in 188 s:
# 12 034 us per 64-byte block (the C hash: 150 000 cycles, 25 ms).
tools/v1-loader-proof.sh                                 # PASS, numbers above
tools/v1-native-proof.sh                                 # PASS, numbers above
tools/v1-audio-proof.sh                                  # PASS
```

The same firmware against the Terrier's real code, not the stand-in
server: `firmware-arm/emulator/tools/v1-native-terrier-proof.sh --terrier
<Terrier checkout>` (its tools/v1_warren.py, `--native`, the shipped
`nabv1`/`v1native` handlers; the throwaway keys/test-rabbit.key).
2026-11-25: "PASS: v30 polled the Terrier, was offered v31, fetched it
signed for its key, installed it; v31 polls".

What the Terrier must serve for an update (not changed in that repository):
`GET /vl/v1/fw?sn=<MAC>&v=<fw>&b=<0x25|0x27>` with the `app-N.img` that
`mkimage.py image --key <that rabbit's key>` produced for that board, and a
frame `10` (two bytes, the version) in the poll's answer when it is newer
than `v=`; one 32-byte key per rabbit, the same one the PICkit put in the
EEPROM. DESIGN.md section 8 has the rest of the frames (design only).

### The Karotz (Nabaztag v3)

**Kernel 6.1, step 5 on the rabbit** (YAFFS between 6.1 and 2.6.32,
FLASH-PLAN.md): over SSH, no key, settings kept on the computer first.

```sh
K=karotz/kexec/step5-roundtrip.sh; R=<karotz address>
$K $R backup ~/.nabaztag/<rabbit>-conf      # private, never in a repository
$K $R write61                               # under 6.1
$K $R kernel zImage-6.1 zImage-2632 rootfs.img.gz back    # 2.6.32, reboots
$K $R check                                 # under 2.6.32: reads, writes its own
$K $R kernel zImage-6.1 zImage-2632 rootfs.img.gz write   # 6.1, reboots
$K $R check                                 # under 6.1: reads all
```

zImage-6.1 is read from mtd1 by its own header's length when no build is at
hand; the ramdisk must equal mtd2 (flash-kernel checks it before 6.1).

`firmware-arm/emulator/karotz`: OpenKarotz's real CGI, the hardware
recorded, the client under qemu-arm (see its README; `measure.sh` is what a
real Karotz must give for the whole-system emulator).

```sh
tools/karotz-proof.sh                          # the released client asks for its key
tools/karotz-proof.sh --terrier <terrier checkout>   # the Terrier's scenario
```

A whole Karotz's own system, from a dump (`firmware-arm/emulator/karotz/fros/README.md`): its
root ramdisk and its /usr on a mainline ARM kernel in QEMU. The dump stays
outside the repository (it holds the owner's Wi-Fi password). On the dev VM,
one heavy job at a time (the image builds a kernel):

```sh
cd firmware-arm/emulator/karotz/fros
podman build -t fros -f Containerfile .
SECONDS_UP=240 podman run --rm -e SECONDS_UP -v <dump dir>:/dump:ro,Z fros
# 2026-11-17, FR's Karotz: FROS banner, karotz_init.sh, startup.sh, its
# binaries and libraries load; stops at the hardware (wlan0, LED, /dev/rabbit_*)
```

### WPA3 on the Karotz's kernel

Two patches for LapinLibre's Linux 2.6.32.71 (SAE through nl80211 and
mac80211, 802.11w on the RT73 in software), proven in QEMU against a
control kernel without them: `firmware-arm/emulator/karotz/wpa3/README.md`.

```sh
podman build -t karotz-wpa3 firmware-arm/emulator/karotz/wpa3
podman run --rm karotz-wpa3     # control: not connected; patched: connected
```

### LapinLibre, built here, and its key as an image

`karotz/lapinlibre/build.sh` builds LapinLibre (our fork, `LL_COMMIT` in its
Containerfile) in an Ubuntu container and runs its tests; `LL_STAGES=test`
runs the tests alone on the built tree. `karotz/lapinlibre/binfmt-arm.sh`
registers qemu-arm first. A commit that leaves the kernel alone reuses it
(`LL_REUSE_UNCHANGED=1`).

The build runs no tests by default, as for Naboot; `LL_TESTS=1` adds
upstream's whole suite, for a change to LapinLibre's own code (a new
`LL_COMMIT`), and `LL_STAGES=test` reruns it on the built tree.
On the dev VM (4 cores, 2026-11-20): 293 of 297 tests pass in about 39
minutes (the kernel reused, the tests in balanced shards, one per core). The
four left all time karotzVM under qemu-user: its record's order,
karotzvm_handles' memory growth, a tag listener's tone, and
karotzvm_reply_ends, which alone takes 17 minutes to fail (1 of 10 memory
rounds in 900 s). LapinLibre's own CI does not run these; asked upstream.

`karotz/lapinlibre/make-img.sh` turns the built key into **Terrier OS**, our
LapinLibre (its MIT notice kept, our patches on top), in beta. Why a name of
our own: "LapinLibre" is "FreeRabbits" in French. FreeRabbits, whose OS many
Karotz run and who have already helped this project, are on good terms with
us; we do not want to compete with them, to look like we borrow their name,
or to leave owners unsure which system they are installing.
`terrier-os-<version>.img.xz` (one FAT32 partition, label TERRIEROS) for
Raspberry Pi Imager or balenaEtcher, and `terrier-os.rpi-imager.json`, an
Imager repository with that one image. Publish the image in a
`terrier-os-<version>` release (or set `LL_URL` to where it will be), then
commit the json as `karotz/lapinlibre/terrier-os.rpi-imager.json`: owners paste
its raw GitHub address once (App options > Content repository, or
`rpi-imager --repo <url>`) and every later release reaches them there.
Terrier OS appears by name, downloaded and checked by its sha256. Pick any
device. Imager's OS customisation fills the Wi-Fi network, the name and the
SSH key (our LapinLibre reads its `network-config` and `user-data`;
`lapinlibre.txt`, still its name on the key, wins); the user account and the
locale it asks for are ignored.

### Publishing a Terrier OS build

As done for `terrier-os-v0.2.0-50-ga60c9e8f14c5` (2026-11-20). From this
repository's root on the dev VM, one heavy job at a time:

1. Point `LL_COMMIT` in `karotz/lapinlibre/Containerfile` at the fork's
   commit to ship, then build: `sh karotz/lapinlibre/build.sh`
   (`LL_TESTS=1` when LapinLibre's own code changed). The key lands in
   `~/lapinlibre-work/usbkey`.
2. Make the image: `sh karotz/lapinlibre/make-img.sh ~/lapinlibre-work/usbkey out`.
   The version is the key's `BUILD_VERSION` (`install.conf`, the fork's
   `git describe`), e.g. `v0.2.0-50-ga60c9e8f14c5`. `out/` then holds
   `terrier-os-<version>.img.xz`, its `.sha256` and
   `terrier-os.rpi-imager.json`, which already points at the release of step 4.
3. Install it on a real Karotz from the image (Imager or balenaEtcher, then
   the key in the rabbit) and check that it starts, joins the Wi-Fi and
   reaches the Terrier. Not before this.
4. Publish, as a pre-release while Terrier OS is in beta:
   ```sh
   gh release create terrier-os-<version> -R ClaraVnk/nabaztag --prerelease \
     --title "Terrier OS <version> (beta)" --notes-file notes.md \
     out/terrier-os-<version>.img.xz out/terrier-os-<version>.img.xz.sha256 \
     out/terrier-os.rpi-imager.json
   ```
   Then download the release into an empty directory and run
   `sha256sum -c terrier-os-<version>.img.xz.sha256` there.
5. Copy the json from out/ over
   `karotz/lapinlibre/terrier-os.rpi-imager.json` and commit it (a PR): the address owners
   pasted into Imager reads this file, so the new build reaches them only
   once it is merged.
6. On the Terrier (its private repository), add the build to
   `TERRIER_OS_BUILDS` in its karotz module (`"<version>": "<short name>"`). The client (0.1.16 and
   later) reports `lapinlibre <version>`, and without this line the rabbit's
   page and the admin table call the rabbit "LapinLibre". That file is in the
   core: it goes out with the next grouped core deploy.
7. The update from the rabbit's page (Karotz client 0.1.17 and later).
   **By the CI** (since 1.0.3, 2026-12-21): attach the image and its
   `.sha256` to a draft release `terrier-os-<version>`, then run
   `release-terrier-os` by hand with the version (`gh workflow run
   release-terrier-os.yml -R ClaraVnk/nabaztag -f version=<version>`). It
   makes the package with the keys of the `release` environment, checks it
   (`--check`, `--verify-img`) and attaches `terrier-os-<version>.ota.tar`
   to the draft. **By hand**, as before:
   `python3 karotz/lapinlibre/make-ota.py out/terrier-os-<version>.img.xz out --priv ~/.nabaztag/karotz_signing_key.bin --mldsa-key <karotz ML-DSA PEM>`
   makes `terrier-os-<version>.ota.tar`, its manifest signed with the Karotz
   client key and, in `manifest.mldsa`, with its ML-DSA-65 key (OpenBao
   `apollo/nabaztag/karotz-signing-key-mldsa`; OpenSSL 3.5 or later): on
   Clara's explicit request only, as every signature. From client 0.1.28 a
   Karotz refuses a manifest without `manifest.mldsa`, and the Terrier does
   not offer it such a package (2026-12-10). A package signed before:
   `make-ota.py --resign out/terrier-os-<version>.ota --mldsa-key <pem>`
   adds it and writes the `.ota.tar` again.
   Check it (`--check out/terrier-os-<version>.ota --pub` the Terrier's
   `karotz_signing_pubkey.h` `--mldsa-pub` the Terrier repository's signing_pubkey_mldsa.pem, in its karotz/src), attach the `.ota.tar` to the release, then
   on the VPS: `podman cp` it into the core container's /tmp and run
   `podman exec terrier-core python3 -m terrier.terrieros /tmp/terrier-os-<version>.ota.tar`.
   It keeps the package only if it holds as the client checks it, and makes
   it the one offered (`/data/ota/terrier-os/LATEST`). Every Karotz on
   Terrier OS with an older build then sees "Update Terrier OS" on its
   firmware card. Prove it first in the emulator: `karotz/ota`,
   `OTA_MODE=package`.
8. Say in the release notes how an owner checks the image against the signed
   package, which the image's own MD5s and `.sha256` cannot show (they travel
   with it):
   ```sh
   python3 karotz/lapinlibre/make-ota.py --verify-img terrier-os-<version>.img.xz terrier-os-<version>.ota.tar
   ```
   The Karotz client's public keys are in `karotz/lapinlibre/keys/` (Ed25519
   and ML-DSA-65; OpenSSL 3.5 or later for the second, `--pub` alone checks
   the first). 2026-12-20, the 1.0.2 release: "23 files signed (Ed25519 +
   ML-DSA-65), the image is the signed build"; `test-make-ota.sh` refuses a
   key with a changed root filesystem or an extra file.

### The three rabbits at once

Every new rabbit feature is proven on the v1, the v2 and the v3:

```sh
tools/rabbits-proof.sh --terrier <terrier checkout> --v2 "<xmpp-tls-proof.sh inputs>"
```

One verdict per rabbit; one without its inputs is NOT RUN, never passed.

### A TagTagTag without its hardware

`firmware-arm/emulator/tagtagtag/nabd.sh` runs Pynab's own development
image and its nabd with the virtual I/O (it logs what the Pi Zero would do
with the LEDs, ears and sound), a PostgreSQL beside it, in one podman pod:
the bench for the Terrier's TagTagTag client. Debian by Clara's exception
(2026-11-27): the test bench only, nothing of it reaches a rabbit. On the
dev VM, from the repository root:

```sh
firmware-arm/emulator/tagtagtag/nabd.sh up      # nabd on 127.0.0.1:10543
firmware-arm/emulator/tagtagtag/nabd.sh logs    # what nabd did
firmware-arm/emulator/tagtagtag/nabd.sh down
```

### Issue #23, finding 5: the microphone and a lost session

`firmware-arm/emulator/tools/i23-lost-rt.sh` drives the add-on from outside
in step with a realtime run: it starts the rabbit's microphone at 20 s, the
scenario drops the session at 30 s, so the RT that would stop the capture
is the one the drop loses.

```sh
firmware-arm/emulator/tools/i23-lost-rt.sh 127.0.0.1:8080 &
./rabbit-vm scenarios/vm/i23-lost-rt.txt --eeprom ... --warren ...
```

### What a TLS 1.3 client would cost in flash

`firmware-arm/tools/cost/tls-size/mbedtls-size.sh` and `picotls-size.sh`
compile each library's TLS 1.3 client for the rabbit's CPU with -Os, as
object files (an upper bound: nothing linked), in `localhost/nab-qemu`:

```sh
bash firmware-arm/tools/cost/tls-size/mbedtls-size.sh /path/to/mbedtls
bash firmware-arm/tools/cost/tls-size/picotls-size.sh /path/to/picotls
```

## 5. The runtime bytecode

Details: [`bytecode/README.md`](../bytecode/README.md).

The two runtimes the warren serves, rebuilt from this repository:

```sh
# today's: baseline-https (Naboot 1.2.x) and baseline-tls (firmwares 1.0.0.x)
RUNTIME=https bytecode/build-bytecode.sh <tree> firmware-arm/tools/mtl_comp.py /tmp/baseline-https.hybrid
RUNTIME=tls   bytecode/build-bytecode.sh <tree> firmware-arm/tools/mtl_comp.py /tmp/baseline-tls.hybrid
# the control: the ones served now, byte for byte (prints match or not)
bytecode/reproduce-served.sh https /tmp/served-https.hybrid
bytecode/reproduce-served.sh tls   /tmp/served-tls.hybrid
```

The add-on ships both, built by these two commands: `nabaztag-violet/bootcode.https` and
`bootcode.tls` (checksums in its Dockerfile).

**The runtime release** (every Terrier takes it from GitHub, as Naboot;
2026-11-26): byte for byte the ones served, the manifest signed with the
Naboot key.

```sh
python3 bytecode/release-runtime.py build <YYYY.MM.DD> /tmp/rt     # reproduce-served.sh, both
python3 bytecode/release-runtime.py sign /tmp/rt                   # the signing machine only
python3 bytecode/release-runtime.py check /tmp/rt <Naboot public key hex>
gh release create runtime-<YYYY.MM.DD> /tmp/rt/* --latest=false --title "Runtime <YYYY.MM.DD>"
```

A new runtime: move its pin in `reproduce-served.sh` (and `KINDS` in
`release-runtime.py`) once it is served, then release it.

`<tree>` is a copy of `firmware-arm/vendor/openjabnab/bootcode`. A new
runtime is proven in the emulator against that control (same scenario, the
control first) before it goes to `/data/bytecode/`.

```sh
cp -r firmware-arm/vendor/openjabnab/bootcode /tmp/tree     # stock Violet sources
bash bytecode/build-bytecode.sh /tmp/tree firmware-arm/tools/mtl_comp.py /tmp/runtime.hybrid
```

The script applies every patch in order. It checks that each policy literal
(`xmpp-tls:0`, `xmpp-ota:0`, ...) is in the result exactly once, because the
Terrier flips them per rabbit. Prove it in the emulator (section 4,
`--bytecode`). Then serve it to one rabbit first: the Terrier's
RUNBOOK, "The runtime bytecode".

When an update does not install on a real rabbit and the emulator says it
should (2026-11-13: Naboot 1.2.0.0 on the HTTPS runtime), build a test
runtime that reports each step of the update to the warren, serve it to that
rabbit alone (`bytecode: <name>` in its settings, admins only), and read the
Terrier's log for `<ota>` while the owner clicks "Update this rabbit":

```sh
OTA_REPORT=1 bash bytecode/build-bytecode.sh /tmp/tree firmware-arm/tools/mtl_comp.py /tmp/otareport.hybrid
# announced N buffer-ok | received N | installing N | collected, verifying | signature ok, flashing
```

The last step logged is where it stopped; the next boot's reset report
(`verify`, `verify_ok`, `flash` in rabbit_events) says what happened after.
Never in a release: `bytecode/patch_ota_report.py`.

### Loading a new runtime without unplugging (RB)

`bytecode/patch_reload.py` (2026-11-23): the warren sends `RB` in the
session, the runtime calls Violet's reboot (sysReboot, the reset_uc an update
ends with), and the rabbit boots again on the runtime served now. The warren
side is `POST /api/rabbits/<mac>/reload` (Naboot v2 only). Proof, control
first (a runtime without the patch ignores RB):

```sh
cd firmware-arm/emulator
tools/xmpp-tls-proof.sh --terrier <terrier image with /reload> --bytecode <runtime.hybrid> \
    --emulator <emu of naboot-1.2.1.3> --elf <Nab.elf> --out /tmp/rl \
    --scenario scenarios/vm/xmpp-reload.txt --at 100 reload '{}'
# fix: "the rabbit restarts after its reset (reason 0)", a third "serving
# bytecode" and a new session in /tmp/rl/terrier.log; control: neither
```

### The bytecode optimiser (`mtl_opt`, 2026-12-24)

`firmware-arm/tools/mtl_opt.py` makes a compiled bytecode smaller without
changing what it does: a jump to a `ret` becomes the `ret`, a push made only
to be dropped goes, code no path reaches goes; no function or global is
ever renumbered. The apply-mods step `mtl_opt` runs it on the bootloader
after `mtl_compiler` (obj/dumpbc.c), so it frees flash: Naboot 1.2.1.6's
bootloader 24 677 -> 24 001 bytes. The modes `naboot-1.2.1.8-metal` (the test
image) and `naboot-1.2.1.9` (the next release, both below) take it.

```sh
python3 -I firmware-arm/tools/mtl_opt.py in.bin -o out.bin --stats
python3 -I firmware-arm/tools/test_mtl_opt.py         # also in tools/run-tests.sh
# every whole-rabbit scenario: as built, as built again (the emulator's own
# noise), optimised; the verdicts must be the same
flock -o ~/heavy.lock firmware-arm/emulator/tools/mtl-opt-proof.sh \
    --elf <bin/naboot-1.2.1.6/Nab.elf> --mode naboot-1.2.1.6
```

2026-12-24, 1.2.1.6: 60 PASS / 12 FAIL in all three runs, the same final
state for every scenario; transcripts with the same events 51/72 between the
two controls and 45/72 with the optimiser. The six that only the optimiser
moves were read: the heap starts 169 words earlier (676 bytes / 4), so the
GC runs at other moments; the same events, GC count and final state.

### A runtime checked before it is loaded (`vm_verify`, 2026-12-24)

The apply-mods step `vm_verify` adds `loaderCheck()` to the VM: the runtime
a warren sends is read rule by rule (sections inside the bytes, globals,
function starts, operands, locals inside their frame, globals by index,
jumps on an instruction of their own function, no function falling into the
next) before it replaces the bootloader. One broken rule: nothing is loaded
and the rabbit restarts, reset reason 7. A call to a function number past
the table restarts it too, reason 8. In the modes `naboot-1.2.1.8-metal` and
`naboot-1.2.1.9` (below).

```sh
# the real runtime under both (same verdicts), then six runtimes each broken
# on one rule (tools/mtl_mutate.py): the fix must refuse every one
flock -o ~/heavy.lock firmware-arm/emulator/tools/vm-verify-proof.sh \
    --elf <bin/naboot-1.2.1.6/Nab.elf> --mode naboot-1.2.1.6
```

2026-12-24, 1.2.1.6: 60 PASS / 12 FAIL with and without, same final state
everywhere; the six broken runtimes refused (reason 7), where the control
ran five of them to RUN and crashed on the truncated one. Flash: +687 bytes
(loaderCheck at -Os), about what `mtl_opt` frees (676).

### Naboot 1.2.1.8-metal (test image, 2026-12-24)

1.2.1.8 plus `mtl_opt` and `vm_verify`, for Nabazprout only. Its bootloader
is mtl_opt(1.2.1.8's) byte for byte but the build date (bootbc.py on both
ELFs, `cmp`: 4 bytes, the timestamp). Nab.bin 123,692 -> 123,648 bytes.

```sh
./build.sh --mode naboot-1.2.1.8-metal --remote <dev-vm> --runtime podman
flock -o ~/heavy.lock firmware-arm/emulator/tools/mtl-opt-proof.sh \
    --elf <bin/naboot-1.2.1.8/Nab.elf> --mode naboot-1.2.1.8-metal
flock -o ~/heavy.lock firmware-arm/emulator/tools/vm-verify-proof.sh \
    --elf <bin/naboot-1.2.1.8-metal/Nab.elf> --mode naboot-1.2.1.8
```

2026-12-24: mtl-opt-proof 63 PASS / 9 FAIL in all three runs, SAME verdict
and final state for every scenario (the nine need a warren the script does
not start, kx or TLS); transcripts alike 52/72 between the controls, 49/72
with the optimiser. vm-verify-proof on the metal ELF: 63 PASS / 9 FAIL with
and without, same final state; the six broken runtimes refused (reason 7),
where the control ran five to RUN and crashed on the truncated one.

Signed by the release workflow (by hand, `-f mode=naboot-1.2.1.8-metal`,
run 51680490500) as a **draft** release, never published: its Nab.bin is the
build above but the build date (6 bytes, twice the stamp), both signatures
verify (`verify_sim.py`, `--slh-header`). Offered to Nabazprout alone as
`naboot-<mac>.signed.sim` in the Terrier's OTA directory (`podman cp`).

2026-12-25, Nabazprout: the image went over inside the TLS session (123,648
bytes, 3.3 s), the rabbit restarted on it (its boot URL's `z=` is the build
date, 2612242244, the Terrier logged it "confirmed running"), then TLS 1.3,
the runtime served, the session bound and sounds played inside it. Still to
see on the rabbit: ears, sound and button, and a day without a drop.

### Naboot 1.2.1.9 (the next release, 2026-12-29)

`naboot-1.2.1.9` is 1.2.1.8 plus `mtl_opt` and `vm_verify`: the steps of
`-metal` under a number of its own. Built from main, it also has the setup
page of #387. Not signed, not released, on no rabbit yet; what the metal
image still has to show on Nabazprout (above) comes before its release.

```sh
./build.sh --mode naboot-1.2.1.9 --remote <dev-vm> --runtime podman     # and naboot-1.2.1.8, the witness
flock -o ~/heavy.lock firmware-arm/emulator/tools/mtl-opt-proof.sh \
    --elf <bin/naboot-1.2.1.8/Nab.elf> --mode naboot-1.2.1.9
flock -o ~/heavy.lock firmware-arm/emulator/tools/vm-verify-proof.sh \
    --elf <bin/naboot-1.2.1.9/Nab.elf> --mode naboot-1.2.1.9
STEPS=$(python3 firmware-arm/emulator/tools/emu-steps.py naboot-1.2.1.9) \
    firmware-arm/emulator/tools/config-wifi-pick.sh <bin/naboot-1.2.1.9/Nab.elf>
fs flash --resident <1.2.1.8 Nab.elf> --image <1.2.1.9 Nab.elf> --expect BOOTS-NEW   # fs: the 1.2.1.8-space section
```

2026-12-29, away from the dev VM, with neither Rocky nor Arm's tarball: the
Dockerfile's and Containerfile's steps run natively on Ubuntu 24.04, with
Ubuntu's gcc-arm-none-eabi 12.2.rel1. The witness for that compiler: 9a026e2's
`-metal` rebuilt with the CI's build mark has the size of the signed image,
123,648 bytes, 722 of them different. Rebuild with `build.sh` before a release.

- Nab.bin: 1.2.1.8 from this main 123,724 bytes, 1.2.1.9 123,680 (3,296
  spare); preflight passes on both. The bootloader is mtl_opt(1.2.1.8's)
  but for the version digit and the build date (`cmp`: 9 bytes).
- vm-verify-proof: 63 PASS / 9 FAIL with and without the check, same final
  state (the nine fail without the check too); the six broken
  runtimes refused (reason 7), where the control ran five and crashed on the
  truncated one; the TLS, HTTPS, OpenJabNab, Violet and first hybrid runtimes
  all accepted, same final state as the control.
- mtl-opt-proof: 63 PASS / 9 FAIL in all three runs, the same verdict and final
  state for every scenario; transcripts alike 47/72 between the two controls
  and 47/72 with the optimiser.
- config-wifi-pick: PASS; the `-metal` image, before #387, FAILs.
- flashsim: 1.2.1.8 writes 1.2.1.9 and 1.2.1.9 writes 1.2.1.8 back, both boot.

Not run: `xmpp-tls-proof.sh` and the update inside the session, which need
the Terrier's image and, for the update, a signed one. Both belong to the
release (section 2).

## 6. The JTAG station

Details: [`firmware-arm/jtag/README.md`](../firmware-arm/jtag/README.md) and
[`firmware-arm/jtag/RUNBOOK.md`](../firmware-arm/jtag/RUNBOOK.md); wiring in
`firmware-arm/jtag/wiring.svg`.

```sh
./firmware-arm/jtag/station.sh setup          # once, on the Pi
./firmware-arm/jtag/station.sh check          # JTAG answers, the flash reads back
./firmware-arm/jtag/station.sh listen         # the live status line, no halt
./firmware-arm/jtag/station.sh dump out.bin   # what the rabbit really runs
./firmware-arm/jtag/station.sh flash firmware-arm/releases/naboot-1.2.1.0.signed.sim
```

Never halt a rabbit during its association (it can lose its Wi-Fi), never
arm the watchdog over JTAG, and read symbols only from the ELF of the build
that is in the rabbit.

## 7. A rabbit that does not come back

[`firmware-arm/docs/RECOVERY.md`](../firmware-arm/docs/RECOVERY.md): the
setup page and the release first, the JTAG station last.

## Karotz: measure before installing

A factory Karotz (no network, no SSH) is read with a USB key before anything
is installed on it: `karotz/measure-key/README.md`
(`sh karotz/measure-key/make-key.sh /Volumes/KAROTZ`). Read-only on the
rabbit; the flash copy and the readings land on the key under `measure/`.

### Config mode is a captive portal

`emulator/tools/config-captive.sh firmware-arm/bin/naboot-1.2.1.0/Nab.elf`
runs `scenarios/vm/config-captive.txt`: a phone on the rabbit's setup network
asks the rabbit's DNS for `captive.apple.com` and
`connectivitycheck.gstatic.com` (with an EDNS record, as iOS sends one), then
fetches `/hotspot-detect.html`. Both names must resolve to 192.168.0.1 with no
additional record echoed, and the probe page must get the setup page (200):
that is what makes a phone open the setup page by itself. Before the
`captive` mod (2026-11-20) nothing answered on port 53, and Chrome on iOS
refused the network ("Internet déconnecté"). Cost: 392 bytes of flash.

### A stopped USB host restarts the rabbit

`emulator/tools/usb-watch-proof.sh firmware-arm/bin/naboot-1.2.1.0/Nab.elf`
runs `scenarios/vm/usb-host-stop.txt` with the 1.2.1.0 steps
(`firmware-arm/emulator/tools/emu-steps.py`): the emulated USB host runs 12 s with no reset, then
stops; the firmware must restart with reason 5 (`usb_watch`, 25 radio-timer
ticks: 5 s on the rabbit, 10 s in the emulator, whose tick is 400 ms).
Measured cause, 2026-11-20 over JTAG on Nabazprout: HcControl 0 and
HcFmNumber frozen after the JTAG wires were plugged into the running rabbit;
the radio went silent, COMRAM filled with unsent frames, and the scan sat on
channel 1 until the mains.

`naboot-1.2.1.0-tel` is the release plus `dcc_telemetry`, for the JTAG
station only (listen.sh): the first warm boot after an OTA left the radio
deaf twice on Nabazprout (2026-11-18, 2026-11-20).

### A stricter access point: the EAPOL replies' length (Livebox 4)

`firmware-arm/emulator/tools/livebox-check.sh` (usage in its header) runs every
`scenarios/vm/livebox-*.txt` under the runtime VM. `livebox-wpa2-strict-eapol.txt`
puts `strict-eapol` on the virtual AP: it drops an EAPOL-Key frame whose
declared body is longer than its fields and key data. Before the
`eapol_exact_body` step every reply the rabbit sent declared 28 bytes too
many (the key_data member counted on top of the key data), and that
scenario ended in EAPOL, which is Lapinou's diagnostic behind a Livebox 4
(issue #163, 2026-11-20: E1, k0, D0/0/0; the same rabbit joins a GL.iNet in
access-point mode behind it). hostapd only checks that the key data fits.
With the step, the seven scenarios and `make check` pass. Whether the Livebox
4 is that strict is for a rabbit on one to tell: `naboot-1.2.1.1` is 1.2.1.0
plus this step. It joined Lapinou's Livebox 4 on 2026-11-20 at 23:39.

### An AP offering WPA and WPA2 together (MikroTik)

`firmware-arm/emulator/scenarios/mikrotik-wpa-wpa2.txt`, in `make check`:
`wpa1-too` makes the virtual AP add the WPA1 vendor element (CCMP) after its
RSN element, as RouterOS does with `wpa-psk,wpa2-psk`, and refuse a WPA1
request for TKIP (status 41, as hostapd). Before the `scan_prefers_rsn` step
the scan took such an AP for WPA: configured WPA, the rabbit refuses it
(`no_tkip_pairwise`); configured WPA2, OPnetAuth never calls netAuth. Lapinou's
line behind his MikroTik (issue #163, 2026-11-21): W0 a0 e20, scanning
forever. To see it fail, build the image with run.sh's STEPS minus
`scan_prefers_rsn`. `naboot-1.2.1.2` is 1.2.1.1 plus this step; until a
rabbit runs it, the AP set to WPA2 only is the workaround.

### Setting up a Nabaztag v1's Wi-Fi from a Raspberry Pi

`firmware-arm/v1-setup/v1-setup.sh` (README there): a Pi on Ethernet with a
USB Wi-Fi dongle joins the rabbit's ad hoc setup cell (`nabaztagXX`, head
held at power-on, belly blinking blue) with its BSSID pinned and the address
192.168.0.2, sets the server (`b.htm?a=<host>&b=<port>`, not a field of the
page) then the network (open or WEP, DHCP or fixed addresses) with "Update
and start". Phones and Macs cannot join an ad hoc cell; the Pi's own Wi-Fi
is borrowed and put back.

```sh
./firmware-arm/v1-setup/v1-setup.sh find
./firmware-arm/v1-setup/v1-setup.sh set --ssid "<open network>"   # server: terrier.cyberloutre.fr:80
```

2026-11-24, Lazare (1.4b): its configuration had been wiped by a trial of
the native firmware (`firmware-arm/v1-native`, which then wrote the serial
flash where Violet keeps it); the same steps by hand from the Pi
(EW-7811Un, rtl8192cu) restored it: server `terrier.cyberloutre.fr:80`,
network open, DHCP, "Starting...". The first join carried no traffic until
the dongle was plugged in again. The native firmware must keep Violet's
configuration pages, or save and restore them, before it is tried again.

### A Nabaztag v1 on a WPA2/WPA3 network: the ESP32-C3 relay

`firmware-arm/v1-relay/` (README.md there). Nothing flashed in the rabbit:
an ESP32-C3 board beside it joins the house network and offers the
rabbit a cell of its own, which reaches the Terrier and nothing else.

Two boards (`firmware-arm/v1-relay/main/board.h`; the README's "Which
board"): the ESP32-C3 SuperMini, the default, the one proven on a rabbit;
and Seeed's XIAO ESP32C3, the one with an EU declaration of conformity
(RED 2014/53/EU:
[SKU 113991054](https://files.seeedstudio.com/Seeed_Certificate/documents_certificate/113991054-EUDOC.pdf),
[SKU 102010572](https://files.seeedstudio.com/Seeed_Certificate/documents_certificate/102010572-EUDOC.pdf)).
`BOARD=xiao` in front of a command is the XIAO; nothing in front, the
SuperMini. A XIAO has no antenna of its own (plug the supplied one on its
U.FL socket first) and no light (its state is at the end of `status`, in
words). The radio's settings are the same on both and stay inside the
board's stock ones: no country set, 8 dBm by default, never above 20.

Installing one (Mac, Linux or a Raspberry Pi, the C3 on USB):

    sh firmware-arm/v1-c3/c3.sh setup                  # once
    sh firmware-arm/v1-c3/c3.sh flash violet           # writes the relay (SuperMini)
    BOARD=xiao sh firmware-arm/v1-c3/c3.sh flash violet   # or: on a XIAO, its antenna on
    sh firmware-arm/v1-c3/c3.sh wifi "SSID" "PASSWORD" # the house's Wi-Fi
    sh firmware-arm/v1-c3/c3.sh rabbit                 # the relay sets the rabbit up

The XIAO's image is in no release yet (0.3.0 has the SuperMini's only):
build it first, `BOARD=xiao sh firmware-arm/v1-relay/build.sh` on the dev
VM, which leaves it in out-xiao/ beside the SuperMini's out/ (build
outputs, not in git); `flash` takes it from there.

Before `rabbit`: unplug the rabbit, plug it back in with its head held down
(belly blinking blue), the C3 beside it. The relay joins the rabbit's ad
hoc setup cell by hand (no Pi, no dongle), checks it is a Nabaztag's, writes
its server and its network (`terrier-XXXX`, open, DHCP), reads them back
and starts it; its telemetry comes on the same line (`rabbit: ...`, ending
`rabbit set-up: done` or the reason). The same from the relay's page
("Régler le lapin") or a second short press on BOOT while the set-up cell
is up. `status` on a relay that has just started waits for the house.

Building and proving it:

    sh firmware-arm/v1-relay/test/run.sh       # the rules, the set-up's gates and each board's light on the host, and their controls
    sh firmware-arm/v1-c3/test-usb.sh         # c3.sh's USB talk against the relay's parser (a XIAO's status line too)
    sh firmware-arm/v1-relay/test/page-shots.sh   # its page, every state, fr/en, light/dark (PNG)
    sh firmware-arm/v1-relay/build.sh          # the image (dev VM), with the hook and board checks; BOARD=xiao: the XIAO's
    sh firmware-arm/v1-relay/box/render.sh   # the box's STLs; box/preview.sh its picture (GPU); BOARD=xiao [ANTENNA=slot]: the XIAO's
    cd firmware-arm/emulator && tools/v1-relay-board-proof.sh   # dev VM, ~10 min with the two builds (--no-build: 2 min), PASS/FAIL:
    # both boards' images, as flashed, in Espressif's QEMU for the C3 under gdb
    # (tools/v1_relay_board_gdb.py): the light's pin (GPIO8, the witness; GPIO10
    # on a XIAO) and no other, the five blinks, BOOT on GPIO9 and what a press
    # asks for, the status line; control: the SuperMini's image held to the
    # XIAO's fails. No radio there: the Wi-Fi's start is stepped over, and
    # nothing is learnt about the XIAO's antenna
    cd firmware-arm/emulator && tools/v1-relay-setup-proof.sh   # dev VM, ~5 min, PASS/FAIL:
    # the relay's own IBSS, ARP, TCP and set-up (built for the host) against
    # Violet's 2.0b and 1.4b in setup mode (nabv1 --press 0 1 --air 47001 47002:
    # the card's ad hoc cell as 802.11 frames on UDP), clean and with 20 % of
    # the frames lost; controls: ToDS set is dropped, no setup mode = nothing sent

2026-12-23: the production image does not start by itself in that QEMU
(esp_develop_9.0.0_20240606). It waits for ever in
`adc2_init_code_calibration`, a constructor the Wi-Fi's PHY links in, run
before `app_main`: QEMU has no SAR ADC (seen with gdb attached). The board
proof returns from it; the bridge's proofs never met it because their
build puts QEMU's Ethernet in the Wi-Fi's place. Nothing has run on a real
XIAO yet: the README's "What only a XIAO will tell" is the list for the
first one.

The option, a Nabaztag:tag (v2) behind the relay (0.3.0, not released; a
v2 on Naboot that a mesh drops): the cell on WPA2-PSK/CCMP, 802.11b/g, and
the Terrier's XMPP ports opened in the guard. Off by default; a v1 cannot
join a WPA2 cell.

    sh firmware-arm/v1-c3/c3.sh cell wpa2 "KEY"   # 8 to 63 characters, no space; or the relay's page, "Option"
    sh firmware-arm/v1-c3/c3.sh cell open         # back to a v1's cell
    # then the rabbit's own page: network terrier-XXXX, WPA2, that key, DHCP

    cd firmware-arm/emulator && tools/v2-relay-wpa2-proof.sh   # dev VM, ~3 min, PASS/FAIL:
    # Naboot 1.2.1.8's 802.11 against hostapd 2.11's own authenticator
    # (Containerfile.hostapd, hostapd/hostapd_auth.c: the code ESP-IDF's
    # soft-AP forked) set as the relay sets its cell; PMF capable too; out and
    # back; control: a wrong key never passes (scenarios/hostapd/)
    tools/v2-relay-wpa2-proof.sh --terrier ghcr.io/claravnk/terrier:latest \
        --bytecode <runtime.hybrid> --elf <bin/naboot-1.2.1.8/Nab.elf>
    # ~12 min more: a whole v2 on that cell, DHCP, the Terrier by name through
    # the relay's own guard.c (rabbit-vm --relay, src/relaygw.c), plain XMPP
    # then TLS 1.3 PSK on a real Terrier on 80/5222/5223 (xmpp-tls-proof.sh
    # --private-net); control: the option off, XMPP refused (--relay-v1)

No C3 radio in an emulator: the soft-AP's own beacon and association, the
cell's channel following the house's, the NAT under a v2 and the boot over
443 wait for a C3 beside a v2.

2026-12-22, first run of 0.1.0 on a real C3: at 20 dBm an iPhone never
associated with `terrier-reglage-XXXX`, at 8 dBm at the first try (8 is
the default since 0.2.0, on the bridge too); and every `c3.sh status`
restarted the relay (DTR dropped before RTS at the port's opening).

### A Nabaztag v1's serial log on a Raspberry Pi

`firmware-arm/v1-serial/` (README there): two jumpers from the v1's header J3
(its PIC's UART1, 9600 baud; pin 4 TX and pin 2 GND on Violet's FCC
schematic) to the Pi's pin 10 (RXD) and pin 6 (GND), drawn by
`mkwiring.py` into `wiring.svg`; `listen.sh` prints the log on the Pi, each
line timed. Read only: nothing is sent to the rabbit, the Pi does not power
it. Our v1 runs firmware 1.4b (`v=14` in its polls, 2026-11-21); the
emulator's dump is 2.0b.

### A Nabaztag v1's Wi-Fi through an ESP32-C3 (the bridge on J3)

`firmware-arm/v1-esp32/` (README there): an ESP32-C3 on J3 does the Wi-Fi,
the PIC runs the native firmware built `LINK=esp`. `build.sh` builds it
(`--bench HOST:PORT` for the bench image), `flash.sh` writes it by USB.
Proofs: `firmware-arm/emulator/tools/v1-esp32-proof.sh` (the
bridge's model), `firmware-arm/emulator/tools/v1-esp32-tty-proof.sh` (its
`link.c` on a pseudo-terminal, the emulator's `--esp-tty` path), and with the
board on USB `firmware-arm/emulator/tools/v1-esp32-bench.sh` (the real radio,
the emulated PIC), `firmware-arm/emulator/tools/v1-ring-proof.sh` (the
Terrier's ring over MQTT: a poll within a second of it),
`firmware-arm/emulator/tools/v1-reborn-colours-proof.sh` (the adoption
key's five colours on the PIC's LEDs while the key is pending, below). The
README's "On the bench" is the order to follow when the boards arrive,
before the rabbit is opened.

#### A v1 Reborn's updates and restart, from the Terrier's page

Design: `firmware-arm/v1-esp32/REBORN.md` 6. Four proofs, none on hardware:

```sh
cd firmware-arm/emulator
tools/v1-bridge-update-proof.sh                    # PASS v1-bridge-update, ~15 min after the builds
tools/v1-reborn-update-proof.sh                    # PASS v1-reborn-update, ~6 min
tools/v1-reborn-release-proof.sh --terrier ~/Projects/terrier  # PASS v1-reborn-release, ~2 min
tools/v1-reborn-first-ota-proof.sh [commit]        # PASS v1-reborn-first-ota, ~5 min
```

- `v1-bridge-update-proof.sh` (driver `v1_bridge_update_proof.py`, warren
  `v1_reborn_warren.py`): the bridge's image in Espressif's QEMU, built
  twice (`build.sh --kx-proof HTTP PSK 9.9.9` gives the same code another
  version) with the proof's own signing keys, a pair for the bridge's
  images and another for the PIC's. A PIC that told no key has
  its image request sent on; after `K` never. Nothing asked while the
  adoption key is pending. A PIC image signed twice is fetched, checked,
  and given to the PIC with the loader's head under the PIC's key, byte
  for byte `mkimage.py`'s; other keys, the bridge's own keys, the bridge's
  domain, a byte changed, another board: refused, said (`pf=`), the PIC
  given nothing. The bridge's own: other keys (the PIC images') or cut
  half way refused and said (`bf=`);
  restart taken once; a signed image taken, run, kept after 30 s; the older
  version taken back; an image cut before its 30 s undone by the
  bootloader and said.
  Until 2026-12-23 it failed about one run in two, the bridge silent on its
  line or its network right after a start, never the same one. Neither the
  firmware nor the merge with main (`tools/v1-bridge-update-ab.sh <checkout
  A> <checkout B> 12`: two trees' bridges built once, the cases twelve
  times each, 7 of 12 both): `V1_PROBE=1 tools/v1-bridge-update-proof.sh`
  (`v1_bridge_probe.py`, QEMU's gdb stub, the build's own ELF) read both
  locks free, 51 bytes waiting in UART1's FIFO with its interrupt raised
  and enabled, the Ethernet's too, none seen by the CPU. The emulator the
  IDF's `tools.json` names (esp_develop_9.0.0_20240606) loses interrupts:
  one raised while another is on its way to the CPU is looked at again
  only when the guest writes `mstatus` or the threshold
  (QEMU's esp32c3_intmatrix.c), which an idle bridge does not. The
  Containerfile now takes Espressif's 9.2.2 (`QEMU_REL`, checksum pinned),
  which looks again each time the CPU takes an interrupt. Measured on the
  same builds, a run of one then a run of the other: 7 of 14 under 9.0.0,
  20 of 20 under 9.2.2. `V1_OUT=<directory>` keeps the proof's builds and
  runs its cases again on them, `V1_BRIDGE_SRC` proves another checkout's
  bridge, and `V1_QEMU=<a qemu-system-riscv32 under V1_OUT>` runs the
  cases under another release (its tarball from
  github.com/espressif/qemu/releases, unpacked there, runs as it is in the
  image): the control, to see the silence again. The cases' first line
  says which emulator ran.
- `v1-reborn-update-proof.sh`: the PIC's side in the v1 emulator, built
  `LINK=esp`, behind the bridge's model: `K` at each start, an update
  through the line, a bad head refused by the loader, back to the older
  version, `mkimage.py raw` plus the head equal to the served image,
  frame 1A. `v1_native_warren.py --once POLL HEX` puts frames in one
  answer, counted from the warren's start (a restart asked once).
- `v1-reborn-release-proof.sh`: what the workflow `release-v1-reborn`
  publishes, with keys of the proof's own (a PIC pair; a bridge's pair
  signs the same image and is refused), and the Terrier's `releases.py`
  taking it from files.

- `v1-reborn-first-ota-proof.sh`: the PIC image a Reborn was written with
  before 0.4.0 (built from its commit, loader included; default e7dd619,
  Lazare's of 2026-12-22: v30, `cp=0F`) takes this tree's over the air
  behind the bridge, under the rabbit's own key, and the new one tells the
  bridge its key; under another key the old loader refuses and v30 runs
  on. So: no PICkit for a rabbit whose key the Terrier holds.

`V1_EMULATOR=<name>` gives these proofs an emulator image of their own:
two checkouts proving at once build `nabaztag-v1-native` over each other,
and one from before `K` does not answer it (2026-12-22, "v31 did not tell
its key" twice). `V1_KX_PORT` and `V1_KX_WARREN` do the same for
`v1-reborn-kx-proof.sh`'s ports and warren, `V1_PORT` for
`v1-bridge-update-proof.sh`'s (28486 and the next; its warren is named
after it).

A release, each a draft to prove then publish (the Terrier takes only
published, stable ones, within six hours or at "Check GitHub now" on its
Admin page; nothing reaches a rabbit before its owner's click). Each
workflow signs with a pair of its own, secrets of the `release`
environment (Clara, 2026-12-23: "des clés dédiées": one pair leaked signs
one kind of firmware, and each is replaced without the other):

| | secrets (`release` environment) | Bao | public halves, in the tree |
|---|---|---|---|
| the bridge (`release-v1-bridge`) | `BRIDGE_ED25519_PEM`, `BRIDGE_MLDSA65_PEM` | `apollo/nabaztag/v1-bridge-keys` | `firmware-arm/keys/bridge_pubkey.h` |
| the PIC (`release-v1-reborn`) | `REBORN_ED25519_PEM`, `REBORN_MLDSA65_PEM` | `apollo/nabaztag/v1-reborn-keys` | `firmware-arm/keys/reborn_pubkey.h` |

The PIC images' pair was made on 2026-12-23 (Ed25519 public key
`783d125a…e0ac`). To replace it, as it was made (both workflows stop
without `reborn_pubkey.h`; a bridge built without it refuses every PIC
image; every bridge then needs an update before it takes a PIC image
signed with the new pair). The tool writes the private halves to files
(mode 600, never over a key that exists) and prints the public ones only;
OpenSSL 3.5 or later:

```sh
D=$(mktemp -d)                                   # not in a checkout
python3 firmware-arm/v1-esp32/tools/sign-bridge.py keys-pic "$D"
cp "$D/reborn_pubkey.h" firmware-arm/keys/       # committed: every bridge is built with it
bao kv put apollo/nabaztag/v1-reborn-keys ed25519_pem=@"$D/ed25519.pem" mldsa65_pem=@"$D/mldsa65.pem" \
  reborn_pubkey_h=@"$D/reborn_pubkey.h"          # the fields of v1-bridge-keys, by the same names
gh secret set REBORN_ED25519_PEM --env release < "$D/ed25519.pem"
gh secret set REBORN_MLDSA65_PEM --env release < "$D/mldsa65.pem"
rm -rf "$D"                                      # the private halves stay in Bao and the environment only
```

The Terrier checks a release's PIC images before it keeps them, with the
Ed25519 half of this pair: its copy (v1_reborn_pubkey.h, in the Terrier's
repository) goes with it.
Then:

```sh
# the bridge: BRIDGE_VERSION in firmware-arm/v1-esp32/main/bridge.h, merged, then
git tag v1-bridge-0.4.0 && git push origin v1-bridge-0.4.0      # workflow release-v1-bridge
# the PIC (the tag's number is the poll's v=)
git tag v1-reborn-32 && git push origin v1-reborn-32            # workflow release-v1-reborn
```

A Reborn written before 0.4.0 (Lazare) gets its first PIC image that says
`K` over the air, once, the older way: the Terrier is given the key that
went into its EEPROM with the firmware (the file given to
`build-rabbit.sh`, or `firmware-arm/v1-native/keys/test-rabbit.key` for a plain `make full`),

```sh
python3 -m terrier.v1native set-key <mac> 25 <64 hex digits>     # in the Terrier's container
```

and its owner chooses the version on its page: the PIC asks, its bridge
(0.3.0, or 0.4.0 for a PIC that told no key) sends the request on, the
Terrier serves the release's image under that key. From that image on the
PIC tells its bridge the key, the bridge (0.4.0: from its own page, on
the access point's side, or by USB, once) checks the two signatures, and
the Terrier's copy of the key is no longer used. Only a rabbit whose key
is lost needs the PICkit once more
(`LINK=esp sh firmware-arm/v1-native/build-rabbit.sh x x <key file>`).

The bridge's own updates are signed twice (Ed25519 + ML-DSA-65, README
"The bridge's own updates"). Proof, in Espressif's QEMU for the C3: a
signed image taken and run after a power cut; unsigned, other keys, a byte
changed, either signature alone refused, the old image still running:

```sh
cd firmware-arm/emulator && tools/v1-bridge-sign-proof.sh    # PASS v1-bridge-sign
```

The adoption key and the TLS 1.3 PSK session of a "v1 Reborn"
(REBORN.md beside the bridge's README; bridge 0.3.0, not released). Proof, in
the same QEMU with its Ethernet as the network, a script as the PIC and a
warren speaking the Terrier's kx.jsp and TLS port (image
`python:3.13-alpine`, pulled; `cryptography` installed in it at each run):
the hybrid exchange (adoption v3, commit-then-reveal, as Naboot's
`kx_commit`), the key's state and colours told to the PIC in `S` and asked
of the Terrier inside the session while pending (case `state`), the key
kept over a power cut, polls and a sound inside TLS,
a cut sound, a rejected key, 409, a tampered ciphertext, an offer without
a commitment, a nonce that is not the committed one, and a server without
kx.jsp. About eight minutes after the first build.
`--terrier` runs the warren on a Terrier checkout's own `kx.py`:

```sh
cd firmware-arm/emulator && tools/v1-reborn-kx-proof.sh      # PASS v1-reborn-kx
tools/v1-reborn-kx-proof.sh --terrier ~/Projects/terrier     # the same, the Terrier's code
```

The colours on the rabbit (REBORN.md, 2): the PIC's side, in the v1
emulator, with the bridge's model (`firmware-arm/emulator/v1/esp.c` around the bridge's own
`link.c`) saying what the key is and when (`--esp-kx-at SECONDS STATE
COLOURS`: 0 none, 1 pending, 2 confirmed, 3 refused; `--esp-old-s`: a
bridge of before, nine bytes in `S`). The script works out the TLC5922's
on/off word and dot correction from the colours and reads them in the
emulator's `leds:` and `leds dc:` lines: shown while pending, orange's
green at 0x40, no breath meanwhile, gone within 6 s of a confirmation or
a refusal, new colours after a new exchange, the same on a bad line;
nothing shown without a key or behind an older bridge; the card's build
not a byte bigger. About three minutes:

```sh
cd firmware-arm/emulator && tools/v1-reborn-colours-proof.sh  # PASS v1-reborn-colours
```

Both halves real, one against the other
(`firmware-arm/emulator/tools/v1-reborn-rabbit-proof.sh`): the PIC's
firmware in the v1 emulator, its line (`--esp-tty`, through socat) on the
UART1 of the bridge's image in QEMU, the same warren. The PIC polls, the
bridge adopts and carries the poll inside TLS, the PIC's LEDs show the
colours the warren holds for the page, the key's state is asked and
taken, the owner confirms and the colours go, then says they differ: three
refusals, a new exchange, the new colours on the LEDs. At the wall clock's
pace, about four minutes after the builds; the PIC is built with
`SERVER_NAME` 10.0.2.2, QEMU's name for the machine it runs on.

`--terrier-image` puts a real Terrier in the warren's place: its core, its
site and a PostgreSQL 17 in a pod, started as the Terrier's own
v1-reborn-proof tool (its run.sh) starts them, the bridge built for its ports
(8080 and 5223 inside the pod); the owner's yes and no are the store's
(`kx_decide`, `rabbit_keys.state`), the colours its `kx_get`. The image is
built in a checkout of the Terrier (2026-12-22: PASS against its branch
site/v1-reborn; the adoption code's sound was fetched and played inside
TLS on the way):

```sh
cd firmware-arm/emulator && tools/v1-reborn-rabbit-proof.sh   # PASS v1-reborn-rabbit
# in the Terrier's checkout: podman build -t localhost/terrier:v1-reborn-proof .
tools/v1-reborn-rabbit-proof.sh --terrier-image localhost/terrier:v1-reborn-proof
```

The bridge's QEMU is Espressif's 9.2.2 (`firmware-arm/v1-esp32/Containerfile`):
9.0.0_20240606, which the IDF installs, loses interrupts and left the
bridge silent about one run in two, with `-icount 3` (kept,
`firmware-arm/emulator/tools/v1_reborn_pic.py`) or without. A bridge that "does not answer
'R'" is first an image built before 2026-12-23: `podman run --rm
v1-esp32-idf qemu-system-riscv32 --version`.

### A v1 Reborn's everyday functions (the PIC behind its bridge)

What a Naboot rabbit and a Karotz do that the v1 behind its bridge did not,
each proven in the v1 emulator (the native firmware built `LINK=esp`, the
bridge's own `link.c` around a model of its Wi-Fi), each tool PASS or FAIL,
from `firmware-arm/emulator`:

```sh
tools/v1-reborn-diag-proof.sh      # PASS v1-reborn-diag
tools/v1-reborn-noserver-proof.sh  # PASS v1-reborn-noserver
tools/v1-reborn-presses-proof.sh   # PASS v1-reborn-presses
tools/v1-reborn-long-sound-proof.sh  # PASS v1-reborn-long-sound
tools/v1-reborn-api-proof.sh       # PASS v1-reborn-api
tools/v1-reborn-chor-proof.sh      # PASS v1-reborn-chor
tools/v1-reborn-scenes-proof.sh    # PASS v1-reborn-scenes
tools/v1-reborn-server-proof.sh    # PASS v1-reborn-server
```

- `v1-reborn-diag-proof.sh`: the bridge's own state (version, signal,
  channel, Wi-Fi losses, minutes up, why it started, the line's counters)
  in every poll as `bt=`, none behind an older bridge; the poll after a
  sound with every report; `eh=` once; a sound offered while asleep left
  with the Terrier; a request longer than one payload in two writes. The
  bridge's side of it (the twelve bytes in `S`) is the case `tel` of
  `firmware-arm/emulator/tools/v1-reborn-kx-proof.sh`, in QEMU.

- `v1-reborn-noserver-proof.sh`: no server as a Naboot rabbit says it.
  Two minutes after the last answered poll with the Wi-Fi up, the nose and
  the belly blink violet and the base breathes green (read off the LED
  driver's outputs and its dot correction), gone at the first answered
  poll; never with the Wi-Fi down, never asleep. The emulator's
  `--esp-server-down AT SECONDS` takes the server away (0 seconds: for
  good). About fifteen minutes.

- `v1-reborn-presses-proof.sh`: the head button. With the Terrier's ring
  live (polls 30 s apart) a click, a double click and a long press are each
  in a poll opened within a second, once; three presses in a row ask the
  bridge for its access point and tell the Terrier nothing, with and
  without the ring. About six minutes.

- `v1-reborn-long-sound-proof.sh`: a sound of more than 7.5 s. 30 s and
  59.9 s fetched whole through the bridge (the second with an answer lost
  and one corrupted on the line) and played without a gap in the OKI's
  FIFO, in their own time, the CRC of what came in `sc=`; 60.1 s refused
  and never fetched; `cp=01` in the polls. It prints the fetch's pace
  (6.2 kB a second on 2026-12-22). About ten minutes.

- `v1-reborn-api-proof.sh`: what the Terrier's API asks beyond sounds and
  ears. The nose (frame 17): one flash of the top LED every two seconds,
  or two, over the breath, none once stopped. The volume (frame 18): the
  OKI's register 63 as said, the switch's own level with FF, silent on the
  switch still silent. The five LEDs for 20 s, with the frame the
  Terrier's `/leds` makes (the Terrier's own tests hold the same bytes). The warren's `--frames FROM TO HEX` gives any frame to the
  polls FROM to TO. About six minutes.

- `v1-reborn-chor-proof.sh`: a choreography (frame 19). By itself: each
  LED step at its tenth of a second, each ear asked at its own, the LEDs
  back a second after the last, the ear places of a poll answered
  meanwhile not taken. With a sound: it waits for it, starts with it, an
  ear turns and stops at its place under it, and the OKI's FIFO is never
  empty before the sound's end. With a sound that never comes: nothing
  plays. About five minutes.

- `v1-reborn-scenes-proof.sh [--terrier DIR]`: the Advent's door, each
  sound with its moves (2026-12-22: Lazare's had no light). The dance, one
  turn of the garland played again and again under an 18 s tune: every
  LED change at its tenth of a second over three turns, an ear forward by
  two holes every two seconds, one motor at a time, over with the tune,
  the tune whole. Then the gold door with the line that follows, its frame
  come with the second sound. And a frame that comes while one plays takes
  its place. The bytes are the Terrier's (`v1native.scene_body`; its
  own tests, test_v1_scenes, hold the same); `--terrier DIR` makes them
  again from that checkout. The warren's `--queue-frames HEX...` gives each
  queued sound its frames. `V1_IMG` names the emulator's image (two proofs
  at once on one machine). About five minutes.

- `v1-reborn-server-proof.sh`: changing the server. Saved on the bridge's
  page while the rabbit runs, it is opened at the next poll after the
  bridge is back (seen away, or restarted by its minutes up), the rabbit
  never restarted; frame 15 is not taken behind the bridge (nothing
  written, the same server at the next start). The emulator's
  `--esp-server-at SECONDS NAME` changes what `N` answers,
  `--esp-restart-at SECONDS` starts the bridge's minutes up again. About
  five minutes.

The bridge's set-up pages (`firmware-arm/v1-esp32/main/portal.c`) are
Naboot's for a v1: its style sheets taken from `firmware-arm/pages` at
build time (`firmware-arm/v1-esp32/tools/mkstyle.py`), its sections, in French or English by
Accept-Language. Proven on the same QEMU image, where port 8080 stands for
the access point's side and a list for the scan (no radio there):

```sh
cd firmware-arm/emulator && tools/v1-bridge-portal-proof.sh /tmp/portal   # PASS v1-bridge-portal
tools/v1-bridge-portal-shots.sh /tmp/portal /tmp/portal-shots             # each page beside Naboot's, phone and desktop
```

The same proof's last two cases are the serial number typed after a first
adoption (REBORN.md, 6; Lazare's bridge left a rabbit nobody owned on the
Terrier, 2026-12-22): `moved`, the bridge adopts as `0019dbdeadbe`, the
page is given `0019dbdeadbf`, it adopts again and tells the warren
(`firmware-arm/emulator/tools/v1_reborn_warren.py`) inside its new session
with the first key's HMAC, the warren drops the first pending key, and a
cold start says nothing more; `stays`, the same after the owner confirmed:
nothing said, the confirmed key still held. The Terrier's own rules (an
unowned row, a pending key, the tag) are its tests', fed the bridge's
request line.

mDNS on the same image (`firmware-arm/v1-esp32/main/mdns.c`):

```sh
cd firmware-arm/emulator && tools/v1-bridge-mdns-proof.sh /tmp/mdns   # PASS v1-bridge-mdns
```

The bridge's own name ("nabaztag-xxxx.local") said unasked and in answer to
a question; a server named in `.local` asked of the house's responder
(`firmware-arm/emulator/tools/v1_mdns_house.py`), then adopted and polled
on its key; a `.local` name nobody has failing to the PIC; a name that is
not `.local` never asked there. QEMU's user network carries no multicast:
in the proof's build the group is the machine QEMU runs on. Not proven
there: the multicast itself on a real Wi-Fi.

Every field saved and read back after a cold start (network typed or
picked, passphrase, serial number, HTTPS, fixed address, server, proxy);
nothing taken from the house's side (403); the server and the proxy only
after the PIC's `P` (the head button), as Naboot asks a press for them;
the proxy carrying a server with no kx.jsp and never the Terrier's
exchange, session or key state (`v1_portal_proxy.py` writes down what it
sees); the key and its colours never in a page. Not proven there: the real
scan, the access point's address test, the fixed address on the Wi-Fi
interface, a tunnel's handshake to its end (the proof's server has no
certificate).

### Terrier OS's install, run on a simulated flash (the ground of its update)

`firmware-arm/emulator/karotz/ota/` (usage in its Containerfile) boots the
Karotz's 2.6.32.71 on QEMU Versatile with nandsim cut as the Karotz's flash
(mtd1 3 MiB, mtd2 5 MiB, 128 KiB blocks; 2 KiB pages assumed), a released
Terrier OS image's own root filesystem as the initramfs (unpacked by
`uncramfs.py`: 7z dropped busybox's links, 2026-11-21), and its key's files
in /mnt/usbkey; a /usr stands for an installed rabbit's (the image's /usr,
settings, Wi-Fi, the client's folder `/usr/etc/conf/terrier` with a key and
a newer client). `init.sh` runs the key's own `autorun` and checks, after it
returns: the kernel and the root filesystem read back from the flash
(nanddump) equal the key's, the build is recorded, the settings, the Wi-Fi,
the adoption key and the client the Terrier sent are kept, the image's
client is shipped beside them. All ten pass on `v0.2.0-50` (2026-11-21). A
key placed outside `/usr/etc/conf` (an `install.sh` rabbit's `/usr/terrier`)
is wiped: the key check tells the two apart.

`OTA_MODE=package` (`podman run --rm -e OTA_MODE=package karotz-ota`) is the
update from the rabbit's page: no stick, the package in the client's folder
(`/usr/etc/conf/terrier/os-update`, which installs keep) bound on
/mnt/usbkey where the install reads its stick. The same ten checks pass, and
the package outlives the install, for the client to remove (2026-11-21).

`OTA_MODE=package-usr-terrier` is Gengar's case (2026-11-21, the first update
on a real Karotz): a client installed by `install.sh` lives in `/usr/terrier`,
which the install empties, and the package there went with it while the
install read it: "ERROR: the settings in lapinlibre.txt were not applied",
the red nose, the adoption key and the client lost. It fails as Gengar did;
the client (0.1.18) puts the package in `/usr/etc/conf/os-update` and refuses
when it does not live in `/usr/etc/conf` itself.

`karotz/lapinlibre/make-ota.py` makes that package from a released image (or
a key dir): the key's files and a `manifest` (version, build, then
`file <sha256> <size> <path>` per file), whose bytes the Karotz client key
signs into `manifest.sig` (`--priv`, on Clara's explicit request only).
`--check` does what the client will: the signature on the manifest alone,
then each file's size and sha256, nothing on disk it does not name. The
client never needs the 24 MB in RAM at once. `test-make-ota.sh` (usage in
its header) runs it with a throwaway key: made, signed, accepted, and
refused once one byte of the kernel changed. The package carries no
settings: its `lapinlibre.txt` is emptied (empty keeps the rabbit's), which
the test checks. The stick's own said `TERRIER=<host>`, and an update would
have rewritten the client's settings and drawn a new web password (found by
`karotz/ota-live`, 2026-11-21).

### Terrier OS's update with the whole rabbit running

`firmware-arm/emulator/karotz/ota-live/` (usage in its Containerfile, built
from the repository's root) boots a released Terrier OS for real on Linux
6.12 / QEMU Versatile: its own linuxrc, init, `startup.sh`, D-Bus, the
daemons and the controller (../fros's stand-ins for the devices), the
client from `/usr/etc/conf/terrier`, nandsim as the flash. Its only changes
to the rabbit (`root.sh`): /usr on a disk, QEMU's network card for the
Wi-Fi (with the loopback, which the client needs), the proof's hook before
`startup.sh`'s `exit 0`, and a `/sbin/reboot` that copies mtd1/mtd2 first.
Once up, `phase.sh` runs the install of `make-ota.py`'s package with the
client's own command (0.1.18), then the rabbit boots the root filesystem the
install wrote with the /usr it left. Checks: the client and the controller
run during the install; after it, the build runs and is recorded, the Wi-Fi,
voice, adoption key, client settings and the Terrier's client are kept, the
client and the controller run again. All pass on `v0.2.0-50` (2026-11-21,
about 25 minutes on dev-loutre). Not covered: the radio (Gengar lost its
Wi-Fi after the power cycle), the real flash's timing.
A build not released yet is the update when its key's directory is mounted
on `/key` (`podman run --rm -v ~/lapinlibre-work/usbkey:/key:ro,Z
karotz-ota-live`): the rabbit runs the released image and updates to it.

`OTA_STAGE=boot` is the update as the client stages it from 0.1.30 (patch
0012, Terrier OS review 2026-12-20): with the whole system running, phase 1
puts the package in place, adds init's first line for its
`boot-install.sh`, marks it `staged` and reboots; the next start installs it
from that line, before `startup.sh`; the boot after runs phase 2. The package
is put in place once everything runs, in both modes, as the client
downloads it: a client from 0.1.19 removes a package it finds at its start.
`--build-arg TOS=1.0.2 --build-arg TOS_SHA=<its sha256>` runs 1.0.2 as the
rabbit's system before the update.

    podman build -t karotz-ota-live --build-arg TOS=1.0.2 --build-arg TOS_SHA=d7433845e5962dfd633616cc52141ad25badd68958d3225efa82bb2e70d36df2 \
      -f firmware-arm/emulator/karotz/ota-live/Containerfile .
    podman run --rm -e OTA_STAGE=boot -v <key built with patch 0012>:/key:ro,Z karotz-ota-live
    # 2026-12-20, from 1.0.2 to a build with 0001-0012: staged while the client
    #   and the controller ran; "boot-install: installing build 9195b29d1100dae1
    #   at the start (try 1 of 2); daemons running: []"; the next start's linuxrc
    #   "build ... already runs"; the eleven checks of phase 2 and "the install ran
    #   at the start, no daemon running", "init's line is gone", "no second try
    #   armed": 17 LIVE-PASS, no LIVE-FAIL. The control, the same run without
    #   OTA_STAGE: the install runs beside the client and the controller (LIVE-PS).
    # 2026-12-21, from 1.0.2 to 1.0.3 (build fcbf7546e2eedf4a, client 0.1.31
    #   built in): "client before 0.1.28, image's 0.1.31, now 0.1.31", the
    #   image's newer client in place as S50terrier does it; 17 LIVE-PASS, no
    #   LIVE-FAIL. The check said "kept" only and failed when the image's
    #   client is newer; it now checks the newer of the two.

The kernel goes without BFQ: Alpine 3.25's arm-none-eabi-gcc 16.2 dies on
the BFQ scheduler (internal compiler error, 2026-12-20).

### Linux 6.1 for the Karotz: the size

Step 1 of `docs/TERRIER-OS-KERNEL.md`: does a useful 6.1 fit the Karotz's
3 MiB kernel partition? `karotz/kernel/Containerfile` fetches Linux 6.1.192
(kernel.org's sha256) and `karotz/kernel/size.sh` builds tinyconfig plus
`karotz/kernel/karotz-6.1.config`, lists every asked option Kconfig did not
keep (an empty list or the size means nothing), and prints the xz zImage's
size against 3145728 bytes:

    podman build -t karotz-kernel61 -f karotz/kernel/Containerfile karotz/kernel
    podman run --rm karotz-kernel61

### Linux 6.1 for the Karotz: the boot in QEMU

Step 2: the same kernel in QEMU's S3C2440 (Michel Pollet's mini2440 machine,
ywandy's fork, pinned in `karotz/kernel/qemu-mini2440/Containerfile`) to a
shell on LapinLibre's root file system. `direct-boot.py` boots `-kernel` as
the Karotz's locked bootloader does (ATAGs, a machine number, the watchdog
off, no U-Boot) and moves the initrd clear of the decompressor;
`karotz-6.1-debug.config` adds the early UART and the initrd, and leaves out
the NAND driver (QEMU's NAND is not one 6.1 identifies; the NAND is step 3,
on nandsim). On the dev VM, from the repository root:

    podman build -t qemu-mini2440 -f karotz/kernel/qemu-mini2440/Containerfile karotz/kernel/qemu-mini2440
    podman build -t karotz-kernel61 -f karotz/kernel/Containerfile karotz/kernel
    mkdir -p /tmp/kz && podman run --rm -e EXTRA=/k/karotz-6.1-debug.config -e OUT=/out \
        -v /tmp/kz:/out:Z karotz-kernel61
    zcat <terrier-os package>/rootfs.img.gz > /tmp/kz/rootfs.cramfs
    karotz/kernel/qemu-mini2440/boot.sh /tmp/kz
    # 2026-11-22: Linux 6.1.192, ARM920T, cramfs root, "PASS: a shell on the 6.1 kernel"

### Linux 6.1 for the Karotz: the head button and PMF

nabaztag #302 and #301. With the zImage and rootfs of the step above, the
head held from power-up and released at 75 s (one edge on GPF0); the
emulator's GPIO raises EINT0 only when the pin is in EINT mode, as the chip:

    karotz/kernel/qemu-mini2440/button-proof.sh /tmp/kz
    # 2026-12-03, main as the witness: "rabbit_button, key_enter", 0 -> 0, nohwcrypt N
    # 2026-12-03, the fix: "PASS: the head button's interrupt (0 -> 1), PMF in software"

Three presses through the driver and Terrier OS's `hotspot.sh press`
(nabaztag #304): `<dir>` holds the zImage, the rootfs and LapinLibre's
`hotspot.sh` with `karotz/lapinlibre/patches/` applied; the emulator taps the
head (`MINI2440_HEAD_PRESSES`, a 5 ms bounce then three taps):

    karotz/kernel/qemu-mini2440/press-proof.sh /tmp/kz
    # 2026-12-03, 0006 with usleep (the witness): wanted, but 306 ticks in 18 s of waiting
    # 2026-12-03, 0006 with read -t (#304): "PASS: three taps opened the setup network, 0 ticks"

On the rabbit: `BUTTON_WAIT=20 sh -s < karotz/kernel/drivers-check.sh`
(`button-irq`, `wifi-pmf`).

### Linux 6.1 for the Karotz: YAFFS1

Step 3. The 6.1 kernel carries YAFFS from Yocto's 6.1 tree
(`karotz/kernel/yaffs2/`, its README) with two changes, kept apart: YAFFS1
was refused on 512-byte pages (`yaffs1-small-page.patch`), and its tags
were the 16-byte spare of before 2.6.17 where the Karotz's 2.6.32 wrote
8-byte packed tags in the free OOB (`yaffs1-mtd1/`, 2009's
`yaffs_mtdif1.c` ported). nandsim gets `noecc=1`, as the Karotz's NAND
runs (`nandsim-noecc.patch`, the emulator's kernel only). With the zImage
and rootfs of the step above:

    karotz/kernel/qemu-mini2440/yaffs.sh /tmp/kz
    # 2026-11-22: "PASS: YAFFS1 written and read back on 6.1" (mount -t yaffs
    # on a blank 256 MiB NAND of 512-byte pages, a directory and a file,
    # unmount, mount, read back)

What is not proven yet: the /usr of a real Karotz. The data-only dump of
2026-11-17 cannot be mounted (no OOB, so no tags); `karotz/measure-key`
now dumps the YAFFS partitions with their OOB on Terrier OS.

### A night without Wi-Fi (Linotte)

A box that turns its Wi-Fi off for the night left Linotte "orange fixe"
until unplugged (2026-11-21, 23:45 to 04:30). The firmware alone rejoins
after five hours (`firmware-arm/emulator/scenarios/night-wifi-off.txt`); the whole rabbit did
not: after 3 h 12 without Wi-Fi the runtime ran out of memory and reset in
a loop. Every reconnect attempt started a DNS lookup chain that never ended
(`bytecode/patch_xmpp_dns_chain.py`). `fast <from> <to>` in a scenario runs
a stretch of a `realtime` run unpaced, so the night takes six minutes:

    tools/xmpp-tls-proof.sh --terrier ghcr.io/claravnk/terrier:latest \
        --bytecode <runtime.hybrid> --emulator <naboot-1.2.1.2 emulator image> \
        --elf <Nab.elf> --out <dir> --scenario scenarios/vm/xmpp-night-wifi-off.txt
    # 2026-11-22, runtime without the fix: heap 100% at 11,505,850 ms,
    #   20,880 resets, final state IDLE
    # with patch_xmpp_dns_chain.py: no reset, heap 48%, the TLS session back
    #   after the Wi-Fi, final state RUN

### Linux 6.1 for the Karotz: its own board file

Step 4. `karotz/kernel/rabbitv3/` is the Karotz's board file ported from
LapinLibre's 2.6.32 (machine RABBITV3, 1912) and `hook.sh` puts it in the
6.1 tree (mach-types, Kconfig, Makefile). Three faults of 6.1 found on the
way, each a patch of its own: the SPI controller had no clock lookup and an
unprepared clock (the board file supplies both), its driver put a devres on
the SPI device before probe so nothing could bind
(`spi-s3c24xx-devres.patch`), and spidev no longer binds "spidev"
(`spidev-karotz.patch`, the LED driver is "karotz-leds"). With the zImage
and rootfs of the steps above:

    MACH=1912 karotz/kernel/qemu-mini2440/boot.sh /tmp/kz
    # 2026-11-22: "Machine: RABBITV3 (KAROTZ)", /dev/spidev0.1, PASS
    # (QEMU's OHCI fails the same under mini2440's board: the emulator's, not ours)

### Linux 6.1 for the Karotz: a real Karotz's NAND

Step 3 on a real flash. `karotz-flash.py` puts the measure key's copies back
into one NAND image, each partition at its own offset (Gengar's dmesg: the
partitions have gaps); QEMU emulates the chip the factory kernel names in the
measure's dmesg (Gengar: Hynix `0xDA`, 256 MiB of 2 KiB pages with 64 bytes of
spare; the 512-byte `0x71` was a guess) with the clocks its bootloader leaves
(405/135/67.5 MHz); the kernel built with `karotz-6.1-realnand.config` reads it:

    karotz/kernel/qemu-mini2440/real-usr.sh <dir> <measure dir>
    # 2026-11-22: "nand: Samsung NAND 256MiB", Gengar's 8 partitions, data
    #   byte-identical to the copy; /usr mounts EMPTY: the copy's spare is not
    #   real (busybox nanddump -o put file text there, 3,445 blocks "bad")

Two 6.1 faults found on the way: the NAND driver read the chip before
enabling its controller (`s3c2410-nand-inithw.patch`), and QEMU's reset
clocks left no timing for the board's 20 ns. The spare is now read by
`karotz/measure-key/oobdump` (MEMREADOOB, every page, bad blocks included),
proven first against known spares:

    karotz/kernel/qemu-mini2440/oob-proof.sh <dir> <oobdump binary>
    # 2026-11-22: the two spares written into the flash come back, PASS

Gengar's measure with oobdump (2026-11-23): 119 808 pages of 2 112 bytes in
mtd6, real YAFFS2 tags, no bad block. Above 128 MiB a 2 KiB-page chip takes a
third row address byte; QEMU's `nand.c` ran the read at the fourth and kept
32 bits, so every page past 65535 read as the one 64 Ki pages below, and /usr
mounted with half its directories. `direct-boot.py` now waits for the fifth
byte on such a chip and holds the address in 64 bits. `nand-compare.sh` reads
the flash back under 6.1 (mtd5 with its spare through oobdump, mtd7, and 8 MiB
slices across mtd6) and compares it with the measure:

    karotz/kernel/qemu-mini2440/nand-compare.sh <dir> <measure dir> <oobdump binary>
    # control (QEMU without the fifth byte): mtd7 and mtd5 DIFFERENT, FAIL
    # 2026-11-23: every slice the same, PASS
    karotz/kernel/qemu-mini2440/real-usr.sh <dir> <measure dir>
    # 2026-11-23: bin devtools etc karotz lib sbin scripts share spool www,
    #   VERSION=v0.2.0-58-g19ea8d7cb2db (Gengar's own), PASS

### Linux 6.1 for the Karotz: its own system

Step 4. `real-boot.sh` boots the 6.1 kernel in QEMU on the Karotz's own
ramdisk (mtd2, a gzipped cramfs) with the command line its bootloader gives
(Gengar's `/proc/cmdline`), the NAND rebuilt by `karotz-flash.py`:

    karotz/kernel/qemu-mini2440/real-boot.sh <dir> <measure dir> [seconds]
    # 2026-11-23: "Run /linuxrc", /usr mounted rw from the NAND, "[START]
    #   starting init", its services up; those that need Wi-Fi fail (no
    #   wlan0: QEMU has no USB here)

Two things on the way. The key's `nanddump -o` copies (kernel, ramdisks)
keep each 2 KiB page's 64-byte spare after it: `karotz-flash.py` and
`real-boot.sh` take the data out of them (read whole, the ramdisk would not
inflate). And QEMU's NAND never said ready (status bit 6): 6.1 warned at
every operation, 45 000 console lines, and /usr was still mounting after
five minutes; `direct-boot.py` now answers ready.

### Linux 6.1 for the Karotz: its own drivers

Step 5. `karotz/kernel/rabbitv3/rabbitv3-chardevs.c` ports LapinLibre's
`rabbit_button`, `rabbit_poweron` and `rabbit_ears` (majors 52, 53, 60) to
6.1 with the same bytes and ioctls, so the rootfs runs unchanged; the board
file adds the Samsung PWM and the ears' channels by name. `boot.sh` with
MACH=1912 now also checks the three drivers probed and reads one byte from
/dev/rabbit_poweron:

    MACH=1912 karotz/kernel/qemu-mini2440/boot.sh /tmp/kz
    # 2026-11-22: SPIDEV-OK, the three /dev/rabbit_* drivers, PO "1", PASS

Not proven in QEMU: the ears moving (no motors, no encoder) and the
encoders' trigger, left as the bootloader set it as 2.6.32 did.

### Linux 6.1 for the Karotz: kexec, nothing on the flash

Step 6, the way onto a real Karotz without soldering: Terrier OS's 2.6.32
kernel rebuilt with `CONFIG_KEXEC` and `CONFIG_ATAGS_PROC` (LapinLibre fork,
branch `terrier-os-kexec`, `./build.sh system-kernel`) starts the 6.1 kernel
from a USB key; the flash keeps its kernel, a power cut gives it back.
`build.sh` builds a static kexec with Terrier OS's own SDK (kexec-tools
2.0.20: 2.0.31 needs headers 2.6.32 lacks):

    karotz/kexec/build.sh ~/lapinlibre-kexec/ll/work/toolchain/sdk/bin <out>
    # 2026-11-23: ELF ARM, statically linked, Tag_CPU_arch v4T, 190 088 bytes

`kexec-proof.sh` boots that 2.6.32 in QEMU as the Karotz on an initramfs
holding kexec, the 6.1 zImage and its test ramdisk (Gengar's ramdisk
unpacked gives busybox), loads 6.1 with `--atags` (2.6.32 has no device
tree) and jumps:

    karotz/kexec/kexec-proof.sh <dir> <ramdisk tree>
    # 2026-11-23: "Linux version 2.6.32.71", "Starting new kernel", "Linux
    #   version 6.1.192", "Machine: RABBITV3 (KAROTZ)", "Run /bin/sh", PASS

QEMU needed one change, behind `QEMU_ARM920_PIPELINE=1` (`direct-boot.py`):
2.6.32's `cpu_arm920_reset` turns the MMU off and jumps with an instruction
the real CPU has already fetched; QEMU fetched it again at its virtual
address and stopped ("Trying to execute code outside RAM", the control run).

On Gengar (2026-11-23): the kexec kernel installed by Terrier OS's own key
install (the v0.2.0-58 key, its zImage and KERNEL_MD5 replaced, a new
BUILD_ID; karotz/ota's ten checks passed on it first). Then 6.1 is started
once, as a measure: `make-key.sh` puts kexec, the 6.1 zImage, the measure
initramfs (`measure-init`: /usr mounted READ-ONLY, the USB key, the Wi-Fi
dongle, dmesg, written to the key's kexec/log/) and its `autorun` on the key;
`touch <key>/kexec/go` arms it for one boot. The command line is written out:
the bootloader's own carries `initrd=0x31800000,...`, which would win over
the initramfs kexec places. The whole chain first in QEMU on Gengar's NAND:

    karotz/kexec/make-key.sh <kexec> <6.1 zImage> <ramdisk tree> <key dir>
    karotz/kexec/measure-proof.sh <dir> <ramdisk tree> <measure dir>
    # 2026-11-23: 2.6.32, KEXEC-LOAD rc=0, 6.1, "usr mounted ro", PASS
    #   (no USB in QEMU: key and wlan0 absent)

### Linux 6.1 for the Karotz: first run on Gengar, and where it stopped

The measure key (above) on Gengar, 2026-11-23. 6.1 left no trace at first,
with or without its drivers; the nose and the USB key could not say why.
What found it, all on the key and in the repository:

- a control first: `touch <key>/kexec/go-2632` kexecs into the rabbit's own
  2.6.32 the same way (nose blue then green: kexec works on the board);
- `ramoops`: 6.1 keeps its console in 1 MiB at 0x32000000 left out of its
  memory (`mem=32M@0x30000000 mem=31M@0x32100000`, karotz-6.1-kexec.config);
- the board's watchdog armed by hand before the jump (`devmem`, after
  unbinding s3c2410_wdt: its shutdown hook stops it during `kexec -e`), so a
  6.1 that stops is restarted with RAM kept, and the next 2.6.32 boot saves
  the MiB to the key (`<key>/kexec/log/N-ramoops.bin`, read by `ramoops.py`);
- `<key>/kexec/append.txt` for more of the command line (`initcall_debug`,
  `initcall_blacklist=s3c2410wdt_driver_init`, which the watchdog needs).

The console stopped at the board's init: `S3C_GPIO_SFN(1)` on port A, which
6.1 maps to output (bank A: SFN(2) is the function), turned the memory bus's
lines into outputs (GPACON 007ffffe -> 00000000, read in QEMU, which models
no bus). With SFN(2), 6.1 runs on Gengar to the measure's end: 8 MTD
partitions, /usr (YAFFS) mounted read-only, the USB key as sda, wlan0 up
(rt73). Left: the UDA1341 card (-22), UART IRQ warnings, the restart
without s3c2410_wdt.

2026-11-24, the rest: the card registers with the S3C24xx DMA driver
(`CONFIG_S3C24XX_DMAC`, "Missing dma channel" before). The USB worked once
by chance: the same kernel then read the internal hub's descriptor empty
("bad descriptor, ignoring hub"), the DMA and the watchdog ruled out by
A/B runs. `usbcore.old_scheme_first=1` enumerates the hub every time; 6.1
then refuses its devices ("insufficient available bus power", the hub
claims to be bus-powered, the board powers them): the measure writes
`bConfigurationValue` itself, and the key, the Wi-Fi (`wlan0` up) and the
restart by 6.1's own watchdog all work. Both now in the kernel:
`usbcore.old_scheme_first=1` built in (`CONFIG_CMDLINE`, `CMDLINE_EXTEND`:
the bootloader imposes its own line) and `usb-bus-power-rabbitv3.patch`
(on RABBITV3 a configuration is not refused for bus current). On Gengar
with nothing on the key's command line: the USB key at once, `wlan0` up,
no device configured by hand (2026-11-24).

### Terrier OS on Linux 6.1, from the key (`kexec/go-os`)

The rabbit's own system under 6.1, nothing written to its flash:
`make-key.sh` also builds `terrieros.cpio.gz`, the ramdisk whole with its
`linuxrc` as `/init`, /usr (YAFFS) mounted read-only and `/usr/etc` and
`/usr/terrier` copied to RAM over it (udhcpc writes `resolv.conf`, the
Terrier client its `client.log`), an mdev rule for the key as 6.1 names it
(`sda`), and `os-prelude` after the `#!` line: every command into the
kernel's log (fd 3), each process's state every 20 s, a hub re-probe when
the internal hub reads as portless, and a warm restart after 15 minutes so
the log survives for the next 2.6.32 to save. Under 6.1 the key's autorun
writes `<key>/kexec/log/N-os-6.1/` (the state every 30 s, the client's own
log, `devtest.txt` at 60 s, `gpio-61.txt`); the 2.6.32 side leaves
`gpio-2632.txt` beside `before.txt`.

    touch <key>/kexec/go-os ; echo printk.devkmsg=on > <key>/kexec/append.txt
    karotz/kexec/ramoops.py <key>/kexec/log/N-ramoops.bin

What it took, each measured on Gengar on 2026-11-24:
- `CONFIG_COMPAT_32BIT_TIME`: Terrier OS's uClibc programs call nanosleep,
  clock_gettime; without it `sleep 300` returned at once and nothing waited;
- `CONFIG_CFG80211_WEXT`: `network.sh` tells association by `iwconfig`;
  without it the setup network opened with an address in hand;
- `CONFIG_FILE_LOCKING`: LapinLibre's API takes its lock with `flock`;
  without it every ears/LEDs order answered "busy";
- `s3c24xx-dma-tx-status.patch`: closing `/dev/dsp` faulted on a NULL
  `s3cchan->at` (the driver left Linux in 6.3, no upstream fix);
- the internal hub reads as portless one boot in two
  (`config failed, hub doesn't have any ports! (err -19)`): authorizing
  `1-1` again brings its devices back.

- the LEDs and the sound, found by comparing every GPIO register under
  2.6.32 and under 6.1 (`gpio-2632.txt`, `gpio-61.txt`): GPG2, the LED
  driver's chip select, stayed nSS0 (6.1's SPI core asks for "cs" GPIOs
  under `spi0` from index 0; the table said `s3c2410-spi.0`, index 1), and
  GPE4, the I2S data to the codec, stayed a GPIO output at 0 (2.6.32's I2S
  driver switched it, 6.1's does not). Chip select 0 under `spi0`, GPE4 as
  I2SSDO, and Terrier OS's mdev names the device `spidev0.1`.

Result, 2026-11-24 15:14: Gengar under 6.1 joins the Terrier (TLS 1.3 PSK
in 180 ms, its key confirmed), and its ears, its belly and its voice obey
the Terrier's orders: everything the Terrier asks of a Karotz works on 6.1,
from the key, nothing written to the flash.



**The belly's colours, 2026-11-24 22:52 (Gengar, by kexec).** The kernel of
the 6.1 review (HZ=200, inotify, panic=10) built with **both** extra configs,
`EXTRA="/k/karotz-6.1-debug.config /k/karotz-6.1-realnand.config"`: the
debug one alone is the QEMU kernel (nandsim instead of the real NAND, no
`mtdblock6`, no `/usr`, no Wi-Fi: the 21:37 run, read off the new
`dmesg-boot.txt`). With both, `/usr` mounted, the client on the Terrier, and
Clara saw red, green, blue and yellow right, then the client's yellow/off
pulse (600 ms) right: the blue belly seen before under 6.1 was that pulse at
HZ=100 (led-daemon steps it every 30 ms). The USB hub came up with the key
and the dongle on this run.
### Linux 6.1 for the Karotz: the review of 2026-11-24, and its proofs

`karotz/kernel/REVIEW-6.1.md` ranks what the review found (the hub's wrong
control reads behind the "power" symptom, the belly's pulse timer, the
config tinyconfig left). What it changed, each with its proof:

`karotz/kernel/syscalls-audit.py` reads `sys_call_table` out of vmlinux and
the `svc` numbers out of every ARM ELF of a root tree, and names the
syscalls the kernel answers with ENOSYS (the way nanosleep, select and
flock were found one boot at a time on 2026-11-24). `size.sh` now leaves
vmlinux and System.map in OUT for it, and checks the `is not set` lines of
the config as well:

    mkdir -p /tmp/kz && podman run --rm -e OUT=/out -v /tmp/kz:/out:Z karotz-kernel61
    podman run --rm karotz-kernel61 cat /linux/arch/arm/tools/syscall.tbl > /tmp/kz/syscall.tbl
    podman run --rm -v /tmp/kz:/w:Z -v <Terrier OS root, e.g. ~/lapinlibre-work/ll/work/sysroot-core>:/rootfs:ro,Z \
        karotz-kernel61 python3 /k/syscalls-audit.py /w/vmlinux /w/System.map /w/syscall.tbl /rootfs
    # 2026-11-24, config before the review: 127 of 452 entries ENOSYS; inotify_init/add_watch/
    #   rm_watch/init1 wanted by dbus-daemon and libgio (via uClibc), shm*/sem*/msg* by busybox
    #   ipcs, gpg and libortp, madvise by libcrypto and madplay -> CONFIG_INOTIFY_USER=y
    # after: the inotify line gone; SysV IPC and madvise left out on purpose (REVIEW-6.1.md 2.1)

`karotz-6.1.config`: `INOTIFY_USER`, `PANIC_TIMEOUT=10`, `HZ_200` (2.6.32's
tick; not yet seen on Gengar), `SWAP` and `LEGACY_PTYS` off, the OHCI glue
named. Size 2,508,304 -> 2,502,688 bytes (2026-11-24), nothing "asked but
not kept". `karotz/kernel/qemu-mini2440/panic.sh` boots the kernel with an init that does
not exist: PASS when it says "Rebooting in 10 seconds" (the BIOS adds
nothing to the command line, so `panic=` cannot come from there):

    MACH=1912 karotz/kernel/qemu-mini2440/boot.sh /tmp/kz      # 2026-11-24: PASS
    karotz/kernel/qemu-mini2440/panic.sh /tmp/kz               # 2026-11-24: PASS
    # boot.sh looked for /dev/spidev0.1 and failed since the LED's chip select
    # became 0 (b260135): it is spidev0.0 in QEMU, spidev0.1 on the rabbit by mdev.

`karotz/kexec/test-mkcpio.sh`: `mkcpio.py` read a FIFO or a device node of
the tree as a file and hung; they are copied as what they are now
(2026-11-24: PASS; the control, without the fix, hit the 20 s timeout).

`rabbitv3-chardevs.c` clamps the ear speed to the PWM period (255):
compiles; the motors need Gengar.

Note for the next image build: `karotz/kernel/Containerfile` pins
`alpine:3.24` but Alpine's GCC moved under it (15.1.0 on 2026-11-22,
16.1.0 on 2026-11-24): a kernel built on another day is another compiler.
Pin the package (`gcc-arm-none-eabi=<version>`) when the flash kernel is
built, and keep the zImage's sha256 with the release.

### Linux 6.1 for the Karotz: the USB hub's wrong reads, read in the code (2026-11-24)

`karotz/kernel/REVIEW-6.1.md` 1.1, closed by reading: tinyconfig's `SLOB`
leaves the tail of each small kmalloc'd USB buffer (hub status, hub
descriptor, device descriptor: 2 to 18 bytes) in a cache line it shares
with SLOB's own free-list words; the ARM920T invalidates that line when the
buffer is mapped for the device and never at unmap (`proc-arm920.S`), so any
allocation in the page between the map and the read brings the stale line
back and the CPU reads what was there before the transfer: zeros ("hub
doesn't have any ports", "bus-powered"), old bytes ("bad descriptor"). The
old scheme's 64-byte buffer is two whole lines, which is why
`usbcore.old_scheme_first=1` cured that one read only. 2.6.32 had SLAB.
QEMU cannot show it (no OHCI in the mini2440 model). The BIOS, read with
its spare stripped, writes UPLLCON = 0x00038022 at power-on (FLASH-PLAN
§1), so the UPLL was never the cause; 6.1 cannot change it anyway.

In the branch: `CONFIG_SLUB=y` (kmalloc classes are multiples of 32, each
buffer in lines of its own; zImage 2,502,688 -> 2,530,672 bytes); the board
file writes UPLLCON as 2.6.32 did when it reads anything else and logs the
clock registers ("rabbitv3: clocks MPLLCON ... UPLLCON 00038022 ..."), and
puts the OHCI in USBRESET before a restart as 2.6.32's `ohci_shutdown` did
(a reboot notifier, so a kexec runs it too); `karotz/kexec/usb-measure`
reads the clock, GPIO and OHCI registers, the USB tree and the hub lines
under either kernel; the key's `autorun` runs it under 2.6.32 before the
jump (`usb-2632.txt`) and under 6.1 (`usb-61.txt`). The two workarounds
(old scheme, the power patch) stay in until the rabbit has spoken.

**Needs Gengar** (by kexec, nothing on the flash). The kexec kernel of the
branch, `EXTRA="/k/karotz-6.1-debug.config /k/karotz-6.1-realnand.config
/k/karotz-6.1-kexec.config"` (the kexec fragment is in the image since
2026-11-24), on the key with `make-key.sh`; `echo cold > <key>/kexec/label.txt`
after a run from the mains, `warm` otherwise; `touch <key>/kexec/go-os`. Then:

    karotz/kexec/ramoops.py <key>/kexec/log/N-ramoops.bin | grep -E "rabbitv3: (clocks|upll|usb)|hub 1-1|descriptor|bus power"
    cat <key>/kexec/log/N-2.6.32-to-os-6.1/usb-2632.txt <key>/kexec/log/N-os-6.1/usb-61.txt

Expected with SLUB: no "doesn't have any ports", no "bad descriptor", the
hub's four ports and both devices (`ports behind 1-1: 4, devices: 2`) on
every boot, cold or warm. Then the A/B without the old scheme: the same
build with `/k/karotz-6.1-hubtest.config` added (built-in command line
emptied), five boots; the control is the 2026-11-24 kernel, which read the
descriptor empty one boot in two with the old scheme off. If both pass,
`CONFIG_CMDLINE` and `usb-bus-power-rabbitv3.patch` can go. For the
warm-restart wedge under 2.6.32 after a 6.1 run: `usb-2632.txt` after a
6.1 run that ended in `reboot -f` (os-prelude's 15 minutes) against one
from the mains: HcRhPort1 0x00000103 and the hub in the tree both times is
the notifier doing its job; 0x00000100 and no 1-1 is the wedge, with the
registers to compare.

**SLUB on Gengar (2026-11-25): the hub fixed, cold and warm.** With the
duplicate ramoops gone (below): the hub's four ports and both devices, no
descriptor error, the client "idle, ready", from the mains (cold) and after
6.1's own restart (warm, 2.6.32 seeing the hub too). The A/B without
`usbcore.old_scheme_first` (the `karotz-6.1-hubtest.config` of that day, removed with it): `echo 5 >
<key>/kexec/go-os` runs 6.1 at five boots in a row (a number in go-os
counts down; empty means once).

**The A/B, 2026-11-25: old_scheme_first goes.** Five boots without it, the
hub's four ports and both devices each time, no descriptor error, the
Wi-Fi up and the client started: `CONFIG_CMDLINE` is the console alone.
The power patch next: the kernel built without it, the same five boots
(`echo 5 > <key>/kexec/go-os`): the hub's four ports and both devices each
time, no error, the Wi-Fi up. `usb-bus-power-rabbitv3.patch` is gone: the
6.1 kernel has no USB workaround left.

**First SLUB run on Gengar (2026-11-25): no USB at all.** The board
file's ramoops (from 2026-11-24) and the kexec line's `ramoops.*` made the
same device twice; the duplicate failed inside `platform_add_devices`,
which then unregistered every device before it, the USB host, the NAND
and the LEDs too (60 warnings in the saved console, `hubfix: no 1-1`).
The board now registers ramoops apart, and the key's line no longer
carries `ramoops.*` (the board's region is the same 1 MiB at 0x32000000).

### FLASH-PLAN step 1 in QEMU: 6.1 booted by the Karotz's BIOS (2026-11-25)

The BIOS (v1.16, mtd0) passes the pre-2001 `param_struct` at 0x30000100,
not ATAGs: no ATAG constant in its code, its line built by sprintf into the
struct's command line. 2.6.32 always converted it (`compat.o` was obj-y);
6.1 does only with `CONFIG_DEPRECATED_PARAM_STRUCT=y`, now in
`karotz-6.1.config`. The control, the flash kernel without it under
`KERNEL=<zImage> bios-boot.sh <dir> ~/gengar-measure 240`: "Neither atags
nor dtb found", 16 MiB, the built-in line alone, panic at the root. With
it: the BIOS's own line (`initrd=0x31800000,0x00500000 root=/dev/ram ...
mem=65536K`), 64 MiB, the ramdisk mounted, `/linuxrc` and Terrier OS's
`[START]`. Next: step 2, the 6.1 kernel and its modules in the flash.

### FLASH-PLAN step 6 in QEMU: the ramdisk written from the key (2026-11-26)

`karotz/kexec/flash-ramdisk` in the same emulator, same command; the proof
now runs six modes (kernel, kernel-fault1, kernel-fault2, ramdisk,
ramdisk-fault1, ramdisk-fault2):

    flock -o ~/heavy.lock firmware-arm/emulator/karotz/ota/flash-proof.sh
    # 2026-11-26: ramdisk (new image in mtd2, kernel and /usr untouched),
    #   ramdisk-fault1 (once more, then identical), ramdisk-fault2 (twice
    #   differing, "rootfs-old.img.gz written back and read back", exit 2);
    #   go-ramdisk-back, mtd2 not the old ramdisk, a bad MD5SUMS-ramdisk and
    #   a broken gzip each write nothing. "PASS flash-proof: kernel and
    #   ramdisk: ..." (1 h 34 on the dev VM)

The ramdisk itself, booted by the Karotz's BIOS under 6.1 on a copy of
Gengar's NAND (`bios-boot.sh`, `KERNEL=` the 6.1 zImage, `RAMDISK=` each):

    KERNEL=zImage-6.1 RAMDISK=<old or new rootfs.img.gz> \
      karotz/kernel/qemu-mini2440/bios-boot.sh <dir> <measure dir> 240
    # 2026-11-26: both reach "[START] starting init"; the installed ramdisk
    #   (control) says "chmod: /usr/karotz/.ssh: Read-only file system", the
    #   new one says nothing of the kind: /usr mounted read-write.

On the rabbit, from RAM over SSH as in step 5 (`KEY=/var/fk
FLASH_NO_REBOOT=1`), the two ramdisks and `MD5SUMS-ramdisk` in `/var/fk`.

### The flash kernel's compiler, kept in a release (2026-12-10)

Alpine keeps only the newest build of a package: `gcc-arm-none-eabi`
16.1.0 left its repository on 2026-12-10 and `karotz/kernel/Containerfile`
no longer built; only the dev VM's cached image still could, and a build
must not depend on the VM. The two packages' files (gcc 16.1.0, binutils
2.45.1) are in the release `karotz-kernel-toolchain-1`, pinned by sha256 in
the Containerfile; their libraries still come from Alpine. The proof
rebuilds the image without cache and compares the kernel with a release's:

    sh karotz/kernel/toolchain-proof.sh 4e9c5954123cc967            # from the release
    sh karotz/kernel/toolchain-proof.sh <sha> <toolchain tarball>   # before publishing one
    # 2026-12-10: PASS both ways, the zImage of Terrier OS 1.0.1 and 1.0.2

A new compiler is a new kernel: a new tarball and release
(`karotz-kernel-toolchain-<n>`), taken from an image that has it, then the
kernel proven on Gengar again before a Terrier OS ships with it.

### Terrier OS 1.0.0: the key with Linux 6.1 (2026-11-26)

`karotz/lapinlibre/build.sh` builds the flash kernel first (`karotz/kernel`,
GCC 16.1.0 and binutils 2.45.1 pinned, the banner's date fixed) and the key
writes it into mtd1 (`LL_FLASH_KERNEL`, fork `terrier-os-1.0.0`);
`LL_FLASH_KERNEL=2632` builds the old way. The fork's install also reads
mtd1 and mtd2 back (written once more on a difference), keeps the owner's
client options (`--ears-up`) and, with no `LANGUAGE` on the key, speaks the
rabbit's own language. On the dev VM:

    LL_WORK_DIR=$HOME/lapinlibre-100 LL_STAGES="check image" sh karotz/lapinlibre/build.sh
    # 2026-11-26: zImage 2,530,528 bytes, sha256 4cc85dcc... (twice the same;
    #   the first try differed: BusyBox's date refused "... UTC", and the
    #   built-in initramfs took the build's time), build 770d755b9e610347
    python3 -m unittest tests.image.test_usbkey      # in lapinlibre-build, on that work dir
    # 43 tests OK (patches 0001 and 0002 now update the tests they broke)
    KERNEL=<key>/zImage RAMDISK=<key>/rootfs.img.gz \
      karotz/kernel/qemu-mini2440/bios-boot.sh <dir> <measure dir> 240
    # "[START] LapinLibre 1.0.0", Linux 6.1.192 (terrier-os@build), /usr read-write

On Gengar by key, the same evening (under 6.1 already, 0.3.1): "zImage: read
back from mtd1, identical", "rootfs.img.gz: read back from mtd2, identical",
"the client's options kept: --ears-up 14"; rebooted into 1.0.0, Linux 6.1.192
(terrier-os@build), mtd1 = the key's zImage (2f33ce89...), `/usr` rw, the
adoption key in place, the client "TLSv1.3 ... idle, ready". The first
install started under 6.1.

### The Karotz's camera on Linux 6.1 (2026-11-26)

Under 6.1 there was no camera at all ("the camera gave no picture", Gengar
on Terrier OS 1.0.0): LapinLibre's 2.6.32 driver was never ported.
`karotz/kernel/rabbitv3/rabbitv3-camif.c` is that driver on 6.1, hooked in
by `hook.sh` as the ears were: the same misc device `/dev/camera`, read()
and the VGA/QVGA ioctls, so webcam-daemon and the API's snapshot are
unchanged. Underneath: gpiolib and `s3c_gpio_cfgpin` (GPJ0-12 function 2,
SCCB on GPG7/GPG3, power-down GPG5), `clk_prepare_enable`, CAMDIVN written
for the sensor's 6 MHz (UPLL / 8), coherent image buffers (the ARM920T's
cache), read() bounded by a buffer (the original copied what was asked).

    podman run --rm -e OUT=/out -v <dir>:/out:Z karotz-kernel61    # the flash kernel
    # 2026-11-26: 2,534,800 bytes, FITS
    karotz/kexec/step5-roundtrip.sh <karotz> kernel <zImage> zImage-2632 rootfs.img.gz write
    # Gengar: read back identical, rebooted; dmesg "OV7675 ... manufacture ID
    #   0x7FA2", "product ID 0x7673", /dev/camera; cgi-bin/snapshot gave a
    #   640x480 JPEG (44,673 bytes), sharp, colours right.

### Every driver of the Karotz answering on Linux 6.1 (2026-11-27)

`karotz/kernel/drivers-check.sh` runs on the rabbit and makes each driver do
something real through LapinLibre's local API (the client's password, from
its settings): the flash read, a file round trip on `/usr`, the gateway
pinged over the Wi-Fi dongle, the LED (SPI), both ears out and back (their
encoder interrupts), a sound file over I2S/DMA, a picture (measured, then
deleted on the rabbit), the RFID reader's I2C polling, the
microcontroller's UART, then the button (a press with `BUTTON_WAIT`), the
power device, the watchdog (never opened), the RTC and the USB gadget bound.
The microphone is checked as present only; nothing is recorded.

    ssh root@<karotz> 'BUTTON_WAIT=20 sh -s' < karotz/kernel/drivers-check.sh
    # Gengar, 1.0.0 key 770d755b9e610347: 16 ok, 1 failed (rtc: the
    #   s3c2410-rtc device unbound, 6.1's rtc-s3c matching device trees
    #   only) -> rtc-s3c-platform.patch.
    # Then the patched kernel written by flash-kernel: bound, but hwclock
    #   EINVAL: linuxrc made /dev/rtc0 254:0, gpiochip's major under 6.1
    #   (the RTC is 253) -> linuxrc takes the numbers from sysfs (fork
    #   06830c2). With the node remade by hand: 17 ok, 0 failed.

Not a driver: the local API's speech (`cgi-bin/tts`) goes through
voice-daemon and the speech server of `voice.conf`, Mindscape's, gone; the
stream opens and never runs, and the API still answers `"played":true`.
The Le Terrier client's speech comes as a sound file and plays.

### FLASH-PLAN step 3 in QEMU: the kernel written from the key (2026-11-25)

`karotz/kexec/flash-kernel` (FLASH-PLAN step 3) in the Karotz OTA emulator,
on nandsim with an installed rabbit's mtd1 and mtd2, from the repository
root on the dev VM:

    flock -o ~/heavy.lock firmware-arm/emulator/karotz/ota/flash-proof.sh
    # 2026-11-25: kernel (6.1 written, read back identical), kernel-fault1
    #   ("once more", then identical), kernel-fault2 (6.1 twice differing,
    #   "2.6.32 written back and read back", exit 2); each time the ramdisk
    #   and /usr untouched, the settings on the key, go-back and a bad
    #   MD5SUMS checked. "PASS flash-proof: write, read-back, retry, way
    #   back, preflight"

The first run failed every check for a reason of the emulator: the script
was not in the guest's initramfs (`run.sh` now adds `/ota/flash-kernel` when
it is mounted). The second found a real bug: `nanddump -l` reads whole
pages, so the read-back now asks for the length rounded up to the page.

### FLASH-PLAN step 0 in QEMU: the Karotz's own BIOS boots its NAND, and restores (2026-11-25)

`karotz/kernel/qemu-mini2440/bios-boot.sh` runs QEMU's mini2440 with no
`-kernel`: the machine copies the first 256 KiB of the NAND (Gengar's mtd0,
the BIOS v1.16) to 0x33f80000 and jumps, as the rabbit does. The NAND is
Gengar's, rebuilt by `karotz-flash.py`. Three things in `direct-boot.py`
for it: the loader reads 2 KiB pages (it read 512-byte ones), the head
button GPF0 reads released (the model's inputs read 0, which is pressed,
and the BIOS would restore at every boot) unless `MINI2440_HEAD_HELD=<ms>`,
and NFSTAT reports RnB_TransDetect (bit 2, the bit the BIOS polls after
each page; the model gave bit 0 only and the BIOS sat after its banner).
The monitor on a socket saves the MiB at 0x32000000 (ramoops) when the
time is up, read by `karotz/kexec/ramoops.py`.

    karotz/kernel/qemu-mini2440/bios-boot.sh <dir> <measure dir> [seconds]
    # 2026-11-25 00:10 (the witness, the rabbit's own 2.6.32 in mtd1): the
    #   banner, "FCLK=405MHz", forty dots, "Read chip id = ecda", "Set boot
    #   params = initrd=0x31800000,0x00500000 root=/dev/ram rw init=/linuxrc
    #   quiet mem=65536K devfs=udev  k_nbclick=0", "Load Kernel...", "Load
    #   Ramdisk...", "Uncompressing Linux... done, booting the kernel." PASS.
    #   2.6.32 then prints on tty0 (its VT), nothing more on the serial port.
    RESTORE=40000 karotz/kernel/qemu-mini2440/bios-boot.sh <dir> <measure dir> 720
    # 2026-11-25: 'B' printed while the head is held, "Loading default
    #   partitions...", "Now coping partition 3 to 1", "Ram copied to
    #   partition 2", "Now erasing partition 6"; in the image after: mtd1 ==
    #   mtd3 and mtd2 == mtd4 (both false before), mtd6 erased. PASS.
    #   (300 s was too short: the erase of 234 MiB was at page 54656 of
    #   119808 when the run ended, 00:17.)

QEMU's own clock model confirms the BIOS's UPLL write on the way:
"S3C: ... UCLK=57" at reset, "UCLK=48" after the BIOS's first writes.
Not shown by this: the nose's colours (no SPI LED model), how long the
300-count takes on the rabbit, and the 2011 rescue system booting after
the restore (it is 2.6.x, console on tty0): the witness on Gengar remains
Clara's call (FLASH-PLAN step 0).

### FLASH-PLAN step 1 in QEMU: the flash kernel from the BIOS (2026-11-25)

The flash kernel is `karotz-6.1.config` alone (no EXTRA): no kexec, no
debug, the NAND driver, ramoops reserved and registered by the board file
(1 MiB at 0x32000000, `RabbitV3_reserve`), `panic=10` built in, the serial
console and `usbcore.old_scheme_first=1` in `CONFIG_CMDLINE`. `bios-boot.sh`
writes it over mtd1 in the image (`KERNEL=`) and the BIOS boots it with its
own line, the ramdisk at 0x31800000 by `initrd=` and ATAG:

    mkdir -p /tmp/kf && podman run --rm -e OUT=/out -v /tmp/kf:/out:Z karotz-kernel61
    # 2026-11-25: 2,530,336 bytes (SLUB, pstore, HZ=200), 600 KiB left; GCC 16.1.0
    KERNEL=/tmp/kf/zImage karotz/kernel/qemu-mini2440/bios-boot.sh <dir> <measure dir> 240
    # 2026-11-25 00:12, without console= : "Load Kernel...", "Load Ramdisk...",
    #   then the NAND traffic of a YAFFS mount for minutes and not one line: 6.1
    #   enabled no console (the BIOS names none; 2.6.32 took its VT). FAIL, the
    #   reason the built-in line now names ttySAC0.
    # 2026-11-25 00:40, with console= (zImage 2,530,712 bytes, sha256
    #   c19b624c...): "Linux version 6.1.192", "rabbitv3: clocks MPLLCON
    #   0007f021 UPLLCON 00038022 CLKCON 0007fff0 CLKSLOW 00000004 CLKDIVN
    #   00000007 MISCCR 00000330" (the BIOS's UPLL, as read in its code),
    #   "console [ramoops-1] enabled", "pstore: Registered ramoops as
    #   persistent store backend", "ramoops: using 0x100000@0x32000000",
    #   "console [ttySAC0] enabled"; then "Kernel command line:
    #   usbcore.old_scheme_first=1 console=ttySAC0,115200" -- the BIOS's own
    #   line is NOT there, "Memory: 8552K/16384K" -- nor its mem=65536K, and
    #   "VFS: Unable to mount root fs on unknown-block(0,255)": no initrd,
    #   no root=. FAIL, and the finding of the night: **6.1 does not take
    #   what this BIOS passes at 0x30000100** (kexec's --atags it took).
    #   NOT DONE: read what the BIOS writes there (a legacy param_struct,
    #   which 2.6.32 converted with CONFIG_DEPRECATED_PARAM_STRUCT, is the
    #   first thing to check: `pmemsave 0x30000100 0x1000` through
    #   bios-boot.sh's monitor before the jump, and 2.6.32's .config), then
    #   the option or the board hook that makes 6.1 read it. Until then the
    #   flash kernel cannot boot from the BIOS; by kexec it is unaffected.

Not done tonight either: the restore's long run (720 s) for mtd6's erase to
finish, the step-2 ramdisk and the step-3 installer (design notes in
FLASH-PLAN.md), and every "needs Gengar" above.

### Terrier OS's patches to LapinLibre (review of 2026-11-24)

`karotz/lapinlibre/REVIEW-LAPINLIBRE.md` is the review of LapinLibre as
Terrier OS ships it (the web API, the start-up, the daemons' D-Bus chain).
What our build changes is in `karotz/lapinlibre/patches/` (its README names
each), applied by the `Containerfile` on `LL_COMMIT` as one dated commit, so
the tree and `git describe` are the same from one build to the next. Three
proofs, all without a rabbit:

    karotz/lapinlibre/test-patches.sh
    # 2026-11-24: "PASS: 4 patches apply to 19ea8d7, image.py compiles, LL_BUILD_VERSION taken"
    karotz/lapinlibre/test-inetd-rate.sh        # on the dev VM (podman)
    # 2026-11-24: nowait.600: 61 of 61 answered; nowait.60: 59 of 61; PASS
    karotz/lapinlibre/test-web-local.sh         # patch 0004, LapinLibre's own inetd.sh
    # 2026-11-24: "PASS: drawn password -> 1 allow rule (127.0.0.1); owner's password -> 5 (the local network); the login kept in both"
    karotz/lapinlibre/test-keep-web-password.sh # patch 0007, LapinLibre's own applysettings.sh
    karotz/lapinlibre/test-web-host.sh          # patch 0008, web.sh's host_ok (DNS rebinding)
    karotz/lapinlibre/test-mpd-password.sh      # patch 0010, S40lapinlibre's mpd_network
    karotz/lapinlibre/test-mtd1-restore.sh      # patch 0011, install-lib.sh's write_partition keep
    # 2026-12-20: test-patches "11 patches apply to 1a643b9"; the four PASS; without
    # 0008, 0010 or 0011 their test FAILs. (Behind a git config that rewrites https to ssh:
    # GIT_CONFIG_GLOBAL=/dev/null in front.)
    karotz/lapinlibre/test-boot-install.sh      # patch 0012, the key's boot-install.sh
    # 2026-12-20: "PASS: staged -> installed once, init's line out, the table kept; a stop at
    # the checks is not retried; a stop after the flash is retried once by linuxrc; a stick or
    # nothing staged installs nothing"; without 0012 "FAIL: the key has no boot-install.sh"
    karotz/lapinlibre/test-flash-order.sh       # what a power cut leaves, in both write orders
    # 2026-12-20: 6 of 8 cuts dead in both orders (1.0.x->1.0.y); 7 against 6 for 0.x->1.0;
    # 0011's stop leaves old+old only in the shipped order: the order stays (patches/README.md)

The whole image with the patches, on the dev VM (`LL_WORK_DIR` a copy of the
last build's, so only what changed is rebuilt):

    LL_WORK_DIR=$HOME/<copy> sh karotz/lapinlibre/build.sh
    # 2026-12-20, 0001-0011 (main after #333): BUILD-OK; multimedia-daemon (patch
    #   0010's C change) carries /usr/etc/conf/mpd_admin_password; llvm-readelf -A:
    #   the 60 ELF files of /usr/karotz/bin and /usr/bin all "ARM v4T". Installed by
    #   ota-live from 1.0.2 (the install beside everything, as today): 13 LIVE-PASS,
    #   its root filesystem booted with the daemons, the controller and the client.
    #   0001-0012: the key carries boot-install.sh; ota-live OTA_STAGE=boot (its section).

The second is the measure behind patch 0001: BusyBox inetd refuses the
connection past its count and pauses the service for ten minutes, and the
Terrier client on the rabbit opens one connection per LED or ear order.
`karotz/lapinlibre/VERSION` (1.0.0) is the number the build stamps
(`LL_BUILD_VERSION`, patch 0002); the LapinLibre commit it came from is on
the rabbit in `/karotz/etc/lapinlibre-base`.

### Terrier OS's setup network, without the radio

`karotz/lapinlibre/test-hotspot.sh` (usage in its header) runs the pieces of
the setup network with a built key's own binaries under qemu-arm: the scan's
parser on a real `iwlist` listing (strongest first, WPA3/WPA2/WPA/open, hidden
and quoted names left out), `dnsmasq` as `hotspot.sh` starts it (every name is
the rabbit; AAAA and HTTPS answered empty, where busybox `dnsd` answered NOTIMP
and iPhones never opened the page, 2026-11-21), and `httpd` with the setup
rules (the phones' check paths answer 200 and lead to `setup.html`; the old
E404 rule named the setup page at the root and served busybox's own 404).
The radio itself (the scan, the access point) is only proven on a Karotz.

### Terrier OS in Raspberry Pi Imager, and the guide's screenshots

Imager 2.x asks for the device before the system: `terrier-os.rpi-imager.json`
carries `imager.devices` (one, Karotz, tag `karotz`) and each system its
`devices`, or the list stays empty and Next greyed (found 2026-11-20 with the
tool below; `make-img.sh` writes both). The Karotz guide's screenshots come
from `karotz/lapinlibre/imager-shots/` (Imager 2.0.12 on Xvfb, steps in
`shots.sh`): repository URL, device, system, Wi-Fi; Ubuntu by exception,
removed after use.

**Before a second try on Lazare (2026-11-25).** The first (2026-11-24) stuck
at blue (the card never associated) and wiped Violet's configuration: the
native firmware wrote its boot counter at serial-flash page 0, where Violet
keeps its settings (`v1-setup.sh` restored them). Now: pages 0-3 never
written (the configuration at 4-5, the loader's state at 6-7, the log at
8-15; `v1-loader-proof.sh` checks pages 0-3 stay blank); the card set up
with Violet's own RID values and order, read off the emulator's RID trace
(`card: RID ... <- n bytes: ...`, FC03 0, FC06 3, FC07 1514, FC84 0x0F,
FCB0 1 Mb/s, FCB3/FCB4 0x0F); SSID and server set at build time
(`APP_DEFS='-DSSID=\"<name>\" -DSERVER_NAME=\"<host>\" -DNO_EAR_DEMO'`;
`NO_EAR_DEMO` is gone since 2026-12-16, `-DNO_EAR_HOME` builds a firmware
that does not look for the ears' home: places counted from the start).
On the dev VM: v1-native-proof, v1-loader-proof and v1-audio-proof PASS (the
two last with shared `:z` mounts; SELinux refused `:Z` between containers).

**Why it stays at blue: the card report (2026-11-25).** The second try
(Violet's RID values, page 0 spared) stayed at blue too, and Violet's
firmware came back with no reconfiguration. The native firmware now writes,
30 s after a join that brought no link, what the card says into the PIC's
data EEPROM from 0x40 (join result, info frames seen, last LinkStatus,
FD40 port status, FD4D channel, FD42 BSSID, FD43 quality, FD41 SSID); after
the next try, `./read.sh lazare-after.hex 18LF6525` then
`./card-report.py lazare-after.hex` in `firmware-arm/v1-icsp`.
`v1-native-proof.sh` runs a third boot with no access point
(`--link-down 0.1 0`) and decodes the report from the emulator's
`eeprom:` lines. The first run read stale BAP bytes for RIDs the card did
not hold (the SSID record as the BSSID): `rid_read` now reads only the
words a record's length counts.

**The card never initialised: one-cycle strobes (2026-11-25).** Lazare's
card report: init failed at step 1, the INITIALIZE command, registers read
0001/0100/8000. Violet's 1.4b holds every card strobe (/IORD, /IOWR, /OE,
/WE) for eight NOPs (0x376E-0x37FE in `gpdasm -p p18f6525` of the dump);
ours held one. The v1 emulator now answers a read only 4 cycles after the
strobe falls and drops a shorter write, logging `card: ... strobe too
short`: the previous firmware (the control) then fails exactly as Lazare
did (`card: init failed 7f`), the fixed one and Violet's pass, and
`v1-native-proof.sh` fails on any short strobe. The report also keeps
prism_init's step (join result 0x80 + n) and the card's registers around
INITIALIZE (EEPROM 0x64).

**Lazare on the native firmware reaches the Terrier (2026-11-25).** After
the strobes (above), every step read back from the EEPROM with
`firmware-arm/v1-icsp/card-report.py` (the card report at 0x40, the boot
count and reset cause at 0x7C, the network report every 40 s at 0x80: frames,
DHCP, DNS, TCP, HTTP, the card's events, the transmit status, the access
point's BSSID and SSID, our MAC). Lazare associated, sent, and heard nothing,
not even a broadcast; UniFi showed 42 packets up and 0 down. The cause: the
DHCP discover asked for a broadcast reply (flags 0x8000), and the access
point sends broadcasts at an OFDM rate the 802.11b Prism 2.5 cannot decode.
Violet asks for none (flags 0, client id 61, host name 12): so does the
native firmware now. `--bcast-deaf` makes the emulator's gateway drop a
reply asked as a broadcast (the control, the flag set, fails "no DHCP
lease"); `v1-native-proof.sh` runs with it. The emulator also checks the
IPv4 and UDP/TCP checksums now (a real router drops a bad one in silence).
`firmware-arm/emulator/tools/v1-tx-compare.sh` sets Violet's 1.4b and the
native firmware side by side: the TX descriptor, the first DHCP discover,
every card register written and the commands in order. Also as Violet:
tx_control 0000, INTEN 0000 after INITIALIZE, no WEPFLAGS write, no FD20
read; and `st=00` on the first poll of a start only (the Terrier counts a
start at each one).


**Lazare stuck at blue after re-associating (2026-12-20).** The Prism card
re-associates by itself and reports LinkStatus 5 (access point back in
range) or 3 (another access point); the native firmware took only 1 as up
and stayed blue for good while UniFi showed it associated. 1, 3 and 5 are
up now. `--link-back N` makes the emulator report N when its access point
comes back; `firmware-arm/emulator/tools/v1-native-reassoc-proof.sh` drops the link at 30 s and
needs polls after (main's control FAILs; `FW=<hex>` runs a given image, as
Lazare's chip dump: FAIL, its fixed image: PASS).

**A blocked ear restarts a 1.4b at every homing (2026-12-20).** Lazare's right
ear stalls (its gears, put back the same evening); the stall current trips the 1.4b's brown-out reset
(CONFIG2L 0A). The Terrier's homing turn at every start (2026-12-15) drove
it at each boot: a restart every ten seconds. `--brownout MS` restarts the
emulated PIC when a `--stall` ear's motor has run MS ms with BOREN set;
`firmware-arm/emulator/tools/v1-home-brownout-proof.sh --terrier <checkout>` serves the Terrier's
real answer: before terrier #745, 17 starts in 120 s (FAIL); with it, 2
(PASS). `V1_EMU_ARGS` passes such options to `v1-violet20-terrier.sh`.

**A blocked ear on the native firmware (2026-12-20).** The same stall on
our firmware (Lazare's right ear, its gears out of place): the Terrier's
frame 11 sent it to a place, the motor ran until the 1.4b's brown-out reset,
twice (the first restart went unrecorded: `moving` left at the erased
EEPROM's FF hid the mark), and the sound being fetched or played then was
lost, the Terrier having taken it out of its queue. Each move now starts in
pushes of 100 ms on, 150 ms off, until the sensor changes level; after
1.9 s of pushes with no change the ear is blocked, left alone until the next
start and reported as `eb=` in the polls. A start after a restart mid-move
leaves that ear alone for that start only (the old mark kept it for good;
the gears can be put back). `--flash-busy MS` holds the emulated serial
flash busy after each page program (the AT45DB's tEP, 20 ms), as the real
chip does while a sound is written. `v1_terrier_snd.py` runs the Terrier's
the Terrier checkout's tools/v1_warren.py with the site's `GET /vl/v1/snd` added (the warren
answered it 404). `tools/v1-native-blocked-ear-proof.sh --terrier
<checkout>`: three sounds and the ears (right 5, left 3) queued, `--stall 0
--brownout 200 --flash-busy 20`; the image as `build-rabbit.sh` builds
Lazare's, test key. Control `V1_FW_REF=97d5095`: 2 brown-out restarts, 6
sounds fetched, 4 played (FAIL); this firmware: 0 restarts, 19 pushes of at
most 114 ms, 4 fetched, 4 played, polling to the end (PASS). With the ears
still, the same Terrier's sounds play on the firmware before this too (all
fetched and played, polls on, with `--realtime`, a LinkStatus 5 drop at 48 s,
`--flash-busy 20`): what lost Lazare's sound in the emulator is the
restart.

**Everything a v1 does, on the native firmware (2026-11-25).** Frames 11
(ears), 12 (the five LEDs, for some seconds), 13 (a sound: GET
`/vl/v1/snd?sn=&i=` into the serial flash, then played), 14 (asleep for some
minutes), 15 (the server and the SSID, taken at the next boot); `sd=` reports
the head button (0003 click, 0001 double, 0004 long) and an ear turned by
hand (8R0L); the volume wheel is read. An ear whose move restarted the rabbit
is left alone until the next start (a blocked ear, 2026-12-20, above). The
sound reuses the update's 528-byte page (the PIC's 4 KB of RAM). On the dev
VM, `firmware-arm/emulator/tools/v1-native-proof.sh` runs them all against
`v1_native_warren.py` (`--ears 3 5 --leds ... --sound ... --asleep 1
--config ...`, a click, a long press, a hand on ear 0): PASS. What is left
on Lazare and after: `firmware-arm/v1-native/ROADMAP.md`.

**At rest, and the sound button (2026-11-26, Lazare).** At rest the LEDs are
dark and the base breathes (its three outputs' dot correction, 4 to 0x7C and
back), in the colour of frame 16 (one byte, R 1 G 2 B 4; violet without
one; the owner's choice on the Terrier). The sound button on AN0 is a push
button (Lazare: 0 at rest, about 0xDA pressed): each press goes normal ->
loud -> silent, kept in the EEPROM at 0x79, played as Violet's 0x1FBC sets
the chip (silent: nothing; 0x63 <- 3 or 0, 0x39 <- 5), sent as `&vl=0N`.
The emulator's `--an0 REST` and `--sound-press AT` model it;
`v1-native-proof.sh` checks frame 16, the breathing, and vl=01 then 02.

**The sound as noise on Lazare: what the register log did not show (2026-11-30).**
Our firmware played every encoding of the test tone as a loud robot noise,
then scrambled radio, where Violet's 1.4b, on the same rabbit, plays its
jingle and speaks. `v1-audio-proof.sh` said the two were equal: it compares
the tone's start registers and its data bytes, and they are. The emulator
now also says how the chip is driven (`--trace-clocks`, `--trace-oki-time`,
`--oki-fifo`: `firmware-arm/emulator/v1/README.md`), and
`v1-oki-timing.sh` compares the two firmwares on it:

```sh
cd firmware-arm/emulator && tools/v1-oki-timing.sh       # dev VM, ~3 min, PASS/FAIL
OKI_FIFO=128 tools/v1-oki-timing.sh                      # another depth for the modelled FIFO (256 by default)
# Before the fix (af1639e), Violet's | ours:
#   SSPCON1 20 | 21: the bus at 6000 kHz | 1500 kHz (SMP, CKE, CKP and the
#     6 MHz clock on RC2 at 50 % were equal);
#   the boot table: 41<-00 (2 ms) 43<-FF 45<-00 (40 ms) 63<-0F ... | no pause;
#   registers when the tone starts: 31=00 | 31=01 (0x1FE4 is Violet's MIDI
#     start; ours ran it before every ADPCM sound and left it on);
#   register 63: never below 03 from a program (VOL x MVOL, 200 at most) |
#     00, Lazare's FD/FE read as "loud" where Violet's 0x5A4C says "normal".
# 2026-11-30, the candidate: PASS at 128, 256 and 1024 bytes. Same bus
# (SCK 6000 kHz, SMP 1 CKE 1 CKP 0, RC2 6000 kHz 50 %), same table with its
# pauses, the 21 registers equal at the start; on the modelled FIFO nothing
# lost, empty once (the end), 1510 ms for the 1.5 s tone (Violet's 1511);
# "oki: done, 227 bursts, 224 waited, 139 ticks"; 63 <- 03 on loud.
```

Which of the four the chip minded is not known (no datasheet, and the
emulator's OKI is a log with a FIFO that is an assumption): all four are
Violet's now, and one test on Lazare says whether the sound is right. Its
`sp=` should read `01`, `00E3` bursts, `0000` time-outs, about `00E0`
waits and about `008B` ticks (1.5 s): waits near 0 and a few dozen ticks
would mean the IRQ line never held a burst back. The sound switch is read
once at start-up now (the power-up it needs is the MIDI side's).

**The same pace, still noise: the bytes, checked (2026-11-30, 21:29).**
9f4508c on Lazare: `sp=0100E3000000E2008F&va=FF`, vl=01: played, 227
bursts, no time-out, 226 waits, 143 ticks (1.56 s), what the emulator
foretold; and still loud scrambled radio. So the pace, the bus, the clock
and the registers are Violet's and the sound is not: what is left is the
bytes (network, serial flash, the read back) or what the chip makes of
them. Three things, none of them proven to be the cause:

- the application reads the serial flash with **E8**, the only read
  Violet's 1.4b makes on this chip; ours was 52, from the AT45DB's older
  opcode set, never checked on the rabbit (the loader keeps 52);
- the poll after a sound carries **`sc=`**, 12 hex digits: the data's
  CRC-16/CCITT-FALSE as received, as read for the OKI (E8), as read again
  with 52 (the table in `firmware-arm/v1-native/DESIGN.md` section 8 says
  how to read a difference);
- what that test already says about the reads: `oki_play` takes the rate
  from the file's byte 8 (3E: 16 kHz), read alone from the flash with 52.
  One bit late it reads 1F (8 kHz, the tone would last 3 s), one bit early
  7D (32 kHz, 0.75 s): 143 ticks say 16 kHz, so that read was not a bit
  off. A whole byte off (04 or 80 there) would not show;
- the emulator's MSSP can be strict about BF (`--mssp-strict`): our
  firmware reads SSPBUF after every byte and sends none on a BF left set.

```sh
cd firmware-arm/emulator && tools/v1-sound-crc-proof.sh   # dev VM, ~4 min, PASS/FAIL
# 2026-11-30: PASS. "sound: crc net f2f6 oki f2f6 52 f2f6", the poll's
# sc=F2F6F2F6F2F6 = three times binascii.crc_hqx(file[16:], 0xFFFF);
# 12 000 bytes to the OKI and 12 016 in the serial flash equal to the file;
# 0 bytes sent with the last one unread under --mssp-strict.
# Violet's 1.4b under --mssp-strict: no card line in 15 s (14 by default),
# nearly every byte written on a BF left set: the strict rule is not the
# whole of the real part, and stays an option.
```

**Lazare speaks; a crackle left (2026-11-30, 05fe4ae).** The tone:
`sp=0100E3000000B6008E&va=F2&sc=B8BFB8BF0A69`, the file's CRC being B8BF:
the network and the E8 read are right, the 52 read is wrong. Opcode 52
misreads on this AT45DB081B at Fosc/4; E8, Violet's, was the fix. With
the page's "ADPCM2 de Violet" coding Lazare speaks; both Dialogic orders
stay noise: the chip decodes ADPCM2. Left: an "old radio" crackle that
Violet's firmware does not have on the same rabbit. Checked for it:

- the pace. 182 waits of 227 with the CRC in the burst loop, 226 without:
  the 45 bursts that did not wait are the ones after each page's short
  burst, not a FIFO near empty. On the modelled FIFO (`--oki-fifo 256`,
  the leanest refill once it has been half full) ours is never below
  Violet's, for 1.5 s and for 5 s, and Violet's own firmware is the one
  that lets it run empty on 5 s (while it polls: 8 times, 7.1 s for 5).
  The CRCs are computed after the sound now all the same;
- what else runs under a sound. Nothing in ours: `oki_play` does not
  return before the end, no poll, no card traffic, and there is no
  interrupt in either firmware. Violet's keeps everything running and
  refills from its main loop and its wait loops (0x0664 called from
  0x0D4E, 0x59DA, 0xB3BC, 0xB422);
- the data. No transform in ours (`OKI_SWAP_NIBBLES` is not in
  `build-rabbit.sh`); of the 16-byte header both firmwares read byte 8
  only;
- the volume, the one difference found: the Terrier's program for Violet's
  firmware plays with no VOL, so the jingle's level stays, register 63 at
  03 on "normal"; ours played at 06. Now 03.

Not aligned, and a difference still: Violet's chip has played its MIDI
start-up jingle (0x5FDE, 115 bytes of score at 0x0FD6) before any sound;
ours never sends it one.

```sh
cd firmware-arm/emulator && V1_TONE=5 tools/v1-oki-timing.sh    # and without V1_TONE: 1.5 s
V1_TONE=5 tools/v1-sound-crc-proof.sh                           # the same over the network path
```

**The loader reads the serial flash with E8 too (2026-11-30).** Opcode 52
misread on Lazare in the application (Fosc/4); the loader used it for
everything it reads (state records, slot headers, the HMAC, the copy to
the PIC, the compare) at Fosc/16, never measured. It is E8 now, Violet's
framing (3 address bytes, 4 don't-care bytes, SMP 0), the loader's speed
unchanged. A loader reaches a rabbit only through the PICkit
(`build-rabbit.sh`, then `ipecmd.sh`); the application cannot rewrite it.

```sh
cd firmware-arm/emulator && tools/v1-loader-proof.sh                 # dev VM, PASS/FAIL
V1_EMU_ARGS=--mssp-strict tools/v1-loader-proof.sh                   # the same, BF cleared by a read only
```

**Violet's firmware and a long sound: 62 KB at most (2026-11-30).** The
Advent door is a 120 KB tune (15 s) then a 50 KB line, each in its own
program frame. On the emulator, Violet's 1.4b (AT45DB081B) and 2.0b
(AT45DB161) alike:

```sh
cd firmware-arm/emulator && tools/v1-violet-door-proof.sh             # the door as it is: FAIL, the tune never starts
V1_TUNE=7.75 V1_LINE=1 V1_HOLD=3 tools/v1-violet-door-proof.sh        # a tune that fits, the line three polls later
# sound in the frame   taken and played whole
#   12 016 B           yes        30 016 B   yes
#   60 016 B           yes        62 016 B   yes
#   64 016 B           no         65 016 B, 65 456 B, 65 536 B, 70 016 B, 100 016 B, 120 416 B: no
```

A frame that is too long is downloaded whole (33 s for 120 KB), not taken
(the next poll still says `tc=00000000`), and downloaded again at every
poll, for ever. The limit is between 62 056 and 64 056 bytes of frame, not
65 536. A second thing: a program with transition 1 takes over at once,
so a line handed at the next poll (V1_HOLD=0) cuts the tune where it is
(60 KB: 1.1 s of 7.5 played on 1.4b, 1.8 s on 2.0b); left three polls
(V1_HOLD=3) both play whole. The frames are sound-test.vasm's bytecode
with each sound (`firmware-arm/emulator/tools/violet-vasm/door-frames.py`), not the Terrier's
PROGRAM_PLAY.

**A v1 on Violet's firmware 2.0 on the Terrier: faint, then frozen (2026-12-01).**
An owner: the sound barely audible with the rabbit at its loudest; then
"the 3 belly LEDs fixed blue, no reaction, must unplug"; and restarts
after bedtime. On the emulator, Violet's 2.0b and 1.4b against the
Terrier's real code (the `v1_warren.py` of its checkout's tools, with
`--service`, `--asleep-at`, `--awake-at`), in real time:

```sh
cd firmware-arm/emulator && tools/v1-violet20-terrier.sh --terrier ../../../terrier   # 2.0b, 7 min
V1_FW=1.4b tools/v1-violet20-terrier.sh --terrier ../../../terrier
V1_NOSOUND=1 V1_FAST=1 V1_EARS="10 10" V1_ASLEEP=6 V1_AWAKE=9999 V1_SECONDS=1500 \
  tools/v1-violet20-terrier.sh --terrier ../../../terrier                             # a night: ears to 0, 25 minutes
```

- **Frozen: proven, and fixed in the Terrier.** After its sounds the
  Terrier sends Violet's wait program back; that frame has transition 0
  ("wait for the running program to end", Violet's manual s5.3), and ours
  (PROGRAM_PLAY) never ends. Before: from 146 s on every poll was answered
  3 781 bytes, the wait program, to the end of the run (23 times in
  270 s), the rabbit still saying `tc=<our program>`, its LEDs not written
  once after the swap at 57 s: as the swap left them, for good. After
  (the frame sent with transition 1 over another program): one answer of
  3 781 bytes at 147 s, `tc=7FFFFFFF` at the next poll, the LEDs and the
  ears alive again. The same on 1.4b.
- **Faint: the coding, not the volume.** With the switch on loud Violet's
  wait program leaves register 63 at 03 and the amplifier comes on
  (45 <- 01) at each of our sounds, on 2.0b and 1.4b: 255 x 200, more than
  Violet's own message program's 210 x 200 (it opens the volume before
  each sound, `vol`; ours had none and played on what the wait program
  left; with `VOL 255` added, the same 63 <- 03 is written at each sound,
  06 with the switch on normal: the master volume the wait program read
  from the switch survives the swap). But a rabbit with no coding
  chosen was sent Dialogic ADPCM, and the chip decodes ADPCM2 (Lazare,
  2026-11-30): the bytes the emulator's OKI received, through an ADPCM2
  decoder, have a likeness of 0.05 to the sound served and sit at -12 260
  of +-16 384; with ADPCM2 as the default, 1.00 and 0.
- **Restarts after bedtime: not reproduced.** Ears from 10/10 to 0/0, 25
  minutes of Violet's wait program on 2.0b: 128 polls, one start, no
  reset. The dump has the watchdog and the brown-out reset off; what
  restarts that rabbit is not in the emulator.

**Everyday use on the native v1 firmware (2026-12-16, emulator only).**
The firmware's side: the ears find their home on the
wheel's gap at each start (the hole after it is place 15, two before
upright, as Violet's v2 and as the Terrier's program for Violet's v1
firmware); an ear with no hole for 3 s is left alone until the next start,
an ear driven at three restarts in a row for good (one restart until now:
with an ear turning at every start, an unplugged rabbit would have lost
it); a fetched sound waits for the ears to be still (the play holds the
loop, a turning ear ran on uncounted); a sound offered with frame 14 is
left with the Terrier; the poll after a sound goes at once, so a queue
comes out in one go; `st=00` stays on the first poll when the count of
polls wraps (every 7.6 days it said a start, with the Terrier's jingle).
`eh=` says what each ear found (`firmware-arm/v1-native/DESIGN.md` section 8).
Each point against the firmware before, built from git:

```sh
cd firmware-arm/emulator && tools/v1-everyday-proof.sh   # dev VM, ~25 min, PASS/FAIL
# V1_BASE=<commit> the firmware before (9ae220c); V1_PORT the warren's port
# 2026-12-16: PASS. Now | the firmware before (9ae220c):
#   1. from slots 3/3, 0/9, 16/16, 8/1 at power-on the ears end on slots 7/5
#      (left 3, right 5), the gap 146 ticks (eh=02920D02920D from 3/3: each
#      ear home, gap 0x92, 13 holes before it) | 8/6, 5/12, 4/2, 13/4; with
#      no access point: upright (2/2) after 20 s
#   2. a stalled ear: one move of pushes (at most 20 motor starts in
#      1.9 s), then blocked, never driven again in 80 s | 7 times
#   3. an ear that restarts the rabbit: 1 restart, said (2 st=00 with rc=),
#      then left alone for that start, the other ear home
#   4. two power cuts under a turning ear: left alone at the start after the
#      first, home found at the start after the second | left alone
#   5. ears to 9/12 and a sound in one answer: slots 14/11, the sound after
#      the first ear | slots 0/12 for 15/12: two holes too far
#   6. asleep in polls 2-5: the sound fetched after poll 6 | after poll 2
#   7. a queue of three: 1.07 s from a sound's end to the next one's start
#      | 9.98 s
#   8. the count started at 65 534: no st=00 | st=00 and rc= at the wrap
```

The emulator learnt `--ear-sag EAR` (that ear's motor restarts the PIC, as
Lazare's right one) and `--power-cut AT`; the warren `--queue`,
`--asleep-polls` and `--ears-from` (`firmware-arm/emulator/v1/README.md`).
The toolchain image no longer built since the base's update to Alpine 3.25
(GCC 15 defaults to C23, gputils 1.5.2 is C99 with its own `false`):
`-std=gnu17` for gputils in `firmware-arm/v1-native/Containerfile`.

The 6525 was full: the application before was 40 430 bytes of 40 960, and
the first cut of this one 1 544 too many. Room made: the moving ear in
plain statics instead of `ear[e].field` (ears.c 4 522 -> 3 250 B), and
four library routines no longer linked (16-bit multiply, divide, two
modulos: 890 B; `* 4` on an int called the multiply). 40 432 B now,
528 left; nothing more goes in without something going out.
2026-12-21, with the pushes (#341), the sound fixes (#298) and the ESP32
link (#300): 40 840 B, 120 left.

For Lazare (one PICkit write; the key and the network stay on Clara's
machine), then `eh=`, `sp=` and the starts in the Terrier's events:

```sh
sh firmware-arm/v1-native/build-rabbit.sh "<network>" terrier.cyberloutre.fr ~/.nabaztag/v1-keys/<rabbit>.key /tmp/lazare-31.hex
cd firmware-arm/v1-icsp
ipecmd.sh -P18LF6525 -TPPK3 -E
ipecmd.sh -P18LF6525 -TPPK3 -M -Y -F/tmp/lazare-31.hex
# v=31. Lazare restarts once at its first start (its right ear), then
# leaves that ear alone until the next start: gears put back, it turns again.
```

Not decided by the emulator: the real wheels' gap (Newbaztag's scope says
1.4 s; `eh=` will say Lazare's), whether a motor coasts past a hole after
its stop, whether Lazare's right ear restarts it or only stalls.

### Naboot 1.2.1.8-space: 3,392 bytes back, no release yet (2026-12-15)

`naboot-1.2.1.8-space` = 1.2.1.8 + tweetnacl_small_consts + small_mem +
poly_arm + shared_zero32 + aes_one_schedule + rate_tables: TweetNaCl's
constants at the width of their values, newlib's memcpy family by hand
(`firmware-arm/crypto/nab_mem.s`, ARM state, not slower than newlib's),
Poly1305's block in ARM state, one table of zeros, one AES key schedule,
ieee80211.c's rate conversions as tables. 122688 of 126976 bytes, 4288
spare against 896. What was measured and what was left alone:
`firmware-arm/docs/FLASH-MAP.md`, last section. A mode to test, not a
release: it says 1.2.1.8 and has seen no rabbit.

Where the flash could still come from, on any built image (newlib and
libgcc in the link, functions smaller in ARM state, -Os file by file):

```sh
podman run --rm -i localhost/nab-firmware-build:naboot-1.2.1.8-psk sh -s < firmware-arm/tools/size-levers.sh
```

The proofs, on the dev VM. The emulator compiles C for the host: it runs
the rewritten TweetNaCl, and neither the assembly nor the ARM-state
function, which is what the two qemu-arm scripts are for
(`localhost/nab-qemu`, `firmware-arm/tools/cost/Containerfile`).

```sh
cd firmware-arm/tests
make tn-consts                                   # the step's TweetNaCl against the one it rewrites
make aes-one                                     # aes_one_schedule: FIPS-197 both ways, then against the files it rewrites
make rate-tables                                 # rate_tables: every mask and every rate, tables against switches
make space-crypto                                # crypto/ as the mode compiles it, in /tmp/nab-space-crypto
make CRYPTO=/tmp/nab-space-crypto TN_EXTRA=,tweetnacl_small_consts   # every suite on those (Rocky container, section 3)
make SAN= CRYPTO=/tmp/nab-space-crypto TN_EXTRA=,tweetnacl_small_consts tls-interop-dhe
cd ../..
REMOTE_LOCK="-o /home/<you>/heavy.lock" firmware-arm/build.sh --mode naboot-1.2.1.8-space --remote <dev-vm> --runtime podman
# on an ARM7TDMI model: the five functions (73,800 checks, instructions against newlib's), then a control that must fail
podman run --rm -v $PWD/firmware-arm:/fw:Z -w /fw/tests localhost/nab-qemu sh arm-mem.sh
podman run --rm -e CONTROL=1 -v $PWD/firmware-arm:/fw:Z -w /fw/tests localhost/nab-qemu sh arm-mem.sh
# the image's own tweetnacl.c, chachapoly.c, aes128.c, cmac.c and rate functions, by the release's compiler, run on the model
podman run --rm -v $PWD/firmware-arm:/fw:Z -w /fw/tests -e PHASE=build -e TREE=/build/nabgcc \
    -e OUT=/fw/bin/arm-crypto localhost/nab-firmware-build:naboot-1.2.1.8-space sh arm-crypto.sh
podman run --rm -v $PWD/firmware-arm:/fw:Z -w /fw/tests -e PHASE=run \
    -e OUT=/fw/bin/arm-crypto localhost/nab-qemu sh arm-crypto.sh
# the built image boots on an ARM7 model, is written by 1.2.1.8 and writes it back
podman build -t nabaztag-flashsim firmware-arm/emulator/flashsim
fs() { podman run --rm -v "$PWD/firmware-arm/bin:/img:z" nabaztag-flashsim "$@"; }
fs boot /img/naboot-1.2.1.8-space/Nab.elf
fs flash --resident /img/naboot-1.2.1.8-psk/Nab.elf --image /img/naboot-1.2.1.8-space/Nab.elf --expect BOOTS-NEW
fs flash --resident /img/naboot-1.2.1.8-space/Nab.elf --image /img/naboot-1.2.1.8-psk/Nab.elf --expect BOOTS-NEW
# the emulator proof, 1.2.1.8 first as the control
bash bytecode/reproduce-served.sh https /tmp/served-https.hybrid
podman build -f firmware-arm/emulator/Containerfile -t emu-1218-space \
  --build-arg MOD_STEPS=$(python3 firmware-arm/emulator/tools/emu-steps.py naboot-1.2.1.8-space) .
cd firmware-arm/emulator
tools/xmpp-tls-proof.sh --terrier <terrier image> --bytecode /tmp/served-https.hybrid \
  --emulator emu-1218-space --elf ../bin/naboot-1.2.1.8-space/Nab.elf --out /tmp/proof-space --speak-at 110 --speak Bonjour
# an update taken in the session: emulators built with the release's SLH key, the published 1.2.1.7 as the image;
# --speak-at 110, not section 3's 40: this runtime is bound at about 90 s, and at 40 the Terrier answers 503
cd ../..
podman build -f firmware-arm/emulator/Containerfile -t emu-1218-space-rel --build-arg SLH_PUBKEY=slh_pubkey.h \
  --build-arg MOD_STEPS=$(python3 firmware-arm/emulator/tools/emu-steps.py naboot-1.2.1.8-space) .
cd firmware-arm/emulator
tools/xmpp-tls-proof.sh --terrier <terrier image> --bytecode /tmp/served-https.hybrid \
  --emulator emu-1218-space-rel --elf ../bin/naboot-1.2.1.8-space/Nab.elf --out /tmp/ota-space --speak-at 110 --speak Bonjour \
  --ota ../releases/naboot-1.2.1.7-slh.signed.sim --scenario scenarios/vm/xmpp-ota.txt
```

#### The emulator as an ARM program (`Containerfile.arm`, 2026-12-15)

The host emulator compiles the firmware's C for x86-64: it sees neither
`nab_mem.s` nor `poly_block` in ARM state, and it took our crypto from
`firmware-arm/crypto/`, not from the tree apply-mods.py patched. Two
switches change that, both off unless asked for:

- `NAB_EMU_TREE` (the Makefile; `--build-arg EMU_TREE=1` on the host
  Containerfile; `emu-steps.py --tree <mode>` for the step list): the
  crypto comes from the patched tree, so `shared_zero32`,
  `aes_one_schedule` and `poly_arm` are what runs;
- `Containerfile.arm` (Alpine): the same sources built by
  `arm-none-eabi-gcc` for the ARM7TDMI, Thumb with interworking as the
  image, on a static musl 1.2.5 built in the image for ARMv4T, the tree's
  `nab_mem.s` on the link line, run under `qemu-arm`. `NAB_EMU_RUN` puts
  `firmware-arm/emulator/tools/arm-run.sh` (qemu-arm, no core file) in front of the binary in
  `xmpp-tls-proof.sh`.

Not the release's compiler (Alpine's gcc 16.2, the image is built by
12.2.1: `firmware-arm/tests/arm-crypto.sh` runs the image's own objects by that one),
and musl where the image has newlib; `nab_mem.s` replaces the five
functions in both, for the C library's own callers too.

```sh
T() { python3 firmware-arm/emulator/tools/emu-steps.py --tree $1; }
# the witness on the host, crypto from the tree
podman build -f firmware-arm/emulator/Containerfile -t emu-tree-1218-space \
  --build-arg EMU_TREE=1 --build-arg MOD_STEPS=$(T naboot-1.2.1.8-space) .
# the ARM builds: 1.2.1.8 (the witness), the mode, the mode with nab_mem.s broken on purpose
podman build -f firmware-arm/emulator/Containerfile.arm -t emu-arm-1218 --build-arg MOD_STEPS=$(T naboot-1.2.1.8-psk) .
podman build -f firmware-arm/emulator/Containerfile.arm -t emu-arm-1218-space --build-arg MOD_STEPS=$(T naboot-1.2.1.8-space) .
podman build -f firmware-arm/emulator/Containerfile.arm -t emu-arm-1218-space-broken --build-arg BREAK_MEM=1 \
  --build-arg MOD_STEPS=$(T naboot-1.2.1.8-space) .
# for the update proof: the release's SLH key
podman build -f firmware-arm/emulator/Containerfile.arm -t emu-arm-1218-space-rel --build-arg SLH_PUBKEY=slh_pubkey.h \
  --build-arg MOD_STEPS=$(T naboot-1.2.1.8-space) .
# what is in the binary, read off the binary
podman run --rm emu-arm-1218-space tools/arm-check.sh rabbit-vm
#   ok    rabbit-vm: ARMv4T
#   ok    memcpy, memmove, memset, memcmp, strchr: nab_mem.s (280 bytes, ARM state)
#   ok    poly_block: 568 bytes, ARM state
podman run --rm -e EXPECT_MEM=libc -e EXPECT_POLY=Thumb emu-arm-1218 tools/arm-check.sh rabbit-vm
# the proofs, as on the host: 1.2.1.8 first, then the mode, then the broken one, which must not pass
cd firmware-arm/emulator
tools/xmpp-tls-proof.sh --terrier <terrier image> --bytecode /tmp/served-https.hybrid \
  --emulator emu-arm-1218-space --elf ../bin/naboot-1.2.1.8-space/Nab.elf --out /tmp/arm-space --speak-at 110 --speak Bonjour
tools/xmpp-tls-proof.sh --terrier <terrier image> --bytecode /tmp/served-https.hybrid \
  --emulator emu-arm-1218-space-rel --elf ../bin/naboot-1.2.1.8-space/Nab.elf --out /tmp/arm-ota --speak-at 110 --speak Bonjour \
  --ota ../releases/naboot-1.2.1.7-slh.signed.sim --scenario scenarios/vm/xmpp-ota.txt
```

What it gave on 2026-12-15, one run at a time under the heavy lock:

| Run | Emulator | Result |
|---|---|---|
| witness, host, crypto from the tree | `emu-tree-1218-space` | kx hybrid, TLS 1.3 PSK, 1 challenge / 1 answer / 1 success, 1 clip |
| witness, ARM, 1.2.1.8 (C library's memcpy, poly_block Thumb) | `emu-arm-1218` | the same lines |
| ARM, the mode (nab_mem.s, poly_block ARM, tree crypto) | `emu-arm-1218-space` | the same lines |
| update in the session, ARM, 1.2.1.8 then the mode | `emu-arm-1218-rel`, `-space-rel` | 126964 bytes received, `verifySig gate: signature OK`, install started, in both |
| control, nab_mem.s broken | `emu-arm-1218-space-broken` | `vm exit 139` on both boots, 0 challenge, 0 answer: the emulator's own AES and key-wrap self-tests fail first, then it crashes |

A proof takes about five and a half minutes on either build: qemu-arm
keeps up with `--realtime`. The host emulator's scenarios still pass with
the tree's crypto (`podman run --rm emu-tree-1218-space`: 39 PASS).

Left out: the Wi-Fi-only `./rabbit` and `make check` are not built for
ARM (only `rabbit-vm`), and the sanitizers do not exist there.

#### 12 and 18 Mb/s (`rate_12_18`, mode `naboot-1.2.1.8`, 2026-12-16)

Violet's `ieee80211_mask_to_rt2501rate` had no case for 12 or 18 Mb/s: a
frame the firmware meant for either left with RT2501_RATE_1 in its
descriptor. `rate_12_18` gives the two entries of the table their rates.
The image is the same size (122688 bytes): against
`naboot-1.2.1.8-space` it differs by those two bytes and the build mark
(`cmp -l` on the two `Nab.bin`).

What it changes on the air is narrow, and the proof shows it: the
bytecode chooses per frame (`netSend`'s last argument), and Violet's sends
ARP and every TCP segment at the lowest rate; only its UDP goes at the
rate the signal allows. In a whole session that is one frame, the DNS
query.

```sh
cd firmware-arm/tests && make rate-12-18        # every mask and rate: only those two change
cd ../..
E() { python3 firmware-arm/emulator/tools/emu-steps.py $1; }
podman build -f firmware-arm/emulator/Containerfile -t emu-1218-space --build-arg MOD_STEPS=$(E naboot-1.2.1.8-space) .
podman build -f firmware-arm/emulator/Containerfile -t emu-1218-space-rates --build-arg MOD_STEPS=$(E naboot-1.2.1.8) .
cd firmware-arm/emulator
# boot 2 with the access point at -76 dBm (18 Mb/s wanted; xmpp-tls-rate12.txt: -78, 12 Mb/s)
tools/xmpp-tls-proof.sh --terrier <terrier image> --bytecode /tmp/served-https.hybrid --speak-at 110 --speak Bonjour \
  --emulator emu-1218-space --elf ../bin/naboot-1.2.1.8-space/Nab.elf --out /tmp/r18-witness \
  --scenario scenarios/vm/xmpp-tls-rate18.txt
#   == boot 2-confirmed: vm exit 1 ...   FAIL expected at least 1 frame(s) at RT2501 rate 7, 0 sent (rate 0, 1 Mb/s: 195)
tools/xmpp-tls-proof.sh --terrier <terrier image> --bytecode /tmp/served-https.hybrid --speak-at 110 --speak Bonjour \
  --emulator emu-1218-space-rates --elf ../bin/naboot-1.2.1.8/Nab.elf --out /tmp/r18 \
  --scenario scenarios/vm/xmpp-tls-rate18.txt
#   == boot 2-confirmed: vm exit 0 ...   sent at Mb/s  1:195 ... 18:1   (vm-2-confirmed.log)
```

| Run (boot 2) | sent at Mb/s | Session |
|---|---|---|
| -76 dBm, witness | 1:196, 18:0 | 1 challenge / 1 answer / 1 success, 1 clip |
| -76 dBm, `rate_12_18` | 1:195, 18:1 | the same |
| -78 dBm, witness | 1:196, 12:0 | the same |
| -78 dBm, `rate_12_18` | 1:195, 12:1 | the same |
| -76 dBm, `rate_12_18`, ARM build | 1:198, 18:1 | the same |

### Naboot 1.2.1.8: forward secrecy for the warren session (`psk_dhe`, `no_rsa`, 2026-12-13)

`naboot-1.2.1.8-psk` = 1.2.1.7-slh + psk_dhe + no_rsa. Until now the PSK
session offered psk_ke alone: the adoption key keyed every session, so a key
taken later from the Terrier's base would open every recorded one. psk_dhe
offers psk_dhe_ke alone with an X25519 key share (the code tls_certs already
had), requires the server's share, and draws a fresh secret from the entropy
pool for each session. no_rsa drops RSA certificates (only GitHub's release
assets use them; the Terrier sends updates in the session): nab_rsa.c alone
was 588 bytes. 126080 of 126976 bytes, 884 fewer than 1.2.1.7 with psk_dhe in.

```sh
cd firmware-arm/tests && make SAN= tls-interop-dhe     # OpenSSL and Python ssl, psk_ke not allowed
REMOTE_LOCK="-o /home/<you>/heavy.lock" firmware-arm/build.sh --mode naboot-1.2.1.8-psk --remote <dev-vm> --runtime podman
podman build -f firmware-arm/emulator/Containerfile -t emu-1218 \
  --build-arg MOD_STEPS=$(python3 firmware-arm/emulator/tools/emu-steps.py naboot-1.2.1.8-psk) .
cd firmware-arm/emulator
tools/xmpp-tls-proof.sh --terrier <terrier image> --bytecode <served runtime> \
  --emulator emu-1218 --elf ../bin/naboot-1.2.1.8-psk/Nab.elf --out /tmp/proof1218 --speak-at 110 --speak Bonjour
```

Cost: two X25519 per connection, 63.6 M instructions each
(tools/cost/results-2026-11-08.txt), a few seconds on the ARM7 at boot.

### Naboot 1.2.1.7: a second, post-quantum signature (`verify_slh`, 2026-12-10)

`naboot-1.2.1.7-slh` = 1.2.1.6 + verify_slh: an image is flashed only if
both its Ed25519 signature and its SLH-DSA-SHAKE-128s one (FIPS 205, pure,
empty context) hold. `firmware-arm/crypto/nab_slh.c` (934 bytes at -Os) runs on the
firmware's own Keccak (`nab_mlkem.c`), which feeds the watchdog. 126964 of
126976 bytes. The `.sim` carries `-sig-<ed25519 hex>-sig-<slh hex>-sig-`:
an older bootloader reads only the first, so one file serves both.

Signing (OpenSSL 3.5 or later). The release key (2026-12-10) is in OpenBao
`apollo/nabaztag/naboot-slh-key` (fields pem, sha256, pubkey_hex) and in the
`release` environment as `NABOOT_SLH_KEY_PEM`: release-naboot.yml adds the
second signature in a pinned Rocky 10 container, and `build.sh --sign` adds
it too when `~/.nabaztag/naboot_slh_key.pem` (or `SLH_KEY`) exists.

```sh
python3 firmware-arm/signing/sign_sim.py <in.sim> -o <out.signed.sim> --slh-key <slh.pem>
python3 firmware-arm/signing/sign_sim.py --add-slh --slh-key <slh.pem> -o <out.signed.sim> <old.signed.sim>   # an older release
```

All the older releases at once, by the CI (Actions > resign-slh, by hand,
key of the `release` environment): `firmware-arm/releases/archive/` comes back as the
artifact `resigned`, for a pull request; with `releases` ticked, every
published naboot-* release whose image has Ed25519 alone gets the twice-
signed file and a new SHA256SUMS in place. Locally, with a throwaway key
(`openssl genpkey -algorithm SLH-DSA-SHAKE-128s`) and its header:

```sh
SLH_PUB=<test.h> firmware-arm/signing/resign-slh.sh <test.pem> /tmp/out firmware-arm/releases/archive/*.signed.sim
# SIGNED each; an image already signed by the release key: KEEP; by another: SKIP (exit 1)
python3 firmware-arm/signing/verify_sim.py --slh-header firmware-arm/keys/slh_pubkey.h <out.signed.sim>
```

The build takes the public key from `SLH_PUBKEY`: by default
`firmware-arm/keys/slh_pubkey.h`, the release key; the emulator builds with
`firmware-arm/keys/slh_pubkey.test.h` (its private half is throwaway; preflight refuses
to sign an image that holds it). The transport: the Terrier sends the SLH signature as a
session resource named by ` pq:N` at the end of the `FW` order, in the
session and on the GitHub path alike (bytecode `patch_ota_pq.py`); it does
so only to a rabbit at 1.2.1.7 or later, and refuses the update when it has
no SLH signature for one.

Proofs:

```sh
firmware-arm/tests/slh-verify.sh                         # nab_slh.c against OpenSSL 3.5, Rocky 10
cd firmware-arm/tools/cost && podman run --rm -v $PWD:/m:Z -w /m docker.io/rockylinux/rockylinux:10 \
  sh -c 'dnf -q -y install openssl >/dev/null && sh slh-prep.sh' && bash run.sh slh_verify   # in nab-qemu
#   182.9 M instructions (Ed25519 over the same image: 201.0 M), the longest
#   stretch without a watchdog tick 70 k instructions (results-2026-12-10-slh.txt)
REMOTE_LOCK="-o /home/<you>/heavy.lock" firmware-arm/build.sh --mode naboot-1.2.1.7-slh --remote <dev-vm> --runtime podman
podman build -f firmware-arm/emulator/Containerfile -t emu-1217-slh \
  --build-arg MOD_STEPS=$(python3 firmware-arm/emulator/tools/emu-steps.py naboot-1.2.1.7-slh) .
RUNTIME=https bash bytecode/build-bytecode.sh <bootcode tree> firmware-arm/tools/mtl_comp.py /tmp/runtime-pq.hybrid
cd firmware-arm/emulator
tools/xmpp-tls-proof.sh --terrier <terrier image with core/naboot-slh> --bytecode /tmp/runtime-pq.hybrid \
  --emulator emu-1217-slh --elf ../bin/naboot-1.2.1.7-slh/Nab.elf --out /tmp/slh --speak-at 110 --speak Bonjour \
  --ota <dual.signed.sim> --scenario scenarios/vm/xmpp-ota.txt [--ota-github]
#   vm-2-confirmed.log: "verifySig gate: signature OK", "flash writes 1"
#   the same with an SLH signature altered: "signature refused", "flash writes 0"
```

Served since 2026-12-10 23:11 as `baseline-https.hybrid`: 08cf39b's runtime
plus `patch_ota_pq.py` alone (`bytecode/reproduce-served.sh https`,
7f29931d), proven with this tool in session, on the GitHub path and on
1.2.1.6 (unchanged). main's runtime would also carry the TCP backoff
(tcp-1124), tried on one rabbit and never served to all.

### Naboot 1.2.1.6: the mesh fallback and the post-quantum adoption

`naboot-1.2.1.6` = 1.2.1.5 + adoption_pq: 1.2.1.4-pq and 1.2.1.5 each had
half (2026-12-10), and only an `A.B.C.D` tag is a release the Terrier
offers. 125908 of 126976 bytes. The proofs of both halves, on the dev VM:

```sh
REMOTE_LOCK="-o /home/<you>/heavy.lock" firmware-arm/build.sh --mode naboot-1.2.1.6 --remote <dev-vm> --runtime podman
podman build -f firmware-arm/emulator/Containerfile -t emu-1216 \
  --build-arg MOD_STEPS=$(python3 firmware-arm/emulator/tools/emu-steps.py naboot-1.2.1.6) .
cd firmware-arm/emulator
tools/adoption-pq-proof.sh /tmp/pq --emulator emu-1216 --elf ../bin/naboot-1.2.1.6/Nab.elf --terrier <image>
tools/adoption-pq-proof.sh /tmp/pqa --emulator emu-1216 --elf ../bin/naboot-1.2.1.6/Nab.elf --addon
cd ../..
TAG=emu-1216 NO_BUILD=1 firmware-arm/emulator/tools/mesh-fallback-proof.sh \
  firmware-arm/bin/naboot-1.2.1.6/Nab.elf firmware-arm/bin/naboot-1.2.1.4-pq/Nab.elf   # control: no bss_fallback
```

### A network with several access points: the next one after a refusal (Naboot 1.2.1.5)

2026-11-24. `apply-mods.py bss_fallback`: the bootloader keeps every scanned
access point of the configured network, strongest first and once per BSSID,
so `boot_loop`'s 20 s retry (`tl wifiscans`) moves to the next one instead of
rescanning into the same strongest node for ever (Pinkyblack on a TP-Link
Deco that declines its authentication, status 37: `a4 r3/25`). Mode
`naboot-1.2.1.5` = 1.2.1.4 + bss_fallback. The analysis, the two other
"orange after a restart" rabbits and the Nabazprout proposal:
`firmware-arm/docs/WARM-REBOOT-FREEZE.md`.

From the repository root, builds on the dev VM (one heavy job at a time; the lock's path is the VM's own, absolute: `$HOME` would be read on the Mac):

```sh
REMOTE_LOCK="-o /home/<you>/heavy.lock" firmware-arm/build.sh --mode naboot-1.2.1.4 --remote <dev-vm> --runtime podman   # control
REMOTE_LOCK="-o /home/<you>/heavy.lock" firmware-arm/build.sh --mode naboot-1.2.1.5 --remote <dev-vm> --runtime podman
# on the dev VM, repository copied there, both bin/naboot-1.2.1.{4,5}/Nab.{elf,bin} beside:
flock -o ~/heavy.lock podman build -f firmware-arm/emulator/Containerfile -t emu-1215 \
  --build-arg MOD_STEPS=$(python3 firmware-arm/emulator/tools/emu-steps.py naboot-1.2.1.5) .
TAG=emu-1215 NO_BUILD=1 firmware-arm/emulator/tools/mesh-fallback-proof.sh \
  firmware-arm/bin/naboot-1.2.1.5/Nab.elf firmware-arm/bin/naboot-1.2.1.4/Nab.elf
```

Expected: `PASS joined at the second access point after the first declined`
for 1.2.1.5 and `PASS the control retried the declining node only and never
joined` for 1.2.1.4 (the scenario: `scenarios/vm/mesh-decline-wpa2.txt`,
the virtual AP's `decline <status>` option). Not run on 2026-11-24: the dev
VM's `~/heavy.lock` was held by an `aardvark-dns` that had inherited it from
a plain `flock` (`ls -l /proc/<pid>/fd | grep heavy.lock` names it); a stale
holder needs that fd closed or the process restarted before any `flock -o`
job starts.

Measured 2026-11-24 on the dev VM: 1.2.1.5 declined once, two
authentication tries, final RUN (radio 4): "PASS joined at the second
access point after the first declined"; the 1.2.1.4 control declined three
times, final IDLE: "PASS the control retried the declining node only and
never joined"; "== mesh-fallback-proof: every check passed".
