# A modern Wi-Fi card for the Nabaztag v1, nothing flashed in the rabbit

The v1 reaches the network through a PCMCIA Prism 2.5 card: 802.11b, open
or WEP, nothing a 2026 box still offers. The goal (2026-12-20): something in
the card slot that the PIC takes for its Prism card, on Violet's stock
firmware 2.0b (PIC18F6627, what owners run) and 1.4b (PIC18LF6525, Lazare),
and that joins the house network in WPA2/WPA3. Owners have no PICkit: the
PIC's firmware stays as it is.

**Verdict.** An ESP32-C3 cannot be that card, alone or with simple glue
(numbers below). A Raspberry Pi Pico 2 W (RP2350, PIO, two cores, CYW43439
WPA2/WPA3) can: its firmware is here, built, and its card logic runs both
stock firmwares to DHCP, DNS and a downloaded program in the emulator.
Nothing has run on hardware yet. For the C3s already bought, the relay
outside the rabbit (path d) is the no-hardware-change way.

## Measured: what the PIC asks of its card

Wiring: Violet's FCC schematic of the 1.4b board
(`../vendor/newbaztag/doc/schematics/schematics-630159.pdf`, LLC_5_france,
1 Dec 2005). Everything else: `tools/bus-measure.sh`, which runs both stock
firmwares in the emulator with `--bus-log` (every card cycle, timed in PIC
instruction cycles) and sums the logs with `tools/bus-summary.py`. The PIC
runs at Fosc 24 MHz, HS without PLL (CONFIG1H 02 in the 2.0b, 22 in the
1.4b): one instruction cycle = 166.7 ns. The bus routines are the same
instructions in both firmwares (2.0b at 0x3E7C-0x3F16), so are the numbers.

| | 2.0b and 1.4b, identical |
|---|---|
| Lines | **21**: A0-A7 (RE0-RE7), D0-D7 (RD0-RD7), /IORD RF7, /IOWR RG4, /OE RF5, /WE RF6, RESET RF4 |
| Tied on the board | /CE1, /REG, A10-A25 to ground; A8 and A9 to A7; /CE2 open: 8-bit cycles on D0-D7 |
| Not wired | **/WAIT**, READY/IREQ, INPACK, BVD1/2, CD1/2, VS1/2, WP/IOIS16, D8-D15 |
| Width | 8 bits; a 16-bit register is two byte cycles, **low then high** (writes act on the high byte, a DATA read advances on it) |
| Attribute memory | one write in a whole run: COR (0x3E0, bus address E0) <- 01. **The CIS is never read** (0 /OE cycles) |
| RESET | active high; driven high 3.3 ms after power-on (floating before), low at 283 ms; the COR write 111 ms later, INITIALIZE 312 ms later; again a 100 ms pulse at every re-initialisation of the card (after ~52 s of failures) |
| Read cycle | /IORD low 11 cycles (1.83 us); address set 1 cycle (167 ns) before it falls; **PORTD read 9 instructions after the fall: data needed within 8 cycles, 1.33 us**; the PIC drives D0-D7 again 3 cycles (500 ns) after /IORD rises |
| Write cycle | /IOWR low 9 cycles (1.50 us); data set 1 cycle before the fall and kept 1 cycle (167 ns) after the rise; address kept 11 cycles |
| Spacing | 16 cycles (2.67 us) from a rise to the next fall, 25 cycles (4.17 us) fall to fall; at most 110 cycles per ms |
| Polling | no interrupt: EVSTAT read about 13 500 times a second, for ever |
| Registers read | EVSTAT, STATUS, OFFSET0/1 (busy bit), RXFID, ALLOCFID, DATA0; INFOFID once, in the 1.4b run that re-initialises the card and loses the access point |
| Registers written | CMD, PARAM0, SELECT0/1, OFFSET0/1, DATA1, EVACK, INTEN <- 0000 |
| Commands | INITIALIZE, ENABLE, ALLOCATE (once, 1600 bytes), TRANSMIT with reclaim (010B), ACCESS read (FC01 own MAC, FD40 port status, FD41 current SSID), ACCESS write (FC00 FC02 FC03 FC06 FC07 FC2A FC84 FCB0 FCB3 FCB4, FCE5 at a re-initialisation) |
| Never used | the card's identity RIDs (no firmware version check), INQUIRE (scan), RESP0, TXCOMPLFID, AUX |
| BAPs | reads through BAP0 only, writes through BAP1 only; RX frames read at offsets 44 (length), 46 (802.3 header), 66 (type), 68 (payload) |

```
firmware-arm/v1-wifi/tools/bus-measure.sh /tmp/v1-bus      # ~1 min on the dev VM
```

## The four paths

