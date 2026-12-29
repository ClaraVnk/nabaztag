#!/usr/bin/env python3
"""Draw the five wires from a Nabaztag v1's programming header J2 to a
PICkit 3, as they are seen on the bench.

    ./mkwiring.py -o wiring.svg
    ./mkwiring.py --lang fr -o wiring.fr.svg     # the Terrier's guide page

Violet's schematic (the FCC filing,
../vendor/newbaztag/doc/schematics/schematics-630159.pdf) gives J2 as MCLR,
3.3v, GND, RB7 (PGD), RB6 (PGC): the order of a PICkit's own pins 1 to 5,
so the wires go straight across and the PICkit's pin 6 stays free.

Drawn upright as it stands in the rabbit, read from the front (Clara,
2026-12-24, three corrections in a row: « le fil noir est sur la broche la
plus proche de J3 », « la broche libre est entre J3 et J2 »): the PICkit
on a six-wire lead, its pin 6 (the lead's black wire) free between J3 and
J2, so J2's pin 5 (PGC) at the top and pin 1 (MCLR) at the bottom. The
colours are those of that lead (her photo, top to bottom: black, white,
grey, purple, blue, green).
J3, the bridge's, is the header right above (../v1-esp32/mkwiring.py).
Plugged this way the PICkit lies face down on the desk (Clara, same day).
"""

from __future__ import annotations

import argparse
from pathlib import Path

# J2 as Violet's schematic numbers it (the PICkit pin is the same number),
# colour: the wire Lazare's six-wire lead has on that pin.
J2 = [
    (1, "MCLR", "#15803d"),   # green
    (2, "3V3", "#1d4ed8"),    # blue
    (3, "GND", "#7c3aed"),    # purple
    (4, "PGD", "#9ca3af"),    # grey
    (5, "PGC", "#e5e7eb"),    # white
]
PIN6 = "#161616"              # black, its socket free between J3 and J2
PICKIT = {1: "MCLR/VPP", 2: "VDD", 3: "VSS (GND)", 4: "ICSPDAT", 5: "ICSPCLK", 6: "LVP"}

TEXT = {
    "en": {
        "title": "Nabaztag v1: J2 → PICkit 3 (ICSP)",
        "sub": "five wires straight across; the rabbit on its own adapter, the PICkit does not power it",
        "rabbit": "rabbit, J2 (seen from the front)",
        "rabbit2": "right under J3, the bridge's",
        "j3": "J3 · the bridge's",
        "pickit": "PICkit 3",
        "pickit2": "pin 1 at the ▶ arrow",
        "free": "free, between J3 and J2",
        "legend": "the five wires",
        "bite": "before plugging in",
        "notes": [
            "On a six-wire lead: the black wire, the PICkit's pin 6, stays free between J3 and J2.",
            "So the PICkit lies face down on the desk: that is right.",
            "So J2's top pin, the nearest to J3, takes the white wire (pin 5, PGC); green (MCLR) at the bottom.",
            "Check with a meter: GND (pin 3, the middle) has continuity to the adapter's negative.",
            "MPLAB X 6.20 (6.30 no longer knows the PICkit 3); \"Power target circuit from tool\" off.",
            "firmware-arm/v1-icsp/reborn.sh keeps a copy of what the rabbit ran before it writes anything.",
        ],
    },
    "fr": {
        "title": "Nabaztag v1 : J2 → PICkit 3 (ICSP)",
        "sub": "cinq fils tout droit ; le lapin sur son adaptateur, le PICkit ne l'alimente pas",
        "rabbit": "lapin, J2 (vu de face)",
        "rabbit2": "juste sous J3, celui du pont",
        "j3": "J3 · celui du pont",
        "pickit": "PICkit 3",
        "pickit2": "broche 1 à la flèche ▶",
        "free": "libre, entre J3 et J2",
        "legend": "les cinq fils",
        "bite": "avant de brancher",
        "notes": [
            "Avec une nappe de six fils : le fil noir, broche 6 du PICkit, reste libre entre J3 et J2.",
            "Le PICkit se retrouve donc face contre le bureau : c'est normal.",
            "La broche du haut de J2, la plus proche de J3, prend donc le fil blanc (5, PGC) ; le vert (MCLR) en bas.",
            "Vérifie au multimètre : GND (broche 3, au milieu) est reliée au moins de l'adaptateur.",
            "MPLAB X 6.20 (la 6.30 ne connaît plus le PICkit 3) ; « Power target circuit from tool » coupé.",
            "firmware-arm/v1-icsp/reborn.sh garde une copie de ce que le lapin faisait tourner avant d'écrire.",
        ],
    },
}

