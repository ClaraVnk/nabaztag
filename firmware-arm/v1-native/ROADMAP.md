# Nabaztag v1: our firmware, the road ahead

Where the native firmware for the Nabaztag v1 (2005, PIC18LF6525 or
PIC18F6627, Prism 2.5 Wi-Fi card) stands and what comes next, in order.
Each step is proven in the v1 emulator first (`../emulator/tools/`), then
confirmed on Lazare, Clara's 1.4b, one PICkit write per proven fix.

## Done (2026-11-25)

- **Boot, loader, signed updates.** Our loader checks the application with
  HMAC-SHA-256 and a key per rabbit; frame 10 offers an update, the rabbit
  fetches `/vl/v1/fw`, writes slot A or B, falls back on a broken image.
  Violet's firmware can never be updated over the network (proven): ours
  needs the PICkit once.
- **Reaches the Terrier on a real v1.** Four causes found on Lazare through
  EEPROM reports read over ICSP (`../v1-icsp/card-report.py`): card strobes
  held one cycle instead of Violet's eight; card set-up differences; the
  DHCP discover asking for a broadcast reply, which an access point sending
  broadcasts at an OFDM rate never delivers to an 802.11b card.
- **Diagnostics without a serial cable.** The card report, the boot count
  and reset cause, a network report every 40 s (DHCP, DNS, TCP, HTTP, the
  card's events, the access point, our MAC), in the PIC's EEPROM.

## 1. The rabbit's own functions (done; the sound proven on Lazare 2026-11-30)

Frames from the Terrier, the rabbit's reports in `sd=` as Violet's v1:

| | Firmware | Terrier |
|---|---|---|
| Ears to a place (frame 11), one after the other | done | done (#499) |
| An ear that restarted the rabbit never driven again | done | — |
| LEDs (frame 12): the weather in Violet's belly colours | done | done |
| Sounds (frame 13): Faire parler, fetched then played | done | done |
| Asleep (frame 14): LEDs out for the night | done | done |
| Settings (frame 15): network and server, next boot | done | no form yet |
| Head: click, double click, long press (`sd=`) | done | click replays, double drops, long adopts |
| Ears turned by hand (`sd=8R0L`): lovers' ears | done | done |
| Sound switch (AN0, three positions, as Violet reads it) | read at start-up, reported (`vl=`), silent obeyed | shown |
| The sound's bytes checked (`sc=`), its pace reported (`sp=`) | done | read |

On Lazare (2026-11-30): it speaks, once the serial flash is read with
Violet's opcode E8 (52 misreads on its chip). Still to see there: which ear
is left (the dead right one is the one that gets marked), the switch's
three positions (it read FD/FE in all three).

## 2. Everyday use (firmware done 2026-12-16, to confirm on Lazare)

Proven in the emulator against the firmware before
(`../emulator/tools/v1-everyday-proof.sh`), not yet on a rabbit:

| | Firmware | Terrier |
|---|---|---|
| The ears' home: the gap of the wheel found at each start, as Violet's v2 does; the hole after it is place 15, two before upright | done | nothing to change: frame 11's places are the wheel's now |
| An ear with no hole for 3 s left alone until the next start; an ear driven at three restarts in a row never driven again (one until now) | done | — |
| `eh=`: what each ear found (state, the gap's length, holes before it) | done | to read and show (DESIGN.md section 8) |
| A sound played once the ears are still, never under a turning ear | done | — |
| Sounds while asleep held back: not fetched while the answer carries frame 14 | done | nothing to change (it keeps the sound and offers it again) |
| A queue of more than one sound: the poll after a sound goes at once | done | nothing to change (its queue comes out one after the other) |
| `st=00` on the first poll of a start only, also after 65 536 polls | done | — |
| Frame 15 from the page: change network or server without the Pi | done (2026-11-25) | no form yet |
| The Terrier's page for a native v1: its own card (firmware version, update button, the diagnostic read back when it reaches the Terrier) | — | to do |

Then on Lazare, one PICkit write (`build-rabbit.sh`, v=31): the gap's
length its wheels really give (`eh=`), the right ear left alone after three
restarts, the left one upright from anywhere, a queue said in one go. (The
coding is settled: the Terrier sends a v1 ADPCM2 only, since 2026-12-01.)

The 6525 is full: the application is 40 432 of 40 960 bytes (four
library routines went to make room, DESIGN.md section 6). What comes next
in the application must first take something out, or live on the 6627.

A few days of Lazare on it before anyone else.

## 3. WPA2

The Prism 2.5 of Lazare runs station firmware 1.4.2: no WPA. The way:

1. **The card's firmware to 1.7.4** (Intersil's, kept off the public
   repository): written by our firmware through the card's download mode,
   proven in the emulator, tried first on Gengar's spare card, never on
   Lazare's before that.
2. **Host encryption**: the Prism 2.5 has no AES engine, but leaves the
   encryption to the host (as Linux's hostap driver did): the PIC does
   CCMP itself, about 40 ms for a poll, a few seconds for a sound.
3. **The WPA2 handshake in the PIC**: the four messages (HMAC-SHA1,
   PRF, the group key unwrapped with AES). The PMK (PBKDF2, 4096 rounds,
   about 30 s on the PIC) computed by the Terrier or the Pi and sent once
   by frame 15.
4. Proven in the emulator against hostapd (as the v2's WPA3 was), then on
   a real access point in WPA2-only mode.

## 4. Getting it to other owners

- **The case for it**, on the Terrier's v1 guide once Lazare has run it for
  a while: updates over the network for ever after one PICkit write, a
  faster start, a diagnostic instead of a silent blue belly, ears that
  cannot restart the rabbit, the Terrier's functions (weather, sounds,
  night, head), WPA2 when step 3 is done.
- **The install**: today a PICkit and the rabbit opened. A Raspberry Pi
  ICSP station (as the v2's JTAG station: a few wires, three commands)
  would take the PICkit away; its key generated with the owner, the
  rabbit's Violet firmware read and kept first so it can always go back.
- **The way back**: Violet's firmware and its configuration page are kept
  (pages 0-3 of the serial flash are never written), one ICSP write away.