**a) ESP32-C3 alone in the slot: no.** 21 lines against 16 GPIOs on the
chip (GPIO12-17 belong to its flash) and 13 brought out on a SuperMini
(GPIO0-10, 20, 21). Even with enough pins: a read must be answered within
1.33 us, about 13 500 times a second (the EVSTAT polling), on a single core that
also runs the Wi-Fi stack, whose interrupts and critical sections the
application cannot pre-empt; an ESP-IDF GPIO interrupt alone is reported
at 1-2 us to reach its handler (not measured here). /WAIT is not wired on the
board, so a slow card cannot stretch the cycle: a late byte is simply read
wrong. The emulator shows what a late card does: answering 1.5 us after
the fall, both firmwares never get an address (control `late` below).

**b) ESP32-C3 + glue: only with an FPGA, so no.** Shift registers or
latches (74HC595/165, 74LVC574) fix the pin count, not the deadline: the C3
would still have to answer each read itself. The glue has to answer alone:
the register file, both BAPs with auto-increment, and a whole frame for
DATA0 (the PIC reads up to 1600 bytes without checking busy again), with
the C3 serving commands over SPI. That is card.c's bus side in Verilog on
an FPGA with RAM (an iCE40UP5K: 39 I/O, 1 Mbit SPRAM; GreenPAKs and CPLDs
like the EPM240 have no RAM). Two chips and an FPGA design for what one
Pico 2 W does: not worth it.

**c) A Raspberry Pi Pico 2 W as the card: yes (recommended).** 26 free
GPIOs for 21 lines. PIO sees a strobe in two 150 MHz cycles; core 1 does
nothing but the bus, interrupts off, code in SRAM, and answers through
`card/card.c` (about 40 instructions on the EVSTAT path in the built
image); core 0 runs the CYW43439 (WPA2/WPA3 personal) and the card's
commands. Estimated answer time ~0.35 us against 1.33 us; the proof uses
0.6 us and also passes at the limit. The PIC waits by itself for the slow
parts: it polls EVSTAT for a command's end and OFFSETn's busy bit for a
seek (measured), and waits for its commands as long as needed (6 s tried:
the CYW43 loads its firmware meanwhile).

**d) The relay outside the rabbit: yes, today, with the C3s.** The Prism
card stays; an ESP32-C3 offers an open 802.11b access point that only the
rabbit's MAC may join, and is itself a WPA2/WPA3 station of the house
network with NAPT (ESP-IDF's lwIP has it). The rabbit is pointed at the
relay's SSID once from its setup cell (RUNBOOK, "Setting up a Nabaztag v1's
Wi-Fi from a Raspberry Pi"). No flash, no soldering, works for every v1.
Its limits: an open cell next to the rabbit (MAC filter only; the relay
must refuse to route into the house LAN), a second box with its own power
supply, and the rabbit still on 802.11b. Not built here; `v1-esp32` on
branch `v1/esp32` (PR #300) has the captive portal and Wi-Fi code to start
from.

## Design (path c)

```
   PIC18 (Violet 2.0b / 1.4b)          Pico 2 W
   RE0-7  ---- A0-A7 ---------------- GP8-GP15   PIO: in
   RD0-7  ---- D0-D7 ---- 33R x8 ---- GP0-GP7    PIO: in/out
   RF7    ---- /IORD ---------------- GP16  SM0 v1_read  -> core 1 card_io_read
   RG4    ---- /IOWR ---------------- GP17  SM1 v1_write -> core 1 card_io_write
   RF5    ---- /OE ------------------ GP18  SM2 v1_read  -> card_attr_read
   RF6    ---- /WE ------------------ GP19  SM3 v1_write -> card_attr_write (COR)
   RF4    ---- RESET ---------------- GP20  (pull-down)
   slot VCC 3.3 V -->|-- (Schottky) --- VSYS          core 0: CYW43439 STA,
   slot GND -------------------------- GND            card_service, USB console
```

- `bus.pio`: a read pushes the address, waits for core 1's byte, drives
  D0-D7 and lets go when the strobe rises; an answer that comes after the
  rise is dropped and counted, never driven (the PIC drives the bus 500 ns
  later). A write is latched at the rising edge.
- `card/card.c`: the Prism interface the table above lists, no more. Bus
  side bounded (no loops over buffers, no calls), service side for the
  rest; EVSTAT changed with atomics from both cores. 48 frame buffers of
  2400 bytes (the emulator's gateway sends a whole TCP window at once; 16
  dropped frames and the 34 KB program never arrived).
- Frames: the PIC's 802.3 + RFC 1042 frames become Ethernet II for the
  CYW43 and back; the PIC keeps doing its own DHCP, ARP and TCP. Its serial
  number (`sn`) becomes the CYW43's MAC, read as FC01: a rabbit moved to
  this card is a new rabbit for the Terrier.
- The house network: `wifi <ssid> <password>` on the Pico's USB serial
  port, kept in its last flash sector. The rabbit's own configuration (SSID,
  WEP key) is ignored, its SSID echoed back in FD41 so the PIC is content.
- The rabbit's setup cell (head held at power-on: ENABLE with port type 3,
  "nabaztagXX") becomes an open access point of that name, so a phone can
  reach the setup page. Built, not proven: the emulator does not enter the
  setup mode.

