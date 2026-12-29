# Nabaztag v1: our firmware, the road ahead

Where our firmware for the Nabaztag v1 (2005, PIC18LF6525 or PIC18F6627)
stands and what comes next, in order (2026-12-29). Each step is proven in
the v1 emulator first (`../emulator/tools/`), then confirmed on Lazare,
Clara's 1.4b.

It comes in two builds:

- **Reborn** (`LINK=esp`): the Wi-Fi card out, an ESP32-C3 bridge on J3 in
  its place ([`../v1-esp32/`](../v1-esp32/README.md)). This is the one
  released, the one Lazare runs and the one new work goes to.
- **The card's build**: the rabbit's own Prism 2.5 card, open or WEP
  networks only, in the clear. It fills the 1.4b's PIC (40,432 of 40,960
  bytes): nothing more goes in without taking something out.

An owner who does not want to open the rabbit has the relay
([`../v1-relay/`](../v1-relay/README.md)), beside Violet's own firmware.

## Done

| | Proven on Lazare | |
|---|---|---|
| Boot, loader, two slots, the old image kept when the new one is refused | yes | 2026-11-25; the refusal, 2026-12-23 |
| The rabbit's own functions: ears, LEDs, sounds, night, the head's presses, ears turned by hand | yes; it speaks since 2026-11-30 | sections 6 and 8 of [DESIGN.md](DESIGN.md) |
| Everyday use: the ears' home found at each start, a blocked ear left alone, a sound once the ears are still, a queue said in one go | firmware 31 runs there since 2026-12-24; what it measures (`eh=`) is not noted yet | `../emulator/tools/v1-everyday-proof.sh` |
| **The house's Wi-Fi, WPA2 or WPA3**, by the bridge | it joins its house's; which of the two is not noted | 2026-12-22 |
| The adoption key by five colours, TLS 1.3 to the Terrier, commands at once | yes | 2026-12-22, [REBORN.md](../v1-esp32/REBORN.md) |
| A sound of up to a minute, played while it arrives; choreographies and scenes under their sound | firmware 31 | 2026-12-24 |
| The PIC written from the published release in one command | yes, its steps | `../v1-icsp/reborn.sh`, 2026-12-24 |
| The Terrier's side: the rabbit's page (versions, updates, bridge, signal, ears), the guide with its wiring, the API, signs of life | on the Terrier | 2026-12-21 to 25 |

Published: `v1-reborn-31` (the PIC, "Reborn 3.1" on the Terrier),
`v1-bridge-0.4.0`, `v1-relay-0.3.0`. Lazare runs the first two.

WPA2 in the PIC itself, once the next step here, is dropped: it takes
9,440 bytes where 530 are free, a new firmware in the Wi-Fi card, and
would still leave the rabbit without TLS. The bridge does all of it.

## 1. The PIC updated from the Terrier's page

The bridge has it since 0.4.0: it fetches the PIC's image, checks its two
signatures, and hands it to the PIC under the rabbit's own key. **Proven in
the emulators only.** The one try on a rabbit (Lazare, 2026-12-23, 30 to
31) was refused by its loader, the image not being signed with the key
written in that rabbit; 31 went in by PICkit the next day.

Lazare now has what the update needs: firmware 31, which tells its bridge
that key, and the bridge 0.4.0. Left:

- a version 32, the first that can be offered to it;
- its update by a click on the page, with no PICkit, read back after;
- the bridge's own next version the same way, and the "restart" button:
  neither is noted as run on a rabbit.

## 2. To look at on Lazare

- the colours of the adoption: orange (red with green at half), and the
  LEDs' order against the page's drawing;
- the ears at rest: upright from anywhere, and the gap their wheels give
  (`eh=`);
- the sound button: normal, loud, silent, one press each, as the page says;
- the "old radio" crackle heard on 2026-11-30: still there or not;
- the 3.3 V rail with the bridge transmitting: 3.2 V or more
  ([REBORN.md](../v1-esp32/REBORN.md), "To measure on the rabbit").

## 3. The 2.0b board

`v1-reborn-31` has an image for it (PIC18F6627). It is built and signed and
has never run on a rabbit: it needs an owner with a 2.0b and a PICkit, who
keeps the copy of the original firmware `reborn.sh` makes first.

## 4. Easier for other owners

- **The install without a PICkit**: a Raspberry Pi ICSP station, as the
  v2's JTAG station (a few wires, one command). Not started.
- **The relay on a second board**, Seeed's XIAO ESP32C3: written
  ([#371](https://github.com/ClaraVnk/nabaztag/pull/371)), waits for a real
  board. The SuperMini's is proven and released.
- **The way back** stays: Violet's configuration (pages 0-3 of the serial
  flash) is never written, and the original firmware, read before the first
  write, goes back with the PICkit.
