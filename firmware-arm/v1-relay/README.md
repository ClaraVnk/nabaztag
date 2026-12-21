# A Nabaztag v1's Wi-Fi relay (ESP32-C3)

A v1's Wi-Fi card (Prism 2.5) knows open and WEP networks only; houses are
WPA2/WPA3 now. The relay is an ESP32-C3 SuperMini beside the rabbit: a
station of the house network, and a small access point of its own that the
rabbit joins, with NAT between the two. **Nothing is flashed in the rabbit,
no PICkit**: its Wi-Fi setup page is pointed once at the relay's cell. Works
with Violet's 1.4b and 2.0b firmwares and with ours.

**Not run on an ESP32 yet.** The firmware builds (0 warnings), its rules are
proven on the host (below); the radio, the NAT and the setup over USB wait
for the boards.

## Better than a MAC filter

The rabbit's cell is open: the Prism card knows no WPA, and ESP-IDF's
soft-AP no WEP ("Do not support AUTH_WEP ... in soft-AP mode",
`esp_wifi_types_generic.h`, v5.4.1). A MAC filter alone can be fooled by
copying the rabbit's MAC (Clara, 2026-12-20). So the filter is not what
protects the house; what a station on the cell can reach is (`main/guard.c`,
enforced in lwIP's `ip4_input` before any routing, NAT or not):

- **one station at a time**: a second one wearing the rabbit's MAC while it
  is there is refused, not swapped in;
- **bound once**: the first station after setup is the rabbit; any other MAC
  is refused afterwards (held 3 s, BOOT forgets it and opens 10 minutes);
- **the Terrier only**: TCP to the Terrier's addresses on ports 80 and 443;
  the relay's DHCP and DNS; nothing else -- no house LAN (router page, NAS,
  computers), no internet beyond the Terrier, no ICMP, no fragments;
- **its own DNS**: the Terrier's exact name is answered, any other name gets
  NXDOMAIN, and no outside DNS is reachable (no tunnel through it).

Someone who copies the MAC gets what the internet already gets: the
Terrier's public pages. WEP would not have done better (broken in minutes).

## Setup (USB, never over the air)

On a Mac, a Linux PC or a Raspberry Pi, the C3 plugged in by USB, from the
repository's root (Python 3 is all it needs; no container, no ESP-IDF):

```
sh firmware-arm/v1-c3/c3.sh setup                  # once
sh firmware-arm/v1-c3/c3.sh flash violet           # writes the relay
sh firmware-arm/v1-c3/c3.sh wifi "SSID" "PASSWORD" # the house's Wi-Fi
```

`flash` writes the image `sh build.sh` leaves in out/ (a build output, not in git) if there is one, else the
published release `v1-relay-0.1.0`, checked against its SHA-256 first. `wifi`
goes as Improv Wi-Fi, so a name or a password with spaces arrives whole
(the plain line stops at the first space). Then `status`, `tx DBM`,
`forget`, `host NAME` the same way. Its USB talk is tested against the
relay's own parser: `sh ../v1-c3/test-usb.sh`. The same script flashes the bridge for our own firmware (`flash reborn`, ../v1-c3/c3.sh).

**Or from a phone**, as the Karotz and the tag (Clara, 2026-12-21): on its
first start, and for ten minutes after a short press on BOOT, the relay
opens `terrier-reglage-XXXX` instead of the rabbit's cell; join it, the
page opens by itself (network, password, server, transmit power), and once
the house is joined the rabbit's cell comes back. On that cell a phone
reaches the page, DHCP and DNS, nothing else, not even the Terrier
(`guard_setup`, tested in `test/guard_test.c`); the house's side never
sees the page. Held 3 s, BOOT still forgets the rabbit. The LED blinks
twice a second while the set-up cell is up.

The cell is `terrier-XXXX` (the relay's MAC suffix). Point the rabbit at it
from its setup page (RUNBOOK, "Setting up a Nabaztag v1's Wi-Fi"), open
network. The first rabbit that joins is bound.

Other lines: `host NAME` (another Terrier), `tx DBM` (2-20, see Power),
`forget`. The LED: steady, the rabbit is there; slow blink, house joined and
no rabbit; fast blink, no house network.

## Power

From a USB charger by default. **On the rabbit, possible but to be measured
first**: J3 ("UART", 4 pins, above the PICkit's J2) carries 3.3 V and GND
from the board's LM1117-3.3 (800 mA, shared with the PIC, the LEDs, the
flash, the OKI and the Prism card). Two Dupont wires to the SuperMini's 3V3
and GND, nothing soldered. The risk is the current peak when the C3
transmits (up to ~350 mA at full power) on top of the Prism's: the 1.4b
resets on a brown-out (CONFIG2L BOREN). So: the 1000 uF capacitor across
3V3/GND at the C3 (the box has its cradle), `tx 8` to start, and a day of
watching the rabbit's `rabbit_events` for unexplained boots before calling
it safe. The relay sits next to the rabbit; 8 dBm reaches a router in the
same room, not always two walls away.

## The box

`box/relay-box.scad`: 27.5 x 33.6 x 14.1 mm, the SuperMini on rails with a
stop behind its USB-C, the capacitor's cradle, a slot for the two J3 wires,
a hole for BOOT (a paper clip), the LED through a 0.4 mm skin, and the
Terrier's rabbit (the apps' icon, traced) inlaid in the lid for a second
colour. `sh box/render.sh` writes the three STLs; `sh box/preview.sh` the
picture, rendered with EEVEE on the dev VM's GPU. Check the board's
dimensions with calipers against the `.scad`'s first lines before printing.

## Proof

`sh test/run.sh`: the rules on the host (Alpine, UBSan), 35 checks -- who
joins, what is routed, what the DNS answers -- then the control: the same
tests against a relay that routes everything must fail (11 route checks
catch it). `build.sh` then checks in the ELF that `ip4_input` calls the
guard (`objdump`), so the rules are on the path, not beside it.

What only the boards will tell: that the Prism card joins an ESP32's cell
(802.11b rates are on), the NAT under the rabbit's traffic, the current on
J3, the LED and BOOT positions.
