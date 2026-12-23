# A Nabaztag v1's Wi-Fi through an ESP32

The v1's Wi-Fi is a PCMCIA card (Prism 2.5) that knows WEP and open
networks, and WPA2 does not fit beside the rest in the PIC18LF6525 (measured:
+9,440 B for 530 B free). So the Wi-Fi moves out of the PIC: an ESP32-C3 on
the rabbit's serial header does the whole network (WPA2, WPA3, DHCP, DNS,
TCP, TLS if asked), the PIC keeps the rabbit (its poll of the Terrier, the
sounds, the lights, the ears, its own updates) and asks the bridge for a
connection when it wants one. The card comes out of its slot.

**Nothing here has run on a rabbit or on an ESP32 yet.** What is proven is
in the emulator (below); what must be measured on the rabbit first is listed
at the end.

![wiring](wiring.svg)

## The rabbit's free pins

Read on Violet's schematic of this very board ("LAPIN LOW COST", 1 December
2005, PIC 18LF6525: `../vendor/newbaztag/doc/schematics/schematics-630159.pdf`),
not yet on the rabbit:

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
not both. A 470 µF capacitor at the bridge takes the edge off its bursts;
if the measurement below shows the rail sagging anyway, the fallback is a
small 3.3 V buck module fed from the 7v net, and J3 pin 1 left unconnected.

## What to buy

- an ESP32-C3 board with 4 MB of flash, its 3V3 and GND pins and two GPIOs
  on a header (ESP32-C3 SuperMini, ESP32-C3-DevKitM-1, or the like);
- no capacitor so far: Lazare runs its bridge on J3 without one (2026-12-22); the bridge's start reason reaches the Terrier (`v1_bridge_boot`), and a brownout there would ask for 470 µF or more at the bridge;
- four Dupont jumpers (female on the rabbit's side if J3 has its pins, a
  4-pin 2.54 mm header to solder if it has only holes).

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
  own (`keys-pic`, `../keys/reborn_pubkey.h`, REBORN.md 6): the bridge's
  keys sign none. A release: bump `BRIDGE_VERSION` in
  `main/bridge.h`, push the tag `v1-bridge-<version>`; the workflow
  `release-v1-bridge` builds, signs and leaves a draft release. A USB cable still writes anything: the owner's, by hand.
- **Updates and restart from the Terrier's page** (0.4.0; REBORN.md 6,
  `main/upd.c`): the bridge asks the Terrier what is wanted of it, inside
  its session on the adoption key, and takes from there the same signed
  image as from its page, checked the same way; restarts when asked; and
  checks the PIC's images, signed twice as its own, before the PIC is
  given them (the PIC cannot). Releases are picked up by the
  Terrier from GitHub (`v1-bridge-<version>` here, `v1-reborn-<N>` for the
  PIC: `release-v1-reborn`), and installed only on the owner's click.
- **The adoption key and the session** (0.3.0, not released; design in
  REBORN.md): at the PIC's first connection the bridge agrees a key with
  the Terrier (`/vl/kx.jsp`, X25519 + ML-KEM-768, `v=3`, `hw=v1reborn`:
  Naboot's adoption v3, where the Terrier commits to its nonce before it
  sees the rabbit's, `main/kx.c`), keeps it in NVS, and from then on
  makes every connection the PIC opens to its server inside TLS 1.3 on that
  key (`main/psk.c`: psk_dhe_ke only, identity = the serial number, the
  Terrier's port 5223), never in the clear again. A server that does not
  know kx.jsp (404) is spoken to as before. **Not to be released before
  the Terrier's core answers a v1 on that port** (REBORN.md, 4).
- **The colours** (REBORN.md, 2): the answer to `S` says the key's state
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
  page (REBORN.md, 6): adopted again, and the Terrier is told inside the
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
   restarts on that network; its page (its address in the router's DHCP
   list: the bridge has no mDNS name), from the house's network, shows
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

## What the rabbit shows of its network

| The LEDs | What it means |
|---|---|
| the base blue | no Wi-Fi: the bridge is not on the network (wrong password, out of range, or its access point is open) |
| the base blue after three presses on the head | the bridge's access point is open for ten minutes: its page is at the address the README gives above |
| the nose and the belly blinking violet, the base breathing green | the Wi-Fi is up and the Terrier has not answered for two minutes (as a Naboot rabbit) |
| the base breathing in its colour | all is well |

## To measure on the rabbit, before anything is soldered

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
