<p align="center">
  <img src="images/nabaztag.jpg" alt="Nabaztag" height="150">
  &nbsp;&nbsp;&nbsp;
  <img src="images/home-assistant.png" alt="Home Assistant" height="48">
</p>

<h1 align="center">Nabaztag&nbsp;&nbsp;·&nbsp;&nbsp;Naboot&nbsp;&nbsp;·&nbsp;&nbsp;Terrier OS&nbsp;&nbsp;·&nbsp;&nbsp;Le Terrier</h1>

<p align="center">
  <strong>Bring the Wi-Fi rabbits back to life — Nabaztag, Nabaztag:tag and Karotz: new firmware, a new warren, Home Assistant.</strong><br>
  <sub>WPA3 · TLS 1.3 · signed over-the-air updates · a per-rabbit adoption key.</sub>
</p>

<p align="center">
  <a href="https://terrier.cyberloutre.fr/"><img src="https://img.shields.io/badge/warren-Le%20Terrier-8957e5?style=flat-square" alt="Le Terrier, the hosted warren"></a>
  <img src="https://img.shields.io/badge/firmware-Naboot%201.2.1.8-8957e5?style=flat-square" alt="Naboot 1.2.1.8">
  <a href="https://github.com/ClaraVnk/nabaztag/releases/tag/terrier-os-1.0.3"><img src="https://img.shields.io/badge/Karotz-Terrier%20OS%201.0.3%20%C2%B7%20Linux%206.1-8957e5?style=flat-square" alt="Terrier OS 1.0.3, Linux 6.1"></a>
  <a href="https://github.com/ClaraVnk/terrier-ha"><img src="https://img.shields.io/badge/HACS-integration-41BDF5?style=flat-square&logo=home-assistant&logoColor=white" alt="HACS integration"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-Apache%202.0-blue?style=flat-square" alt="License: Apache 2.0"></a>
</p>

The Violet servers went dark around 2011 and every Nabaztag with them. This
project brings them back:

