# A Nabaztag v1 that is not a Nabaztag v1

Violet's own 2005 firmware for the first Nabaztag, run on a build machine:
a PIC18 core, the board around it, and the network behind it. No rabbit, no
PICkit, no WEP access point.

The v1 is a PIC18F6627 with no JTAG and no way to update itself (its code
has no `TBLWT`, and never touches `EECON1`). Its firmware was read over ICSP
from a real rabbit and published by [Newbaztag](https://github.com/trcwm/Newbaztag)
(MIT); it is vendored in `../../vendor/newbaztag`, and `make hex` checks its
SHA-256 before using it.

```sh
make nabv1 hex
./nabv1 --hex nabaztag.hex --seconds 30 --warren 127.0.0.1 --port80 8080
```

```
[     116 ms] uart: W
[     392 ms] card: COR <- 01 (I/O mode)
[     593 ms] card: initialize
[     596 ms] card: enable, port type 1 (BSS), SSID ""
[    1080 ms] uart: .WLAN04Terrier
[    2087 ms] gw: DHCP offer — 10.0.0.42, mask 255.255.255.0, gateway and DNS 10.0.0.1
[    4141 ms] gw: DNS p.nabaztag.com -> 10.0.0.1
[    4793 ms] gw: the rabbit opened 10.0.0.42:1035 -> 127.0.0.1:80
GET /vl/FR/p3.jsp?sn=0019DB00BEEF&ex=000000000000&v=20&st=00&tc=00000000 HTTP/1.0
User-Agent: VIOLET
```

## What is emulated, and from what

| Part | File | Read from |
|---|---|---|
| PIC18 core, standard set (`CONFIG4L` 0x80: XINST off) | `pic18.c` | DS39646C ch. 26 |
| Ports, timers, UART (the firmware's log, 9600), ADC, MSSP | `board.c` | DS39646C; Newbaztag `../../vendor/newbaztag/doc/components.md` |
| AT45DB161 flash (the program frame `05` is written there) | `spi.c` | Atmel datasheet, tables 1–2 |
| OKI ML2870A (register pairs logged), TLC5922 LEDs | `spi.c` | Newbaztag `hardware.c` |
| Prism 2 PCMCIA card, I/O mode: COR, commands, RIDs, FIDs, BAPs | `prism.c` | the firmware's bus routines (`0x3E7C`–`0x3F16`) |
| Ear motors and slot sensors: 17 holes, low 190 ms, high 240 ms, a 1.4 s gap | `ears.c` | Newbaztag, measured on a scope |
| Network behind the card | `../src/gw.c` | shared with the tag's emulator |

The firmware never enables an interrupt, so the core has none. The card
does 802.11 and WEP itself, so the model has no radio: ENABLE reports the
link up, and the card's 802.3 frames (LLC/SNAP at offset 60) go to `gw.c`.
Since the native firmware's loader (2026-11-24): the `RESET` instruction
resets the core (ports inputs, PC 0, RAM kept; "reset: RESET instruction")
instead of halting it, the data EEPROM is readable through EECON1.RD and
takes its content from the hex's 0xF00000 records (the loader's key), and
the flash self-write models the 6525's 8-byte blocks under `--pic 6525`.

Read in the process, against what the sources said:

- The ear motors are RF0/RF1 and RF2/RF3, one direction per pin (not RD1:
  PORTD is the card's data bus). TMR0 counts ear 0's holes on T0CKI, TMR3
  ear 1's on T13CKI.
- The poll interval with frame `03` = 1 is about 11.8 s.
- `MOTORGET` counts holes since power-on: it never wraps at a turn and a
  hand moves it too.
- There is no ear interrupt in the VM (Violet's manual §4.4): a v1 reports
  its ears, and its long press, only if the program does it with `SEND`.

## Options

| | |
|---|---|
| `--hex FILE` | the firmware (`make hex`) |
| `--flash-chip 081` | an AT45DB081B (264-byte pages, 9-bit addresses) for the serial flash, as on Clara's 1.4b rabbit (`../../v1-icsp/dumps/violet-v1-1.4b.hex`); the default is the 2.0b board's AT45DB161. On the 161 the 1.4b firmware lost the program it had just written and never polled again |
| `--seconds N` | virtual time to run; the clock is the PIC's cycle count, so a run is reproducible |
| `--warren HOST`, `--port80 PORT` | where the rabbit's TCP connections go |
| `--mac 0019db00beef` | the card's address, which is the rabbit's `sn` |
| `--ssid NAME` | the network the card reports |
| `--hand EAR SLOTS AT` | a hand turns ear 0 or 1 by SLOTS holes at AT seconds |
| `--press AT HOLD` | the head button, pressed at AT seconds for HOLD seconds |
| `--stall EAR` | ear 0 or 1 is stalled: its motor runs, its wheel never turns (Lazare's right ear, 2026-11-24) |
| `--ears-at SLOT0 SLOT1` | the slot each ear's wheel is at on power-on (3 and 3 by default): homing on the gap must end on the same slots from anywhere |
| `--ear-sag EAR` | that ear's motor pulls the supply down: the PIC restarts 30 ms after each of its starts, as Lazare did at each move of its right ear (2026-11-24). The brown-out is electrical and not modelled; this is its effect |
| `--power-cut AT` | a restart at AT seconds (up to eight): the data EEPROM, the PIC's flash and the serial flash keep their content |
| `--flash FILE` | keep the serial flash (configuration page, program) across runs |
| `--pic 6525` | Lazare's PIC18LF6525: 48 KB, 8-byte flash write blocks (DS39612); the default is the 2.0b board's PIC18F6627, 96 KB, 64-byte rows (DS39646). The row or block written is the one TBLPTR points at when WR is set, as on the part |
| `--pic-flash FILE` | keep the PIC's own flash across runs: the hex is loaded, then FILE laid over it when it exists, and the flash saved at exit. With `--seconds` cut short, a run is a power cut in the middle of whatever the loader was writing (`../tools/v1-loader-proof.sh`) |
| `--trace-flash`, `--trace-oki` | every PIC flash erase and write; the OKI's registers with every byte of a data burst |
| `--trace-clocks` | SSPSTAT (SMP, CKE), SSPCON1, T2CON, PR2, CCP1CON and CCPR1L each time one changes, decoded (SCK rate, the PWM on RC2 and its duty), with the cycle and the PC |
| `--trace-oki-time` | the bus at each OKI chip select when it changes (SCK, SMP, CKE, CKP, the clock on RC2); a pause of 0.5 ms or more before a register write; each data burst in microseconds (start, length, time since the last); every register written since the reset when a sound starts |
| `--mssp-strict` | only a read of SSPBUF clears BF, as the datasheet says (DS39612 15.3); by default BF also falls when a byte starts. Violet's 1.4b writes without reading (0x1D40) and under the strict rule never reaches its card here, which it does on the rabbit; the native firmware reads after every byte and runs the same under both. At exit, with this or `--trace-clocks`: the bytes sent, and how many were started with the last one unread |
| `--realtime` | never faster than the wall clock: for a server that times what it sends (the Terrier holds a v1 while a sound plays). The emulator runs several times faster otherwise, and a hold of 30 s lasted a dozen polls |
| `--slider-live` | AN0 reads the sound switch whatever the OKI's register 31 says. Violet's programs read it at rest (`BUT3`, an interrupt on its change) for their master volume; with the divider dead at rest, as modelled from Lazare, every Violet program plays at volume 0 here (63 <- 0F, 45 <- 00) |
| `--oki-fifo BYTES` | a **model** of the OKI's ADPCM FIFO, the chip having no public datasheet: BYTES deep, emptied at the rate register 35 names while register 33 plays; RB2 (the IRQ line) high when register 29 bit 0 enables it and the FIFO is at most half full; register 06 bit 0 = empty; a byte written to a full FIFO is lost and counted. Without it RB2 stays high and 06 reads 1: the firmware sets the pace alone. Since 2026-12-22 it also logs when the first byte came (`oki: first sample`) and, at the stop, the CRC-16 of all it was fed (`oki: fed crc`), to hold against the file's |
| `--flash-busy MS` | the serial flash busy (status bit 7 low) for MS ms after each page program or erase, as the AT45DB's tEP (up to 20 ms); without it the chip is always ready; a read of the main memory meanwhile gives zeros and is counted (`oki: fed crc ..., N read(s) of the serial flash while it programmed`, 2026-12-22) |
| `--trace-bus`, `--trace-pins`, `--trace-net`, `--hot` | what the card, the pins, the gateway and the PC did |
| `--air LISTEN PEER` | the card's ad hoc setup cell (`--press 0 1`: the head held at power-on, port type 0, `nabaztagXX`, channel 11) as 802.11 frames on UDP 127.0.0.1 (`air.c`): beacons, probe responses, the host's frames as IBSS data frames; what comes in is taken as the card would (plain data, its channel, its BSSID) and dropped with its reason otherwise. One datagram a frame, the channel in its first byte. For `../tools/v1-relay-setup-proof.sh`; implies `--realtime` |
| `--server-vanish AT`, `--server-close AT` | at AT seconds the server dies without a FIN, or closes its connections |
| `--link-down AT SECONDS` | the access point is gone from AT for SECONDS (0: for good); the card reports link status 2, then 1 when it is back |
| `--dns-mute UNTIL` | no DNS answer before UNTIL seconds (0: never) |

The last three are what `../tools/v1-study.sh` uses to see how Violet's
firmware lives through a broken network (`../../v1-icsp/IMPROVEMENTS.md`,
2026-11-24): a card re-initialisation after about 52 s on every failure
path, DNS asked once per power-on.

## Proofs

`../tools/v1-relay-setup-proof.sh`: the ESP32-C3 relay's own set-up of a
rabbit (`../../v1-relay/main/ibss.c`, `v1setup.c`, built for the host)
against this firmware's setup page, on both dumps: found, read, written,
read back, started, and the rabbit then joins the relay's cell and asks
for the Terrier's name.

`../tools/v1-proof.sh` (from `firmware-arm/emulator`, on a machine with podman):

- alone: the rabbit joins, takes DHCP, resolves `p.nabaztag.com` and sends
  its poll;
- `--terrier <checkout>`: the Terrier's own `p3.jsp` handler answers
  (tools/v1_warren.py in the Terrier). The program is taken (`tc` becomes
  its id), the ears go to 5/10 then 2/3 and stop, a hand on the right ear is
  reported as `sd=8603`, a 3-second press as `sd=0004`, and two v1 of one
  owner in "amoureux" follow each other.

`../tools/v1-native-proof.sh`: our own firmware for the v1
(`../../v1-native`, SDCC) on Lazare's board, built and run here: joins,
DHCP, DNS, polls `../tools/v1_native_warren.py` every 10 s, moves the ears,
writes its configuration page in the serial flash; PASS/FAIL with the
image's flash and RAM use.

`../tools/v1-loader-proof.sh`: its loader (v1-native DESIGN.md section 7):
the first boot seeds slot A, an offered update is downloaded, installed and
polls, a bad signature is refused, twelve power cuts at random points of
the update each end on a polling image, a corrupt PIC row is repaired from
the slot, a corrupt slot falls back to the other, an image that never feeds
the watchdog is abandoned after five boots.

`../tools/v1-audio-proof.sh`: its OKI path against Violet's 1.4b playing
the same 16 kHz tone: the start registers, the burst lengths and every data
byte equal.

`../tools/v1-oki-timing.sh`: what that proof cannot see (2026-11-30, Lazare
playing noise with equal registers and bytes): the SPI bus and the clock
the OKI is driven with, the boot table's pauses, every register the chip
holds when the tone starts, and the pace on the modelled FIFO, the native
firmware against Violet's 1.4b.

`../tools/v1-esp32-proof.sh`: the native firmware built with `LINK=esp`,
its Wi-Fi through a bridge on UART1 (`--esp`; `esp.c` around the bridge's
own `../../v1-esp32/main/link.c`): polls, a sound, the PIC's update, on a
clean line, a bad one (`--esp-lose N`, `--esp-corrupt N`, `--esp-garble N`:
the Nth answer lost or flipped, the Nth command flipped), a slow one
(`--esp-latency MS`) and with the Wi-Fi gone (`--esp-wifi-down AT SECONDS`;
`--esp-wifi-at SECONDS` is when it first comes up). `--esp-kx-at SECONDS
STATE COLOURS` (up to eight) is the bridge's adoption key from then on, as
its `S` says it (state 0 none, 1 pending, 2 confirmed, 3 refused; five
colours of 0-7), and `--esp-old-s` answers `S` as a bridge of before did,
in nine bytes (`../tools/v1-reborn-colours-proof.sh`). With `--esp`, UART1 has
its timing (ten bit times a byte each way) and the part's two-byte receiver
with its overrun.

`../tools/v1-reborn-stream-proof.sh`: a sound played while it arrives
(2026-12-22, `LINK=esp`): against the same build made with `-DSOUND_WHOLE`
(fetched whole first, as before), the wait before the first sample, the
FIFO never empty, the CRC of what the OKI was fed, no byte of the line
lost, no read of the flash while it programs (`--flash-busy 20`); on a
FIFO of 128 with a bad line, on a slow line (`--esp-latency 12`), with the
server stalling under the sound (`--esp-stall BYTES SECONDS`: nothing more
from the server for that long, that many bytes down, in the emulator's
seconds) and with the connection lost (the warren's `--sound-cut BYTES`;
`--sound-at POLL` offers the sound once the ears are home).

`../tools/v1-sound-crc-proof.sh`: a sound's bytes from the server to the
OKI (2026-11-30, Lazare still playing noise with the pace, the bus and the
registers Violet's): fetched as frame 13's sound and played under
`--mssp-strict`, the poll's `sc=` three times the file's CRC, the OKI's
bytes and the serial flash's equal to the file, no byte sent on a BF left
set.

`../tools/v1-everyday-proof.sh`: everyday use on the native firmware
(2026-12-16), each point against the firmware before it, built from git
(`V1_BASE`): the ears' home found on the wheel's gap from four places at
power-on, an ear that never turns, an ear that restarts the rabbit, a
power cut under a turning ear, an ear order and a sound in one answer, a
sound held while asleep, a queue of three sounds, `st=00` across the wrap
of the poll count.

`../tools/v1-violet20-terrier.sh --terrier <checkout>`: a v1 on Violet's
firmware (2.0b, or 1.4b with `V1_FW=1.4b`) served by the Terrier's real
code through a morning of four services' sounds, then to sleep and awake:
the programs it runs, each answer's size, the volume registers at each
sound, what an ADPCM2 decoder makes of the bytes, starts and resets, the
LEDs. It prints, it does not judge (2026-12-01, an owner's three faults).

The MSSP takes its time since then: a byte lasts eight SCK periods at the
rate SSPCON1 sets, BF falls when it starts and rises when it is out, a
write in between is a collision (WCOL, logged). It was done at once, so a
bus at Fosc/16 and one at Fosc/4 gave the same log.

`../tools/v1-sha-proof.sh`: the loader's SHA-256 and HMAC-SHA-256 in
assembly (`../../v1-native/src/loader/sha256.asm`) run on the emulated PIC with
the test image `make shatest`: FIPS 180-4's vectors (the million 'a'
included), RFC 4231's cases 1-5, compared with Python's hashlib and hmac;
the time per block.

The warrens of these proofs run in a container on the host network, like
the emulator: on a Mac the podman machine's network is not the Mac's.

## The 1.4b firmware and the watchdog

Lazare's firmware (`../../v1-icsp/dumps/violet-v1-1.4b.hex`, a PIC18LF6525)
runs with `--hex` and `--flash-chip 081`. Its configuration keeps the
watchdog on (CONFIG2H 0F, ~512 ms) and the brown-out reset on (CONFIG2L 0A);
the 2.0b dump has both off. The emulator now resets the PIC when the
watchdog is on and no CLRWDT came in its period, and logs it: the 1.4b
firmware never let it expire, ears turning included. The brown-out is
electrical and not modelled: on the rabbit, two ear motors started in the
same step restarted it (2026-11-24); the Terrier's program now starts one
at a time, and the emulator shows the left ear starting 2 ms after the
right one stops:

```sh
podman run --rm --network host -v firmware-arm/v1-icsp/dumps:/d:ro,Z nabaztag-v1 \
    --warren 127.0.0.1 --port80 28080 --hex /d/violet-v1-1.4b.hex --flash-chip 081 --seconds 120
```

