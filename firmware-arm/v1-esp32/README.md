# v1 Reborn: a Nabaztag v1 with a new Wi-Fi inside

The v1's Wi-Fi card knows only open and WEP networks. Reborn takes it out.
A small ESP32-C3 board goes in its place, on the rabbit's serial header
(J3), and does the whole network: your WPA2 or WPA3 Wi-Fi, TLS to the
Terrier, the adoption key. The rabbit's own chip, the PIC, gets our
firmware once, with a PICkit, and keeps doing the rabbit: sounds, lights,
ears, the head button. The result is a v1 adopted like a v2 on Naboot: by
its colours, encrypted to the Terrier, commands at once.

## Where it stands

Beta. Lazare, Clara's v1 (a 1.4b board, PIC18LF6525), has run it since
2026-12-22:

- its PIC written once by PICkit, the card out, the bridge on J3 with
  four wires and no capacitor;
- adopted by its five colours, its polls inside TLS 1.3 on its own key;
- its ears moved at the Terrier's word, sounds played, the Advent door
  opened with its tune and its line.

Firmware 31 (2026-12-24, written to Lazare by PICkit, the steps of `../v1-icsp/reborn.sh`, its
bridge on 0.4.0): a sound plays while it arrives, where it used to wait
for the whole file; the Advent's lights and choreographies play under
their sound; its ears find their home at each start. Everything here is proven in
the emulators first ([REBORN.md](REBORN.md), "Proven in the emulator").

Only the 1.4b board has run it. The 2.0b board (PIC18F6627) builds
(`DEV=18f6627`) and has not run on a rabbit.

## What to buy

- an **ESP32-C3 SuperMini**, or any ESP32-C3 board with 4 MB of flash and
  its 3V3, GND, GPIO6 and GPIO7 on a header, its pins soldered;
- a **PICkit 3**, used once, with MPLAB X **6.20** (6.30 dropped the
  PICkit 3);
- **four Dupont jumpers**, female on the rabbit's side (a 4-pin 2.54 mm
  header to solder if J3 has only holes);
- a USB-C **data** cable for the board's first flash.

No capacitor so far (see "What bites").

## Quick start

On a Mac, a Linux PC or a Raspberry Pi, from the repository's root.

**1. The PIC**, once: the PICkit 3 plugged straight on J2 (its pin 6 free
between J3 and J2, [the picture](../v1-icsp/wiring.svg)), the rabbit on its own adapter,
MPLAB X 6.20 installed. One command fetches the published firmware,
checks it, keeps a copy of what the rabbit runs (the only way back), makes
the rabbit's own key, and writes the PIC, verified:

```
sh firmware-arm/v1-icsp/reborn.sh PIC18LF6525   # the 1.4b board
```

It leaves `~/nabaztag-v1-original.hex` and `~/nabaztag-v1.key`: keep
both. The key never leaves the rabbit: its PIC gives it to its bridge at
each start, and the bridge checks every later update (two signatures)
before the PIC takes it. Unplug the PICkit's USB when it is done.

**2. The bridge**, the board on USB (a data cable): the published release
(0.4.0), checked against its SHA-256 before anything is written.

```
sh firmware-arm/v1-c3/c3.sh setup            # once
sh firmware-arm/v1-c3/c3.sh flash reborn
```

Later updates, the PIC's and the bridge's, are a click on the rabbit's
page on the Terrier.

**3. The wires.** Unplug the rabbit. Take the Wi-Fi card out of its slot.
Four wires from J3 to the board (picture below). Plug the rabbit in.