Power: the slot's VCC is the board's LM1117-3.3 (800 mA, shared with the
PIC, LEDs, flash and OKI), which fed the Prism card's own transmit peaks.
The Pico 2 W takes its supply on VSYS (1.8-5.5 V) through its buck-boost;
a Schottky (BAT54, 1N5817) from the slot's VCC to VSYS keeps USB's 5 V out
of the rabbit when the console is plugged. Its consumption against the
Prism's on this rail is to be measured, not assumed.

Bill of materials (one card): Raspberry Pi Pico 2 W; a passive PCMCIA to
CompactFlash adapter (Type II: the card-side 68-pin connector, wired 1:1 to
CF's 50 pins) and a CompactFlash breakout/extender that plugs into it, or a
PCMCIA extender card; 8 resistors 33 ohm (D0-D7); one Schottky diode; wire.
PCMCIA pins used (schematic): D0-D2 30-32, D3-D7 2-6, A0-A7 29-22, /OE 9,
/WE 15, /IORD 44, /IOWR 45, RESET 58, VCC 17/51, GND 1/34/35/68.

## Proof (no hardware)

```
firmware-arm/v1-wifi/tools/card-proof.sh /tmp/v1-card       # ~3 min on the dev VM
```

`emu/nabv1-card` is the v1 emulator with `card/card.c` in the slot
instead of its Prism model (`emu/card-emu.c`: the answer time, core 0's
cadence, the Wi-Fi join, the boot, all set per run). Each run is a stock
firmware polling Violet's wait program from `violet_warren.py`; PASS =
DHCP, DNS for p.nabaztag.com, three polls, the 34 KB program taken
(`st=01&tc=7FFFFFFF`), no frame dropped. 2026-12-20:

| run | 2.0b | 1.4b |
|---|---|---|
| witness: the emulator's own Prism model | PASS | PASS |
| design: card.c, answer 600 ns | PASS | PASS |
| edge: answer 1333 ns, core 0 every 2 ms, 8 s WPA join | PASS | PASS |
| relink: access point gone 20 s at 30 s | PASS | PASS |
| reinit: gone 70 s, the PIC resets and re-initialises the card | PASS | PASS |
| boot: core 0 silent for 6 s | PASS | PASS |
| control: no card (bus floats) | FAIL | |
| control: answer 1500 ns | FAIL | FAIL |
| control: port status never "connected" | FAIL | |
| control: DATA0 bytes high first | | FAIL |

The firmware for the Pico 2 W (`pico/`, Pico SDK 2.2.0 in an Alpine
container) builds to pico/build/v1card.uf2 (a build output, not in git); `build.sh` fails if a
function core 1 runs sits in flash:

```
podman build -t v1-card-pico-sdk -f firmware-arm/v1-wifi/pico/Containerfile.sdk firmware-arm/v1-wifi/pico
podman run --rm -v "$PWD/firmware-arm/v1-wifi":/src:Z v1-card-pico-sdk sh /src/pico/build.sh
```

## What only hardware can say

- The answer time on the RP2350 (PIO + core 1), on a logic analyser:
  /IORD falling to D0-D7 valid, against 1.33 us; and D0-D7 released after
  /IORD rises, against 500 ns.
- The 2.0b board's wiring: the schematic is the 1.4b's; the 2.0b firmware
  drives the same pins with the same routines, the traces are not seen.
- The supply: the Pico 2 W's draw on the slot's 3.3 V while transmitting,
  and the LM1117's temperature.
- The CYW43439 bridging the PIC's frames: its MAC as the PIC's own, DHCP
  through it, and the AP interface's MAC in setup mode.
- The mechanics: an adapter that fits the v1's slot and its cover.

## Next physical step (Clara)

Buy a Raspberry Pi Pico 2 W and a logic analyser if there is none (any
8-channel 24 MHz one). On Lazare, opened: probe /IORD (RF7), /IOWR (RG4)
and D0 with the Prism card in place, and check the read and write cycles
against the table above (1.83 us low, data at 1.33 us). Then flash
`v1card.uf2` on the Pico (BOOTSEL, drag and drop), type `wifi <ssid>
<password>` on its USB console, and wire it to the slot through the
PCMCIA-CF adapter with the card removed: first the bus only, watching
`status` (late reads must stay 0), then the rabbit's poll on the Terrier.