BG, INK, MUTED, PCB, LINE = "#fdfdfb", "#161616", "#6b6b6b", "#eef1ec", "#cfcfcf"
W, H = 1040, 665
JX, JY, P = 250, 250, 30           # J2: pin 5's centre (the top), pitch down to pin 1
KX = 700                           # the PICkit's header x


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

    # ---- the rabbit's board: J3 drawn plain above, J2 upright, 5 at the top
    bottom = JY + 4 * P + 30
    add(f'<rect x="50" y="90" width="320" height="{bottom - 90}" rx="14" fill="{PCB}" stroke="{LINE}"/>')
    add(f'<text x="66" y="116" fill="{INK}" font-weight="600">{t["rabbit"]}</text>')
    add(f'<text x="66" y="132" fill="{MUTED}" font-size="11">{t["rabbit2"]}</text>')
    add(f'<rect x="{JX - 14}" y="148" width="28" height="36" rx="4" fill="#ffffff" stroke="#9a9a9a" '
        f'stroke-dasharray="4 3"/>')
    add(f'<text x="{JX - 22}" y="170" text-anchor="end" fill="{MUTED}" font-size="11">{t["j3"]}</text>')
    # where the PICkit's free pin 6 hangs: between J3 and J2, nothing under it
    add(f'<rect x="{JX - 8}" y="{JY - P - 8}" width="16" height="16" rx="3" fill="none" stroke="#9a9a9a" '
        f'stroke-dasharray="3 3"/>')
    add(f'<text x="{JX - 22}" y="{JY - P + 4}" text-anchor="end" fill="{MUTED}" font-size="11">6 · {t["free"]}</text>')
    add(f'<rect x="{JX - 14}" y="{JY - 14}" width="28" height="{4 * P + 28}" rx="4" fill="#2b2b2b"/>')
    j2 = {}
    for pin, name, col in J2:
        y = JY + (5 - pin) * P
        add(f'<rect x="{JX - 8}" y="{y - 8}" width="16" height="16" rx="3" fill="{col}" stroke="#555555"/>')
        add(f'<text x="{JX - 80}" y="{y + 4}" text-anchor="end" fill="{MUTED}">{pin}</text>')
        add(f'<text x="{JX - 22}" y="{y + 4}" text-anchor="end" fill="{INK}" font-weight="600">{name}</text>')
        j2[pin] = (JX + 8, y)

    # ---- the PICkit's header, upright too: pin 6 free at the top, toward J3
    add(f'<text x="{KX - 22}" y="116" fill="{INK}" font-weight="600">{t["pickit"]}</text>')
    add(f'<text x="{KX - 22}" y="132" fill="{MUTED}" font-size="11">{t["pickit2"]}</text>')
    add(f'<rect x="{KX - 22}" y="{JY - P - 20}" width="44" height="{5 * P + 40}" rx="8" fill="#b91c1c"/>')
    kp = {}
    for pin in range(1, 7):
        y = JY + (5 - pin) * P
        col = next((c for p, _, c in J2 if p == pin), None)
        add(f'<rect x="{KX - 8}" y="{y - 8}" width="16" height="16" rx="3" fill="{col or PIN6}" '
            f'stroke="#555555"/>')
        label = f'{pin} · {PICKIT[pin]}' + ("" if col else f'  ({t["free"]})')
        weight = 'font-weight="600"' if col else ""
        add(f'<text x="{KX + 34}" y="{y + 4}" fill="{INK if col else MUTED}" {weight}>{label}</text>')
        if pin == 1:
            add(f'<text x="{KX + 10}" y="{y + 5}" fill="#ffffff" font-size="12">▶</text>')
        kp[pin] = (KX - 8, y)

    # each wire drawn on a dark edge: the white and the grey would vanish
    for pin, name, col in J2:
        x1, y1 = j2[pin]
        x2, y2 = kp[pin]
        add(f'<path d="M {x1} {y1} L {x2} {y2}" fill="none" stroke="#555555" stroke-width="5.5" stroke-linecap="round"/>')
        add(f'<path d="M {x1} {y1} L {x2} {y2}" fill="none" stroke="{col}" stroke-width="3.5" stroke-linecap="round"/>')
    # the black wire, pin 6, ends in a socket on nothing, between J3 and J2
    x2, y2 = kp[6]
    add(f'<path d="M {x2} {y2} L {JX + 40} {y2}" fill="none" stroke="{PIN6}" stroke-width="3.5" stroke-linecap="round"/>')
    add(f'<rect x="{JX + 22}" y="{y2 - 9}" width="18" height="18" rx="2" fill="{PIN6}"/>')

    # ---- the legend and what bites, side by side
    ly = bottom + 40
    add(f'<text x="50" y="{ly}" fill="{INK}" font-weight="600">{t["legend"]}</text>')
    for i, (pin, name, col) in enumerate(J2):
        y = ly + 22 + i * 20
        add(f'<rect x="50" y="{y - 10}" width="12" height="12" rx="2" fill="{col}" stroke="#555555"/>')
        add(f'<text x="70" y="{y}" fill="{INK}" font-size="12.5">J2 {pin} {name}'
            f'<tspan fill="{MUTED}">  →  </tspan>PICkit {pin}'
            f'<tspan fill="{MUTED}"> {PICKIT[pin]}</tspan></text>')
    ny = ly + 22
    add(f'<text x="420" y="{ly}" fill="{INK}" font-weight="600">{t["bite"]}</text>')
    for n in t["notes"]:
        line, lines = "", []
        for w in n.split():                          # wrapped: the right column is narrow
            if len(line) + len(w) + 1 > 76:
                lines.append(line)
                line = w
            else:
                line = f"{line} {w}".strip()
        lines.append(line)
        for k, part in enumerate(lines):
            add(f'<text x="420" y="{ny}" fill="{MUTED}" font-size="11.5">{"• " if k == 0 else "  "}{part}</text>')
            ny += 17
        ny += 3

    add("</svg>")
    args.output.write_text("\n".join(s) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
