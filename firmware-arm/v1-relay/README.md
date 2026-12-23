# A Nabaztag v1's Wi-Fi relay (ESP32-C3)

A v1's Wi-Fi card (Prism 2.5) knows open and WEP networks only; houses are
WPA2/WPA3 now. The relay is an ESP32-C3 SuperMini beside the rabbit: a
station of the house network, and a small access point of its own that the
rabbit joins, with NAT between the two. **Nothing is flashed in the rabbit,
no PICkit, no Raspberry Pi**: the relay points the rabbit's own setup page
at its cell by itself (below, "The rabbit"). Works with Violet's 1.4b and
2.0b firmwares and with ours.

## Where it stands

**Proven on Lazare on 2026-12-22**, a v1 on Violet's 1.4b with its Prism
2.5 card: the relay set the rabbit up by itself, the rabbit joined the
relay's cell (in 802.11b, in 3 s) and reached the Terrier through it.
Release `v1-relay-0.2.0`. Violet's 2.0b is proven in the emulator only.
Not measured yet: the relay powered from the rabbit's J3 ("Power").

## What to buy

- an **ESP32-C3 SuperMini** (USB-C, 4 MB of flash);
- a USB-C **data** cable, for the first flash;
- a USB charger, to power it beside the rabbit;
- optional: the box below, printed in two colours.

## Quick start

On a Mac, a Linux PC or a Raspberry Pi, the C3 on USB, from the
repository's root:

```
sh firmware-arm/v1-c3/c3.sh setup                  # once
sh firmware-arm/v1-c3/c3.sh flash violet           # writes the relay
sh firmware-arm/v1-c3/c3.sh wifi "SSID" "PASSWORD" # the house's Wi-Fi
sh firmware-arm/v1-c3/c3.sh rabbit                 # the relay sets the rabbit up
```

Before `rabbit`: unplug the rabbit, plug it back in with its head held
down (its belly blinks blue), the relay beside it.

**Or from a phone**: on its first start the relay opens
`terrier-reglage-XXXX`. Join it, the page opens: your network, its
password, then "Set the rabbit up" ("Régler le lapin"), the rabbit
started head held.

Then adopt the rabbit on the Terrier, as any v1 on Violet's firmware.
The details of each step follow.

## Option: a Nabaztag:tag (v2) behind the relay

For a v2 running Naboot that the house's Wi-Fi drops (a TP-Link mesh, its
roaming and band steering; asked 2026-12-23): the relay's cell on
**WPA2-PSK** instead of open. The rabbit then sees one small 2.4 GHz
network that never steers it, and the relay is the mesh's client. **Off by
default; a v1 cannot join a WPA2 cell**, so one relay serves a v1 or a
v2, never both.

- on the relay's page, "Option : un Nabaztag:tag (v2) derrière le relais":
  "WPA2, pour un Nabaztag:tag (v2) seulement" and a key of 8 to 63
  characters without space; or on USB `sh ../v1-c3/c3.sh cell wpa2 "KEY"`
  (`cell open` goes back);
- the rabbit is set up on its own page as on any WPA2 network: network
  `terrier-XXXX`, WPA2, that key, DHCP. The first station to join within
  ten minutes is bound, as a v1 is. The relay does not set a v2 up itself;
- changing the cell's kind forgets the bound rabbit.

What the cell is, chosen from what Naboot's stack takes (`ieee80211.c`,
`eapol.c`, read in the 1.2.1.8 tree: RSN with CCMP pairwise, a CCMP or
TKIP group key, AKM PSK or SAE; TKIP pairwise and WPA1 refused; no MFPC
bit on a PSK network; an RT2501, 802.11b/g): RSN, **CCMP** pairwise and
group (named: unset, ESP-IDF offers TKIP too, with a TKIP group key), AKM
PSK, no WPA3/SAE, management frame protection neither required nor
announced (`esp_wifi_disable_pmf_config`), 802.11b and g, never n; the
open set-up cell and a v1's stay 802.11b alone. 2.4 GHz is all a C3 has.