**4. The Wi-Fi**, from a phone. The bridge opens the network
`Nabaztag-xxxx`. Join it: its page opens (or http://192.168.4.1). Pick
your network, type its password, save. Leave the serial number empty
(see "What bites").

**5. Adopt it** on the Terrier. The rabbit says its adoption code when it
starts; a long press on its head says it again. Type it on the Terrier's
adoption page. Then compare the rabbit's five LEDs with the five colours
on its page there, and answer. Until you do, the rabbit is held: it
polls and does nothing else.

To reach the bridge's page later: three presses on the rabbit's head, or
the head held while you plug it in, open `Nabaztag-xxxx` again for ten
minutes. From the house's network the page is at
`http://nabaztag-xxxx.local`, to read only.

## Wiring

![J3 and J2 inside the rabbit](j3-photo.webp)

J3, four pins, upright; J2, the PICkit's five, right under it (Lazare, 2026-12-24).

![wiring](wiring.svg)

The picture is generated: `./mkwiring.py -o wiring.svg` (`--lang fr -o wiring.fr.svg` for the Terrier's guide page).

```
   rabbit, J3 (4 pins, above J2)       ESP32-C3 board
   -----------------------------       --------------
   1  3.3 V                            3V3
   2  GND                              GND
   3  RX  (the PIC's RC7/RX1)          GPIO6  (its TX)
   4  TX  (the PIC's RC6/TX1)          GPIO7  (its RX)
```

**Seen from the front, J3 stands upright, 4 at the top, 1 at the bottom**: the numbering is reversed
(Lazare, 2026-12-22). Check with a meter: pin 2 has continuity to the
adapter's negative, and pin 1 reads 3.3 V against it, rabbit on.

J2, beside it, stays the PICkit's: both can be plugged at once. The
rabbit powers the bridge through J3.

## What the rabbit shows of its network

| The LEDs | What it means |
|---|---|
| the base blue | no Wi-Fi: wrong password, out of range, or the bridge's access point is open |
| the base blue after three presses on the head | the bridge's access point is open for ten minutes: join `Nabaztag-xxxx`, http://192.168.4.1 |
| the five LEDs in fixed colours | the adoption key waits for you: compare them with the rabbit's page on the Terrier |
| the nose and the belly blinking violet, the base breathing green | the Wi-Fi is up and the Terrier has not answered for two minutes (as a Naboot rabbit) |
| the base breathing in its colour | all is well |

The rabbit's page on the Terrier shows its Wi-Fi too: signal, losses,
restarts.

## Updates, and the way back

The bridge takes a signed image (Ed25519 and ML-DSA-65, both checked)
from its own page, on the access point's side only, and goes back to its
old image by itself if the new one does not hold 30 s. A USB cable
(`c3.sh flash reborn`) always writes anything: that is the owner's way.

To put the rabbit back as it was: `ipecmd.sh -P18LF6525 -TPPK3 -E`, then
`ipecmd.sh -P18LF6525 -TPPK3 -M -Y -F$HOME/nabaztag-v1-original.hex`,
and the card back in its slot.

## How it works

[REBORN.md](REBORN.md) has the design and every measurement: the
adoption key and the TLS session, what is covered and what is not, the
rabbit's pins and power, the serial line between the PIC and the bridge,
the bridge's firmware (pages, HTTPS, mDNS, proxy, its own state in the
polls, updates), the Terrier's MQTT ring, the emulator's proofs, the bench
before the rabbit, and what to measure on one. The proofs' commands are
in `docs/RUNBOOK.md`.

## What bites

- **Leave the serial number empty, or type it before the first start.**
  Empty, the rabbit takes the bridge's own MAC: a new rabbit for the
  Terrier. The label's number is only to keep a rabbit already adopted
  under it. Lazare's bridge adopted under its own MAC, its owner typed the
  label's number a minute later, and the first rabbit stayed on the
  Terrier, nobody's, waiting for colours (2026-12-22). A bridge built from
  `main` now tells the Terrier, which drops that first rabbit if nobody
  owns it.
- **J3 is numbered backwards seen from the front (4 at the top).** Swapping 3V3 and GND
  is the mistake that costs a board: measure first.
- **No capacitor needed on Lazare.** It runs its bridge on J3 without one
  (2026-12-22). If the rail sagged, the bridge would restart on a
  brownout, and that reason reaches the Terrier in the polls (event
  `v1_bridge_boot`). Only then add one, 470 µF or more across 3V3 and GND
  at the board.
- **Card out, bridge in, never both.** They draw on the same 3.3 V
  regulator (an LM1117, 800 mA).
- **Never the board's USB and the rabbit's supply together.** Pull the
  3V3 wire before plugging USB into the board inside the rabbit.
- **Wires 3 and 4 cross names**: the rabbit's RX goes to the board's TX.
- **`make` alone builds the test key in.** Fine for the emulator, not for
  a rabbit: `../v1-icsp/reborn.sh` (step 1) makes the rabbit's own key.
- **The set-up network's list was empty on Lazare** (2026-12-22): fixed,
  the bridge now scans while its access point is open. A typed network
  name works either way.
- **The ESP32-C3 is 2.4 GHz only.** A 5 GHz-only network is not seen.
- **A wrong Wi-Fi password is retried for ever**, and the access point
  does not come back by itself: three presses on the head open it.
- **8 dBm by default.** At 20 dBm a phone never joined the set-up network
  (2026-12-22). The signal shows on the page: read it once the board is
  inside the rabbit's head.
- **If esptool does not reach the board**: a charging cable has no data
  wires. Otherwise hold BOOT while plugging it in, and run `flash` again.