- **[Le Terrier](https://terrier.cyberloutre.fr/)** — the hosted "warren" the
  rabbits phone home to. Adopt yours there, no server to run at home: Violet's
  services with the 2006 voices, and many new ones.
- **Naboot** — a custom firmware for the Nabaztag:tag: **WPA3**, **TLS 1.3**,
  a per-rabbit **adoption key**, **signed over-the-air updates**. Flashed
  once from your phone.
- **[The HACS integration](https://github.com/ClaraVnk/terrier-ha)** — the
  rabbit in **Home Assistant** as devices and entities.

## Which rabbit?

- **Nabaztag:tag (v2, 2006)** — the rabbit this project was built on, tested
  every day on real hardware. Naboot 1.2.1.8, stable.
  Guide: <https://terrier.cyberloutre.fr/naboot> · details: [`docs/NABOOT.md`](docs/NABOOT.md).
- **Nabaztag:tag with a TagTagTag board (a v2 on [Pynab](https://github.com/nabaztag2018/pynab))**
  — beta, on Le Terrier (client 0.1.33, 27 December 2026), as one more Pynab service: the Terrier's client
  (the Karotz's, the same binary on the Pi Zero) talks to Pynab's `nabd` on
  the rabbit and moves nothing itself. Pynab stays the master and keeps
  everything it does alone; with the client stopped or uninstalled the
  rabbit is unchanged. Installed and removed with one command
  (`install-tagtagtag.sh`, in its `tagtagtag-*` release). The test bench:
  Pynab's own `nabd` with its virtual I/O (`firmware-arm/emulator/tagtagtag/`).
  Guide: <https://terrier.cyberloutre.fr/tagtagtag>.
- **Nabaztag v1 (2005)** — beta, on Le Terrier, three ways
  ([the guide](https://terrier.cyberloutre.fr/v1) compares them):
  - **Violet's own firmware**, untouched: point it at the Terrier in its setup
    page, ask for its code by e-mail on the adoption page and hold its head
    down. That page lives on an ad hoc Wi-Fi cell phones and Macs cannot
    join: **a Raspberry Pi with a USB Wi-Fi dongle fills it for you**
    (`firmware-arm/v1-setup/v1-setup.sh find`, then `set --ssid "<network>"`;
    [the tool](firmware-arm/v1-setup/README.md)). Its Wi-Fi knows only WEP or
    open networks: the first real one, adopted on 17 November 2026, joined
    through a phone's hotspot.
  - **Violet's firmware with an ESP32-C3 relay** beside it
    ([v1-relay-0.3.0](https://github.com/ClaraVnk/nabaztag/releases/tag/v1-relay-0.3.0),
    `firmware-arm/v1-relay/`, written by `firmware-arm/v1-c3/c3.sh flash violet`): the C3 joins your WPA2/WPA3
    Wi-Fi, opens an 802.11b cell for the rabbit alone, fills the rabbit's
    setup page itself and lets it reach the Terrier only. Nothing to open,
    nothing to flash in the rabbit; set up from a phone. Proven on Lazare on
    22 December 2026. A box to print in 3D is in `firmware-arm/v1-relay/box/`.
    The board is an ESP32-C3 SuperMini, or Seeed's XIAO ESP32C3, which has an
    EU declaration of conformity (`BOARD=xiao`; not yet run on a real one:
    [which board](firmware-arm/v1-relay/README.md#which-board)).
  - **Reborn: our own firmware** (`firmware-arm/v1-native/`, in C for its
    PIC18), written once with a PICkit over ICSP, and the ESP32-C3 *inside*
    the rabbit on its J3 serial header, in place of the Wi-Fi card
    (`firmware-arm/v1-esp32/`). The rabbit gets what a v2 on
    Naboot has: its own Wi-Fi as it is, adoption by its belly's colours on a
    hybrid key (X25519 + ML-KEM-768), TLS 1.3 to the Terrier, commands at
    once over MQTT, signed updates (Ed25519 + ML-DSA-65) on the owner's
    click, a setup page like Naboot's. **On 22 December 2026 Lazare was
    reborn**: flashed, adopted by its colours, and it moved its ears at
    the Terrier's word, the first v1 driven live. It now runs the published
    [Reborn 3.1](https://github.com/ClaraVnk/nabaztag/releases/tag/v1-reborn-31)
    and [bridge 0.4.0](https://github.com/ClaraVnk/nabaztag/releases/tag/v1-bridge-0.4.0).
    Only the 1.4b board has run it; updating the PIC over the air is proven
    in the emulators, not on a rabbit yet.
    [Quick start](firmware-arm/v1-esp32/README.md) ·
    [what comes next](firmware-arm/v1-native/ROADMAP.md).

  It has no microphone and no RFID reader.
- **Karotz (v3, 2011)** — works, on Le Terrier, two ways:
  - **Terrier OS** (beta, [1.0.3](https://github.com/ClaraVnk/nabaztag/releases/tag/terrier-os-1.0.3)): our build of
    [LapinLibre](https://github.com/sweetlilmre/LapinLibre), written to a USB
    key with Raspberry Pi Imager ([the guide](https://terrier.cyberloutre.fr/karotz);
    `karotz/lapinlibre/`). The Wi-Fi is set in Imager, WPA3 included; the
    Terrier's client is built in; three quick presses on the head open a
    setup network, so a new Wi-Fi needs no USB key.
  - **FreeRabbits OS** with OpenKarotz, and the client installed on it
    (WPA2): the Karotz's original system, brought back by FreeRabbits.

  Since Terrier OS 1.0.0 (27 November 2026) the key writes **Linux 6.1 LTS**
  into the rabbit's flash in place of its 2.6.32 of 2009, read back after
  writing: every driver ported (`karotz/kernel/`), the camera and the clock
  included, each one made to answer on a real Karotz by
  `karotz/kernel/drivers-check.sh` (17 of 17 on Gengar). Terrier OS 1.0.1
  (December 2026) fixes Wi-Fi on access points with management frame
  protection (WPA3/WPA2 transition) and the head button under Linux 6.1;
  1.0.3 installs an update from the rabbit's page at the next start.

  Either way the client adopts it like a v2 (its own key, TLS 1.3), takes the
  same commands, updates itself signed, and sends a Wi-Fi and a diagnostic
  line. Real Karotz are adopted since 16 November 2026
  ([issue #167](https://github.com/ClaraVnk/nabaztag/issues/167)).

Both are supported **only through Le Terrier, and so through the HACS
integration** — not in the Home Assistant add-on. They were built from the
protocols and the code of the projects that ran them, proven in emulation,
then by their first owners; a Karotz (Gengar) and a v1 (Lazare) are now here too. If
you have a v1, the Terrier is the way in, and your feedback is what takes it
out of beta.

Guides: [v1](https://terrier.cyberloutre.fr/v1) ·
[TagTagTag](https://terrier.cyberloutre.fr/tagtagtag) ·
[Karotz](https://terrier.cyberloutre.fr/karotz) ·
[manual](https://terrier.cyberloutre.fr/manuel) ·
[FAQ](https://terrier.cyberloutre.fr/faq).

## Home Assistant

**[The HACS integration](https://github.com/ClaraVnk/terrier-ha)** is the way:
it is in the HACS default repositories (since 24 October 2026), so search for
it in HACS and install it, no custom repository needed. It talks to Le
Terrier or to a warren you run yourself.

This repository is also a Home Assistant add-on repository, whose add-on runs a
warren inside Home Assistant for a stock rabbit, nothing flashed. It still
works, but new work goes to the integration and the Terrier:
[`docs/ADDON.md`](docs/ADDON.md).

## Le Terrier, in pictures

<p align="center">
  <img src="images/terrier-home.webp" alt="Le Terrier's home page on a computer: the cards that present what the warren does" width="520">
</p>
<p align="center">
  <img src="images/terrier-mobile-1.webp" alt="Le Terrier on a phone: the top of the home page" width="200">
  &nbsp;
  <img src="images/terrier-mobile-2.webp" alt="Le Terrier on a phone: the feature cards" width="200">
  &nbsp;
  <img src="images/terrier-mobile-4.webp" alt="Le Terrier on a phone: how it works" width="200">
  <br><sub>Le Terrier on a computer and on a phone. Mobile first, light and dark themes.</sub>
</p>

## Documentation

| | |
|---|---|
| [`docs/FEATURES.md`](docs/FEATURES.md) | everything it does, in detail |
| [`docs/NABOOT.md`](docs/NABOOT.md) | flash Naboot, adopt, troubleshoot |
| [`docs/ROADMAP.md`](docs/ROADMAP.md) | what is done, what comes next |
| [`docs/HISTORY.md`](docs/HISTORY.md) | the dated story of every phase |
| [`docs/RUNBOOK.md`](docs/RUNBOOK.md) | every tool from a shell: build, sign, test, emulate, release |
| [`docs/DIAGNOSTIC.md`](docs/DIAGNOSTIC.md) | reading a rabbit's diagnostic |
| [`docs/REPOSITORY.md`](docs/REPOSITORY.md) | what lives where |
| [`docs/ADDON.md`](docs/ADDON.md) | the Home Assistant add-on (legacy) |
| [`firmware-arm/docs/RECOVERY.md`](firmware-arm/docs/RECOVERY.md) | bringing a rabbit back |

Found a bug, have a v1 or a Karotz to test?
[Open an issue](https://github.com/ClaraVnk/nabaztag/issues).

## Credits

- The Violet documentation, mirrored at nabaztag.ovh — the official
  [API v2](https://nabaztag.ovh/doc/v2/APIV2.pdf), the
  [**Metal** language grammar](https://nabaztag.ovh/doc/v2/DT_metal_03_01_13_grammaire.pdf),
  and the Télécom SudParis report that reverse-engineered the v2 boot + XMPP
  protocol ([part 1](https://nabaztag.ovh/doc/v2/InteractionServeurs.pdf),
  [part 2](https://nabaztag.ovh/doc/v2/InteractionServeurs2.pdf)). The old
  `nabaztag.com/doc` index is gone.
- [OpenJabNab](https://github.com/OpenJabNab/OpenJabNab) — reference PHP/C++ Violet
  reimplementation. Its Violet bootcode sources, from which every runtime here
  is built, are vendored in `firmware-arm/vendor/openjabnab/`, and the stock
  `bootcode.violet` / `bootcode.ojn` in `nabaztag-violet/vendor/openjabnab/`, so
  nothing breaks if that repository disappears.
- [RedoXyde](https://github.com/RedoXyde) (`mtl_linux`, `nabgcc`) and
  [Pixel166](https://github.com/Pixel166) (`nabAsm`/`nabDasm`) — the open Metal
  firmware toolchain that makes Phase 2 possible.
- [LapinLibre](https://github.com/sweetlilmre/LapinLibre) by sweetlilmre — a
  free Karotz firmware built from source, and a replacement for Mindscape's
  platform server; [dirk-thomas/karotz](https://github.com/dirk-thomas/karotz)
  — the Karotz's `Voos-message.proto`. The reference for
  `firmware-arm/emulator/karotz/fros/`.
- [Pynab](https://github.com/nabaztag2018/pynab) and the TagTagTag board by
  the nabaztag2018 team — the free system a TagTagTag runs; its `nabd`
  protocol is what the Terrier's client speaks there, and its Docker image
  is the TagTagTag test bench.

Images: Home Assistant logo © the Home Assistant project. Nabaztag photo by
Catalarem, via [Wikimedia Commons](https://commons.wikimedia.org/wiki/File:Nabaztag1.jpg),
licensed [CC BY-SA 2.5](https://creativecommons.org/licenses/by-sa/2.5).

## License

[Apache License 2.0](LICENSE)
