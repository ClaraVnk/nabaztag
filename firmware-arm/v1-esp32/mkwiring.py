#!/usr/bin/env python3
"""Draw the four wires from a Nabaztag v1's serial header J3 to its Wi-Fi
bridge, an ESP32-C3 SuperMini, laid out as they are seen on the bench.

    ./mkwiring.py -o wiring.svg
    ./mkwiring.py --lang fr -o wiring.fr.svg     # the Terrier's guide page

The first picture was four straight lines between two lists (2026-12-22).
Clara asked for one like the JTAG station's (2026-12-24): the headers where
they are, J3 upright read from the front (4 at the top down to 1: the
numbering is reversed, Lazare 2026-12-22; drawn flat at first, Clara put
it upright the same day), the board's header as its silkscreen prints it. The
ESP32-C3's pins are those of main/bridge.h (GPIO6 its TX, GPIO7 its RX).

Colours are explicit and the background is opaque, as in ../jtag/mkwiring.py.
"""

from __future__ import annotations

import argparse
from pathlib import Path

# J3 as Violet's schematic numbers it (the FCC filing,
# ../vendor/newbaztag/doc/schematics/schematics-630159.pdf: J3 "UART":
# 1 3.3v, 2 GND, 3 RC7/RX1 through R38, 4 RC6/TX1 through R37).
# pin, the rabbit's name, the board's pin, colour
WIRES = [
    (1, "3V3", "3V3", "#c2410c"),
    (2, "GND", "GND", "#444444"),
    (3, "RX", "6", "#1d4ed8"),
    (4, "TX", "7", "#15803d"),
]

# The ESP32-C3 SuperMini seen from above, USB-C at the top: its two rows as
# the silkscreen prints them, top to bottom.
LEFT = ["5V", "GND", "3V3", "4", "3", "2", "1", "0"]
RIGHT = ["5", "6", "7", "8", "9", "10", "20", "21"]

TEXT = {
    "en": {
        "title": "Nabaztag v1 Reborn: J3 → ESP32-C3 SuperMini",
        "sub": "four Dupont wires; the rabbit powers the board; J2 stays the PICkit's",
        "rabbit": "rabbit, J3 (seen from the front)",
        "rabbit2": "above J2, near the Wi-Fi card's slot",
        "j2": "J2 · PICkit (stays free)",
        "board": "ESP32-C3 SuperMini",
        "board2": "seen from above, USB-C at the top",
        "legend": "the four wires",
        "to": "board",
        "tx": "its TX", "rx": "its RX",
        "bite": "before plugging in",
        "notes": [
            "J3 is numbered backwards seen from the front: 4 at the top, 1 at the bottom.",
            "Check with a meter: pin 2 has continuity to the adapter's negative; pin 1 reads 3.3 V, rabbit on.",
            "The Wi-Fi card out of its slot: it draws on the same 3.3 V.",
            "Never the board's USB and the rabbit's supply together: pull the 3V3 wire to use USB.",
            "Wires 3 and 4 cross names, not paths: the rabbit's RX is the board's TX.",
            "Another ESP32-C3 board: the same names (3V3, GND, 6, 7), wherever its silkscreen puts them.",
        ],
    },
    "fr": {
        "title": "Nabaztag v1 Reborn : J3 → ESP32-C3 SuperMini",
        "sub": "quatre fils Dupont ; le lapin alimente la carte ; J2 reste au PICkit",
        "rabbit": "lapin, J3 (vu de face)",
        "rabbit2": "au-dessus de J2, près du logement de la carte Wi-Fi",
        "j2": "J2 · PICkit (reste libre)",
        "board": "ESP32-C3 SuperMini",
        "board2": "vue de dessus, USB-C en haut",
        "legend": "les quatre fils",
        "to": "carte",
        "tx": "son TX", "rx": "son RX",
        "bite": "avant de brancher",
        "notes": [
            "Vu de face, J3 est numéroté à l'envers : 4 en haut, 1 en bas.",
            "Vérifie au multimètre : la broche 2 est reliée au moins de l'adaptateur ; la 1 donne 3,3 V, lapin allumé.",
            "La carte Wi-Fi sortie de son logement : elle tire sur le même 3,3 V.",
            "Jamais l'USB de la carte et l'alimentation du lapin ensemble : retire le fil 3V3 pour l'USB.",
            "Les fils 3 et 4 croisent les noms, pas les chemins : le RX du lapin va sur le TX de la carte.",
            "Une autre carte ESP32-C3 : les mêmes noms (3V3, GND, 6, 7), où que sa sérigraphie les place.",
        ],
    },
}

