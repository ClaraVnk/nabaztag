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

## 1. The rabbit's own functions (proving now)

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
| Volume wheel (AN0, three levels, as Violet reads it) | read, reported | — |

Then on Lazare: which ear is left (the dead right one is the one that gets
marked), the volume wheel's real effect, the sound's level and rate.

## 2. Everyday use (next)

- The ears' home: find the gap at the start of a turn at boot, as Violet's
  program does, instead of taking the start as the top.
- Sounds while asleep held back; a queue of more than one sound.
- The Terrier's page for a native v1: its own card (firmware version,
  update button, the diagnostic read back when it reaches the Terrier).
- Frame 15 from the page: change network or server without the Pi.
- A few days of Lazare on it before anyone else.

## 3. WPA2

The Prism 2.5 of Lazare runs station firmware 1.4.2: no WPA. State on
2026-12-02 (DESIGN.md section 10):

1. **Done, in the emulator**: the 4-way handshake, the group key and CCMP
   in the PIC (`make WPA2=1`), against a WPA2 access point of the
   emulator's, with aircrack-ng and tshark as witnesses
   (`../emulator/tools/v1-wpa2-proof.sh`). The PMK is computed off the
   rabbit (`mkimage.py`, 5.4 minutes on the PIC otherwise) and written
   with the image.
2. **It does not fit Lazare's PIC18LF6525** beside the sound, the ears and
   the diagnostics: section 10.4 has the numbers and the options (another
   PIC, or what to give up). It fits a PIC18F6627.
3. **The card's firmware to 1.7.4** (Intersil's, kept off the public
   repository): on a PC with a PCMCIA slot (`docs/RUNBOOK.md`, "Reflashing
   the card"), RAM first; from the rabbit itself through the card's
   download mode is not written.
4. **Then a real access point** in WPA2 mode: what the emulator could not
   establish is in section 10.5.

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
