// The v1 relay's box: an ESP32-C3 SuperMini and, when the relay is fed by
// the rabbit (README.md, "Power"), the 1000 uF capacitor beside it. The
// Terrier's rabbit (the apps' icon, logo.svg) inlaid in the lid: a pocket
// 0.6 mm deep and the insert that fills it, for a second colour (or a
// filament change at the pocket's first layer).
//
//   sh firmware-arm/v1-relay/box/render.sh     STLs in box/out/
//
// Print: base open side up, lid top down, no supports; 0.2 mm layers.
// Measured on nothing yet: check `board`, `usb_*`, `boot_at` and `led_at`
// against the board in hand before printing (calipers), they are the
// SuperMini's published dimensions.

part = "all";          // base | lid | logo | all (the preview, lid lifted)

$fn = 48;
wall = 1.6;
floor_t = 1.4;
lid_t = 1.6;
gap = 0.25;            // print clearance around the board and the lid's lip

board = [22.6, 18.1, 1.0];   // the SuperMini's PCB (USB-C on a short side)
// Header pins soldered pointing down (Clara's board, 2026-12-22): the board
// stands on their tips, so the box needs no row positions; set pins_below to
// 0 for a bare board (it then slides on rails). Measure it: the PCB's
// underside to the pins' tips, the header's plastic included.
pins_below = 8.5;
board_z = pins_below > 0 ? pins_below + 0.2 : 2.0;  // the PCB's underside above the floor
parts_h = 3.4;               // its tallest part on top (the USB-C receptacle)
usb_w = 9.4; usb_h = 3.6;    // the receptacle's opening, a plug's overmould fits
cap_d = 10.5; cap_l = 21;    // the radial 1000 uF / 16 V, lying down
boot_at = [3.6, 4.2];        // BOOT from the USB-C end and the board's near edge
led_at = [11.5, 3.0];        // the blue LED (GPIO8)

inner = [max(board[0], cap_l) + 2 * gap + 1.2,
         board[1] + cap_d + 3 * gap + 1.0 + (pins_below > 0 ? 1.0 : 0),
         // The lid's lip hangs 1.8 mm inside the walls: above the USB-C, not
         // on it (the pins' box first had its lip on the receptacle, 2026-12-22).
         max(cap_d + 0.6, board_z + board[2] + parts_h + 0.8 + 1.8)];
outer = [inner[0] + 2 * wall, inner[1] + 2 * wall, inner[2] + floor_t];
r = 2.2;               // the corners

module rounded(s, rr) {
    linear_extrude(s[2])
        offset(rr) offset(-rr) square([s[0], s[1]]);
}

// The board's place: its near edge on y = 0 inside, its USB end on x = 0.
function bx(x) = wall + gap + x;
function by(y) = wall + gap + y;

module base() {
    difference() {
        rounded(outer, r);
        translate([wall, wall, floor_t]) rounded([inner[0], inner[1], inner[2] + 1], r - wall / 2);
        // The USB-C, centred on the board's end.
        translate([-1, by(board[1] / 2) - usb_w / 2, floor_t + board_z + board[2] - 0.2])
            cube([wall + 2, usb_w, usb_h]);
        // The two Dupont wires to the rabbit's J3 (3.3 V, GND), far end.
        translate([outer[0] - wall - 1, by(board[1] + gap + cap_d / 2) - 2.6, floor_t + 1.2])
            cube([wall + 2, 5.2, 3.2]);
        // A few slots under the board: the C3 runs warm.
        for (i = [0 : 3])
            translate([bx(5 + i * 4), by(4), -1]) cube([1.6, board[1] - 8, floor_t + 2]);
    }
    // A bare board slides on rails; one on its pins stands on their tips,
    // held sideways by the walls and the capacitor's cradle. A stop at the
    // far end so a plug pushed in does not push the board.
    if (pins_below == 0)
        for (y = [by(-gap) - 0.01, by(board[1] - 1.2)])
            translate([bx(1.5), y, floor_t]) cube([board[0] - 1.5, 1.2 + gap, board_z]);
    else
        // The board's side away from the near wall: a fence as high as the
        // pins, the capacitor behind it.
        translate([bx(0), by(board[1]) + gap, floor_t]) cube([board[0], 1.0, board_z]);
    translate([bx(board[0]) + gap, by(0), floor_t]) cube([1.0, board[1], board_z + board[2] + 1.2]);
    // The capacitor's cradle.
    translate([bx(0) + 0.6, by(board[1] + 2 * gap + cap_d / 2), floor_t])
        difference() {
            translate([0, -cap_d / 2 - 0.8, 0]) cube([cap_l, cap_d + 1.6, cap_d / 3]);
            translate([-1, 0, cap_d / 2 + 0.01]) rotate([0, 90, 0]) cylinder(d = cap_d + 0.4, h = cap_l + 2);
        }
}

module logo2d(h) {
    resize([0, h], auto = true) import("logo.svg", center = true);
}

// Upright along the box's length, centred on the lid. The lid prints top
// face down and is turned over to close: the logo is drawn mirrored so it
// reads the right way round once closed.
logo_h = outer[1] * 0.62;
module logo_place() {
    translate([outer[0] / 2, outer[1] / 2, 0]) mirror([0, 1, 0]) children();
}

module lid() {
    difference() {
        union() {
            rounded([outer[0], outer[1], lid_t], r);
            // The lip that holds it, inside the walls.
            translate([wall + gap, wall + gap, lid_t])
                difference() {
                    rounded([inner[0] - 2 * gap, inner[1] - 2 * gap, 1.8], r - wall / 2);
                    translate([1.2, 1.2, -1]) rounded([inner[0] - 2 * gap - 2.4, inner[1] - 2 * gap - 2.4, 4], 1);
                }
        }
        // The logo's pocket, in the top face (z = 0, printed face down).
        translate([0, 0, -0.01]) logo_place() linear_extrude(0.61) logo2d(logo_h);
        // BOOT through the lid: a paper clip, held 3 s forgets the rabbit.
        translate([bx(boot_at[0]), by(boot_at[1]), -1]) cylinder(d = 1.8, h = lid_t + 4);
        // The LED seen through a 0.4 mm skin.
        translate([bx(led_at[0]), by(led_at[1]), 0.4]) cylinder(d = 3, h = lid_t + 4);
    }
}

module logo_insert() {
    logo_place() linear_extrude(0.6) offset(-0.08) logo2d(logo_h);
}

if (part == "base") base();
else if (part == "lid") lid();
else if (part == "logo") logo_insert();
else {
    color("#3a2b5e") base();
    // The lid as it closes, lifted 8 mm, its top up.
    color("#7b3ae8") translate([0, outer[1], outer[2] + lid_t + 8]) rotate([180, 0, 0]) lid();
    color("white") translate([0, outer[1], outer[2] + lid_t + 8]) rotate([180, 0, 0]) logo_insert();
}

echo(str("box ", outer[0], " x ", outer[1], " x ", outer[2] + lid_t, " mm"));