BG, INK, MUTED, PCB, LINE = "#fdfdfb", "#161616", "#6b6b6b", "#eef1ec", "#cfcfcf"
W, H = 1040, 730
JX, JY, JP = 250, 170, 30          # J3, upright: pin 4's centre x, y, pitch down to pin 1
BX, BY, BP = 700, 150, 30          # the board: its outline x, y, pin pitch
BW = 190                           # the board's width


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("-o", "--output", type=Path, default=Path("wiring.svg"))
    ap.add_argument("--lang", choices=sorted(TEXT), default="en")
    args = ap.parse_args()
    t = TEXT[args.lang]

    s: list[str] = []
    add = s.append
    add(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}" '
        f'font-family="ui-monospace,SFMono-Regular,Menlo,Consolas,monospace" font-size="13">')
    add(f'<rect width="{W}" height="{H}" fill="{BG}"/>')
    add(f'<text x="{W // 2}" y="36" text-anchor="middle" fill="{INK}" font-size="18" '
        f'font-weight="600">{t["title"]}</text>')
    add(f'<text x="{W // 2}" y="58" text-anchor="middle" fill="{MUTED}">{t["sub"]}</text>')

    # ---- the rabbit's board: J3 upright, 4 at the top, and J2 under it
    add(f'<rect x="50" y="{JY - 84}" width="320" height="{4 * JP + 200}" rx="14" fill="{PCB}" stroke="{LINE}"/>')
    add(f'<text x="66" y="{JY - 58}" fill="{INK}" font-weight="600">{t["rabbit"]}</text>')
    add(f'<text x="66" y="{JY - 42}" fill="{MUTED}" font-size="11">{t["rabbit2"]}</text>')
    add(f'<rect x="{JX - 14}" y="{JY - 14}" width="28" height="{3 * JP + 28}" rx="4" fill="#2b2b2b"/>')
    j3 = {}
    for i, pin in enumerate((4, 3, 2, 1)):
        y = JY + i * JP
        _, name, _, col = WIRES[pin - 1]
        add(f'<rect x="{JX - 8}" y="{y - 8}" width="16" height="16" rx="3" fill="{col}" stroke="#ffffff"/>')
        add(f'<text x="{JX - 70}" y="{y + 4}" text-anchor="end" fill="{MUTED}">{pin}</text>')
        add(f'<text x="{JX - 22}" y="{y + 4}" text-anchor="end" fill="{col}" font-weight="600">{name}</text>')
        j3[pin] = (JX + 8, y)
    # J2, drawn plain: its pins are the PICkit's, nothing of ours goes there
    # five pins, right under J3 (Clara's photo, 2026-12-24)
    jy2 = JY + 3 * JP + 30
    add(f'<rect x="{JX - 14}" y="{jy2}" width="28" height="{4 * 18 + 24}" rx="4" fill="#ffffff" '
        f'stroke="#9a9a9a" stroke-dasharray="4 3"/>')
    for i in range(5):
        add(f'<rect x="{JX - 6}" y="{jy2 + 6 + i * 18}" width="12" height="12" rx="2" fill="#ffffff" stroke="#bbbbbb"/>')
    add(f'<text x="{JX - 22}" y="{jy2 + 52}" text-anchor="end" fill="{MUTED}" font-size="11">{t["j2"]}</text>')

    # ---- the board, its USB-C at the top
    rows = len(LEFT)
    bh = (rows - 1) * BP + 110
    add(f'<rect x="{BX}" y="{BY}" width="{BW}" height="{bh}" rx="12" fill="#1f3b2d" stroke="#14271e"/>')
    add(f'<rect x="{BX + BW // 2 - 28}" y="{BY - 12}" width="56" height="24" rx="8" fill="#b9bcc0" stroke="#8d9094"/>')
    add(f'<text x="{BX + BW // 2}" y="{BY + 4}" text-anchor="middle" fill="#3a3a3a" font-size="10">USB-C</text>')
    add(f'<rect x="{BX + BW // 2 - 26}" y="{BY + 110}" width="52" height="52" rx="4" fill="#2f2f2f"/>')
    add(f'<text x="{BX + BW // 2}" y="{BY + 140}" text-anchor="middle" fill="#bdbdbd" font-size="10">C3</text>')
    add(f'<text x="{BX}" y="{BY + bh + 26}" fill="{INK}" font-weight="600">{t["board"]}</text>')
    add(f'<text x="{BX}" y="{BY + bh + 42}" fill="{MUTED}" font-size="11">{t["board2"]}</text>')
    used = {w[2]: w[3] for w in WIRES}
    board = {}
    for side, names in ((0, LEFT), (1, RIGHT)):
        x = BX + 18 if side == 0 else BX + BW - 18
        for i, name in enumerate(names):
            y = BY + 50 + i * BP
            col = used.get(name)
            add(f'<circle cx="{x}" cy="{y}" r="7" fill="{col or "#d9b85c"}" stroke="{"#ffffff" if col else "#9c7f2c"}"/>')
            tx = x + 14 if side == 0 else x - 14
            add(f'<text x="{tx}" y="{y + 4}" text-anchor="{"start" if side == 0 else "end"}" '
                f'fill="{"#ffffff" if col else "#a9c2b3"}" font-size="11" '
                f'{"font-weight=\"600\"" if col else ""}>{name}</text>')
            board[name] = (x, y, side)

    # ---- the wires. GND and 3V3 straight across to the left row. TX and RX
    # over the board's top and down its right side: TX, the higher on J3,
    # turns up first and stays outside, so no two wires cross.
    for pin, name, to, col in WIRES:
        x1, y1 = j3[pin]
        x2, y2, side = board[to]
        if side == 0:
            d = f"M {x1} {y1} C {x1 + 200} {y1}, {x2 - 200} {y2}, {x2 - 8} {y2}"
        else:
            k = pin - 3                                # TX 1 (outside), RX 0
            up = BX - 90 - 30 * k
            top = BY - 26 - 16 * k
            right = BX + BW + 26 + 16 * k
            d = (f"M {x1} {y1} L {up - 16} {y1} Q {up} {y1}, {up} {y1 - 16} L {up} {top + 16} "
                 f"Q {up} {top}, {up + 16} {top} L {right - 16} {top} Q {right} {top}, {right} {top + 16} "
                 f"L {right} {y2 - 16} Q {right} {y2}, {right - 16} {y2} L {x2 + 8} {y2}")
        add(f'<path d="{d}" fill="none" stroke="{col}" stroke-width="3" stroke-linecap="round" '
            f'stroke-linejoin="round" opacity="0.92"/>')
    for name, (x, y, side) in board.items():          # the used pins on top of their wires
        if name in used:
            add(f'<circle cx="{x}" cy="{y}" r="7" fill="{used[name]}" stroke="#ffffff"/>')

    # ---- the legend, the thing people copy
    ly, lx = JY + 4 * JP + 156, 50
    add(f'<text x="{lx}" y="{ly}" fill="{INK}" font-weight="600">{t["legend"]}</text>')
    for i, (pin, name, to, col) in enumerate(WIRES):
        y = ly + 24 + i * 22
        what = {"6": f' ({t["tx"]})', "7": f' ({t["rx"]})'}.get(to, "")
        board_name = to if not to.isdigit() else f"GPIO{to}"
        add(f'<rect x="{lx}" y="{y - 10}" width="12" height="12" rx="2" fill="{col}"/>')
        add(f'<text x="{lx + 20}" y="{y}" fill="{INK}" font-size="12.5">J3 {pin} {name}'
            f'<tspan fill="{MUTED}">  →  </tspan>{t["to"]} {board_name}'
            f'<tspan fill="{MUTED}">\u00a0{what}</tspan></text>')

    # ---- what bites, on the picture itself
    ny = H - 24 - 19 * len(t["notes"])
    add(f'<text x="50" y="{ny - 12}" fill="{INK}" font-weight="600">{t["bite"]}</text>')
    for i, n in enumerate(t["notes"]):
        add(f'<text x="50" y="{ny + 10 + i * 19}" fill="{MUTED}" font-size="12">• {n}</text>')

    add("</svg>")
    args.output.write_text("\n".join(s) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
