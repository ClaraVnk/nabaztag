#!/usr/bin/env python3
"""Draw the four wires from a Nabaztag v1's serial header J3 to its Wi-Fi
bridge, an ESP32-C3 board.

    ./mkwiring.py -o wiring.svg

Made from ../v1-serial/mkwiring.py: same header, other table. The ESP32's
pins are named as its board's silkscreen names them (3V3, GND, GPIO numbers,
main/bridge.h), not by position: the boards differ.
"""

from __future__ import annotations

import argparse
from pathlib import Path

# J3 as Violet's schematic numbers it (the FCC filing,
# ../vendor/newbaztag/doc/schematics/schematics-630159.pdf: J3 "UART":
# 1 3.3v, 2 GND, 3 RC7/RX1 through R38, 4 RC6/TX1 through R37).
WIRES = [
    (1, "3V3", "3V3", "#c2410c"),
    (2, "GND", "GND", "#444444"),
    (3, "RX", "GPIO6 (TX)", "#1d4ed8"),
    (4, "TX", "GPIO7 (RX)", "#15803d"),
]

BG, INK, MUTED = "#fdfdfb", "#161616", "#6b6b6b"
W, H = 900, 470
RX, RY, EX, PAD = 190, 130, 640, 34


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("-o", "--output", type=Path, default=Path("wiring.svg"))
    args = ap.parse_args()

    s: list[str] = []
    add = s.append
    add(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}" '
        f'font-family="ui-monospace,SFMono-Regular,Menlo,Consolas,monospace" font-size="13">')
    add(f'<rect width="{W}" height="{H}" fill="{BG}"/>')
    add(f'<text x="{W // 2}" y="34" text-anchor="middle" fill="{INK}" font-size="17" font-weight="600">'
        f'Nabaztag v1, J3 → ESP32-C3 (the Wi-Fi bridge)</text>')
    add(f'<text x="{W // 2}" y="54" text-anchor="middle" fill="{MUTED}">'
        f'four wires; the rabbit powers the bridge; J2 (the PICkit) stays free</text>')
    add(f'<text x="{RX - 130}" y="{RY - 30}" fill="{INK}" font-weight="600">rabbit, J3 (4 pins, above J2)</text>')
    add(f'<text x="{EX - 10}" y="{RY - 30}" fill="{INK}" font-weight="600">ESP32-C3 board</text>')
    add(f'<text x="{EX - 10}" y="{RY - 14}" fill="{MUTED}" font-size="11">pins by their silkscreen names</text>')
    for i, (pin, name, esp, col) in enumerate(WIRES):
        y = RY + i * PAD
        add(f'<rect x="{RX}" y="{y}" width="16" height="16" rx="3" fill="{col}" stroke="{col}"/>')
        add(f'<text x="{RX - 60}" y="{y + 12}" text-anchor="end" fill="{MUTED}">{pin}</text>')
        add(f'<text x="{RX - 10}" y="{y + 12}" text-anchor="end" fill="{INK}" font-weight="600">{name}</text>')
        add(f'<rect x="{EX}" y="{y}" width="16" height="16" rx="3" fill="{col}" stroke="{col}"/>')
        add(f'<text x="{EX + 26}" y="{y + 12}" fill="{INK}" font-weight="600">{esp}</text>')
        add(f'<path d="M {RX + 18} {y + 8} L {EX - 2} {y + 8}" fill="none" stroke="{col}" stroke-width="2.2" stroke-linecap="round"/>')
    # the capacitor, across the bridge's supply
    cx, cy = EX - 90, RY + 8
    add(f'<path d="M {cx} {cy} L {cx} {cy + 10} M {cx - 9} {cy + 10} L {cx + 9} {cy + 10} M {cx - 9} {cy + 22} L {cx + 9} {cy + 22} '
        f'M {cx} {cy + 22} L {cx} {cy + PAD}" fill="none" stroke="{INK}" stroke-width="1.6"/>')
    add(f'<text x="{cx - 14}" y="{cy + 14}" text-anchor="end" fill="{MUTED}" font-size="11">+</text>')
    add(f'<text x="{cx + 14}" y="{cy + 20}" fill="{MUTED}" font-size="11">470 µF</text>')
    y = RY + 4 * PAD + 40
    add(f'<text x="40" y="{y}" fill="{INK}" font-weight="600">before plugging in</text>')
    for i, line in enumerate((
        "Find pin 2 with a meter: continuity to the 8 V adapter's negative contact. Then pin 1: 3.3 V against it, rabbit on.",
        "The PCMCIA card out of its slot: it draws on the same 3.3 V as the bridge.",
        "The 470 µF capacitor at the bridge, + on 3V3: the Wi-Fi's bursts are short and the wires thin.",
        "Never the bridge's USB and the rabbit's supply together through the 3V3 wire: pull that wire to use USB.",
        "The rabbit's RX is the bridge's TX, and the other way round: wires 3 and 4 cross names, not paths.",
    )):
        add(f'<text x="40" y="{y + 20 + i * 17}" fill="{MUTED}" font-size="11">• {line}</text>')
    add("</svg>")
    args.output.write_text("\n".join(s) + "\n")
    print(f"{args.output}: {len(s)} elements")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