**The channel is the house's**, not a fixed one: a C3 has one radio, and
its access point follows its station. It is fixed as long as the relay
stays on the same node of the mesh; if the mesh moves the relay to a node
on another channel, the cell moves with it and the rabbit finds it again
by scanning (as after a box's restart). A relay near one node, at 8 dBm,
seldom moves.

The guard opens for a v2 what a v2 needs and a v1 never did: the Terrier's
**XMPP ports, 5222 and 5223**, beside 80 and 443 -- still the Terrier's
addresses only, still no house LAN, no ICMP, no other name. With the option
off they stay refused, as before. The key travels once, in clear, from the
phone to the relay's page (the set-up cell, or the house's network): choose
it for this cell alone.

## Setup (USB, never over the air)

On a Mac, a Linux PC or a Raspberry Pi, the C3 plugged in by USB, from the
repository's root (Python 3 is all it needs; no container, no ESP-IDF):

```
sh firmware-arm/v1-c3/c3.sh setup                  # once
sh firmware-arm/v1-c3/c3.sh flash violet           # writes the relay
sh firmware-arm/v1-c3/c3.sh wifi "SSID" "PASSWORD" # the house's Wi-Fi
```

`flash` writes the image `sh build.sh` leaves in out/ (a build output, not in git) if there is one, else the
published release `v1-relay-0.3.0`, checked against its SHA-256 first. `wifi`
goes as Improv Wi-Fi, so a name or a password with spaces arrives whole
(the plain line stops at the first space). Then `rabbit`, `status`,
`tx DBM`, `forget`, `host NAME` the same way. `status` asked of a relay
that has just started waits for it to join the house, and says so: opening
the port used to restart the C3 (DTR dropped before RTS), and every
`status` answered a relay two seconds old (2026-12-22). Its USB talk is tested against the
relay's own parser: `sh ../v1-c3/test-usb.sh`. The same script flashes the bridge for our own firmware (`flash reborn`, ../v1-c3/c3.sh).

**Or from a phone**, as the Karotz and the tag (Clara, 2026-12-21): on its
first start, and for ten minutes after a short press on BOOT, the relay
opens `terrier-reglage-XXXX` instead of the rabbit's cell; join it, the
page opens by itself (network, password, server, transmit power, and the
rabbit's set-up), and once the house is joined the rabbit's cell comes
back. The page is dressed as the rabbits' own (`../pages/page_a.html`), in
French or English after the phone's language; `sh test/page-shots.sh`
photographs every state of it on the host, light and dark. On that cell a phone
reaches the page, DHCP and DNS, nothing else, not even the Terrier
(`guard_setup`, tested in `test/guard_test.c`); the house's side never
sees the page. Held 3 s, BOOT still forgets the rabbit. The LED blinks
twice a second while the set-up cell is up.

## The rabbit: set up by the relay

A v1 is told its network on its own page, which it serves on an **ad hoc**
cell (`nabaztagXX`, head held at power-on, belly blinking blue) that no
phone or Mac joins. It took a Raspberry Pi and a USB dongle
(`../v1-setup`). The relay does it itself (Clara, 2026-12-22: "le but
c'est que les gens n'utilisent que le C3"):

1. unplug the rabbit; plug it back in **with its head held down**: the
   belly blinks blue; put the relay beside it;
2. on the relay's page, "Régler le lapin" -- or a second short press on
   BOOT while the set-up cell is up, or `sh ../v1-c3/c3.sh rabbit` on USB;
3. the relay finds the cell, reads the rabbit's page, writes its server
   (the relay's, `terrier.cyberloutre.fr:80` by default) and its network
   (`terrier-XXXX`, open, DHCP), reads them back, then "Update and start".
   The rabbit restarts and joins the relay's cell; it is the one bound.

How: ESP-IDF has no IBSS mode, and an IBSS needs no association. The relay
leaves the house for a minute, listens in promiscuous mode, and sends raw
data frames with ToDS = FromDS = 0 and the cell's BSSID as address 3
(`esp_wifi_80211_tx`, which takes non-QoS data frames from a station that
is not connected: read in v5.4.1's `libnet80211.a`,
`ieee80211_raw_frame_sanity_check`). Above them `main/ibss.c` has the least
that asks a page: ARP, IPv4, one TCP connection. Its own, not a lwIP
interface: the same bytes run on the host against the rabbit's 2005 TCP
(the proof is of this code, not of Linux's), nothing of the house's lwIP
sees 192.168.0.0/24 (many a house's own network), and every step counts
what it sent, lost and repeated. `main/v1setup.c` is what is asked, in the
order `../v1-setup/v1-setup.sh` did it by hand.

**Nothing is written to what is not a Nabaztag**: the cell must be an open
IBSS (never an access point) named `nabaztag` + the last byte of its
sender's MAC; 192.168.0.1 must be that sender; the page must be Violet's
("Nabaztag Manual Configuration") and show that MAC as its serial. Then
read, write without starting ("Update"), read back, and only then "Update
and start": a rabbit never starts on settings it did not show.

Telemetry from the first version, on USB (`rabbit: ...` lines) and on the
page: each step with its time, the channel and signal, every HTTP exchange
(bytes, time, resends), frames sent, refused by the radio, received,
repeated, and how it ended. While it runs the LED is lit with a short wink;
the set-up cell may drop for a moment (the radio moves to channel 11, the
rabbit's; a relay with no house network yet is there already).

The cell is `terrier-XXXX` (the relay's MAC suffix). A rabbit set up some
other way (the Pi, `../v1-setup`) is bound when it is the first to join.

Other lines: `host NAME` (another Terrier), `tx DBM` (2-20, see Power),
`forget`, `rabbit stop`. The LED: steady, the rabbit is there; slow blink,
house joined and no rabbit; fast blink, no house network.

**8 dBm by default** (`tx 20` for the old full power): at 20 dBm Clara's
iPhone never associated with the set-up cell, and did at the first try at 8
(2026-12-22). A SuperMini's antenna is badly matched; full power garbles
its own frames. The bridge (`../v1-esp32`, the same board) does the same.

## The box

![the relay's box, as `box/preview.sh` renders it](box/relay-preview.webp)

`box/relay-box.scad`: 27.5 x 21.8 x 12 mm, the SuperMini on rails with a
stop behind its USB-C (fed by a USB charger: no capacitor, no J3 wires),
a hole for BOOT (a paper clip), the LED through a 0.4 mm skin, and the
Terrier's rabbit (the apps' icon, traced) inlaid in the lid for a second
colour. `sh box/render.sh` writes the three STLs; `sh box/preview.sh` the
picture, rendered with EEVEE on the dev VM's GPU. Check the board's
dimensions with calipers against the `.scad`'s first lines before printing.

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

## Power

From a USB charger by default. **On the rabbit, possible but to be measured
first**: J3 ("UART", 4 pins, above the PICkit's J2) carries 3.3 V and GND
from the board's LM1117-3.3 (800 mA, shared with the PIC, the LEDs, the
flash, the OKI and the Prism card). Two Dupont wires to the SuperMini's 3V3
and GND, nothing soldered. The risk is the current peak when the C3
transmits (up to ~350 mA at full power) on top of the Prism's: the 1.4b
resets on a brown-out (CONFIG2L BOREN). So: the 1000 uF capacitor across
3V3/GND at the C3, `tx 8` to start, and a day of
watching the rabbit's `rabbit_events` for unexplained boots before calling
it safe. The relay sits next to the rabbit; 8 dBm reaches a router in the
same room, not always two walls away.

## Proof

`sh test/run.sh`: the rules on the host (Alpine, UBSan), 68 checks -- who
joins, what is routed, what the DNS answers, the v2 option's ports off and
on, what is taken for a WPA2 key -- then the control: the same
tests against a relay that routes everything must fail (24 route checks
catch it); then the gates of the rabbit's set-up (`test/setup_test.c`):
what is taken for a rabbit's cell and page, and that nothing is sent to
what is not. `build.sh` then checks in the ELF that `ip4_input` calls the
guard (`objdump`), so the rules are on the path, not beside it.

`sh ../emulator/tools/v1-relay-setup-proof.sh` (dev VM, ~5 min): the
set-up itself, `main/ibss.c` and `main/v1setup.c` built for the host,
against **Violet's own firmware** in the v1 emulator (2.0b, and Lazare's
1.4b), head held at power-on, its ad hoc cell as 802.11 frames
(`../emulator/v1/air.c`). The relay finds the cell, reads, writes, reads
back, starts; the rabbit restarts on `terrier-ab12`, takes an address and
asks for the Terrier's name, after a power cut too. The same with one
frame in five lost and one in five repeated. Controls: with ToDS set in
the relay's frames the card drops them and the rabbit keeps its settings;
a rabbit not in setup mode is sent nothing. (Found on the way: the
emulator's card raised no Alloc event after a transmit, so Violet's
firmware waited 340 ms per frame and the 1.4b's watchdog cut the page in
the middle; fixed in `../emulator/v1/prism.c`.)

`../emulator/tools/v2-relay-wpa2-proof.sh` (dev VM, ~3 min, ~15 with a
Terrier image): the v2 option. A C3's radio is not emulated (Espressif's
QEMU has no Wi-Fi; the soft-AP's 802.11 is a closed library), so there is
no v2-to-C3 link to run; the nearest thing, each side its real code:
Naboot 1.2.1.8's 802.11 stack against **hostapd 2.11's own authenticator**
(`../emulator/hostapd/`, the code ESP-IDF's soft-AP forked) set as
`cell_apply` sets the cell -- it writes the RSN element, takes the rabbit's
association request, verifies its MICs with keys it derived alone, and the
rabbit unwraps its group key; the same announcing PMF capable; the rabbit
put out and back; control, a wrong key never passes. Then a whole rabbit
on that cell, its address by DHCP and the Terrier by name **through the
relay's own `guard.c` and `dnsmsg.c`** (`rabbit-vm --relay`), to a real
Terrier on 80/5222/5223: the key exchange, XMPP, and after the owner's
confirmation TLS 1.3 PSK; control, the option off, the pages pass and XMPP
is refused.

What only a C3 beside a v2 will tell: what the closed soft-AP puts in its
beacon and answers to the v2's association request (ESS alone in its
capabilities, 802.11b/g rates); rates, ACKs and range at 8 dBm; the cell
following the house's channel when the mesh moves the relay, and how long
the rabbit takes to find it again; the NAT under a v2's traffic (a session
held for days, sounds of 200 KB); the boot over HTTPS (443) through the
relay; and whether the mesh treats the C3 better than it treated the
rabbit. hostapd 2.11 is the upstream of ESP-IDF's fork, not the fork.

What only a C3 beside a rabbit will tell: that `esp_wifi_80211_tx` puts
these frames in the air and that the Prism card takes them (the emulator
has no radio: no ACK, no rate, no loss but the one asked for); whether the
card answers a station it has not seen beacon (after four ARP asks in vain
the relay beacons as a joined station does, and the report says so); whether the
C3 ACKs the rabbit's frames when not associated (the report counts the
repeats it hears); that the soft-AP lets the channel move with a phone on
it; then, as before, that the Prism card joins an ESP32's cell (802.11b
rates are on), the NAT under the rabbit's traffic, the current on J3.

Lazare answered the first of these on 2026-12-22: the card took the
relay's frames and the rabbit was set up, and the card joins the relay's
cell in 802.11b alone, never in b/g/n.

## What bites

- **The rabbit's cell is 802.11b alone.** On Lazare a b/g/n cell was never
  joined, on channel 13 or 6; in b alone it joined in 3 s (2026-12-22).
- **8 dBm by default.** At 20 dBm a phone never joined the set-up cell
  (2026-12-22). 8 dBm reaches a router in the same room, not always two
  walls away: `tx DBM` (2 to 20) raises it.
- **The rabbit must be in its set-up mode** before `rabbit`: unplugged,
  plugged back with its head held, belly blinking blue. A rabbit not in
  set-up mode is sent nothing.
- **One relay, one rabbit.** The first station after setup is bound; any
  other is refused. Held 3 s, BOOT forgets it.
- **The Terrier only.** The rabbit reaches the Terrier's addresses on 80
  and 443, nothing else: no other server, no house network. `host NAME`
  names another Terrier.
- **The C3 is 2.4 GHz only**: a 5 GHz-only house network is not seen.
- **Opening the USB port used to restart the C3** (DTR dropped before
  RTS), and every `status` answered a relay two seconds old. Fixed in
  `c3ctl.py` (2026-12-22).
- **Measure the board before printing the box**: calipers against the
  `.scad`'s first lines.
- **Power from J3 is not measured yet**: a USB charger by default.
