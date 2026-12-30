// The v1 relay's box: an ESP32-C3 SuperMini with no header pins, fed by a
// USB charger (Clara, 2026-12-22: the relay is powered by USB; a board with
// its pins soldered is for the reborn mode, inside the rabbit on J3, and
// needs no box). The
// Terrier's rabbit (the apps' icon, logo.svg) inlaid in the lid: a pocket
// 0.6 mm deep and the insert that fills it, for a second colour (or a
// filament change at the pocket's first layer).
//
//   sh firmware-arm/v1-relay/box/render.sh     STLs in box/out/
//
// Print: base open side up, lid top down, no supports; 0.2 mm layers.
// Measured on nothing yet: check `pcb`, `usb_*`, `boot_at` and `led_at`
// against the board in hand before printing (calipers), they are the
// SuperMini's published dimensions.
//
// board = "xiao": the same box for Seeed's XIAO ESP32C3 (../README.md,
// "Which board"). Its places are read in Seeed's own KiCad board (v1.3,
// 2026-01-15, linked from its wiki): 20.955 x 17.78 mm, the USB-C centred
// on one short side, and at the other end BOOT, the U.FL antenna socket
// and RESET in a row. No LED to show. Not in that file: the PCB's
// thickness (1.2 taken, the USB-C's opening is 0.6 mm taller for it) and
// the antenna in the bag, taken as the one Seeed sells for it (40 x 20 mm
// flexible, sticky back, 80 mm of cable): measure both.
// The XIAO has no antenna of its own, so the box gives it a place:
//   antenna = "inside"  a bay past the board's far end, the antenna stuck
//                       under the lid there (corner marks show where),
//                       clear of the board's copper; its cable coils in
//                       the bay. Nothing hangs out.
//   antenna = "slot"    a short box; the cable leaves by a notch in the
//                       far wall, the antenna is stuck outside.
//
//   BOARD=xiao sh firmware-arm/v1-relay/box/render.sh
//   BOARD=xiao ANTENNA=slot sh firmware-arm/v1-relay/box/render.sh

part = "all";          // base | lid | logo | all (the preview, lid lifted)
board = "supermini";   // supermini | xiao
antenna = "inside";    // the XIAO's: inside | slot

$fn = 48;
wall = 1.6;
floor_t = 1.4;
lid_t = 1.6;
gap = 0.25;            // print clearance around the board and the lid's lip

xiao = board == "xiao";
assert(xiao || board == "supermini", "board: supermini or xiao");
assert(antenna == "inside" || antenna == "slot", "antenna: inside or slot");

// The PCB (USB-C on a short side): the SuperMini's, or the XIAO's.
pcb = xiao ? [21.0, 17.8, 1.2] : [22.6, 18.1, 1.0];
board_z = 2.0;               // the PCB's underside above the floor (solder)
parts_h = 3.4;               // its tallest part on top (the USB-C receptacle)
usb_w = 9.4;                 // the receptacle's opening, a plug's overmould fits
usb_h = xiao ? 4.2 : 3.6;
// BOOT from the USB-C end and the board's near edge (the XIAO's: its D0
// to D6 side).
boot_at = xiao ? [19.43, 4.44] : [3.6, 4.2];
led_at = [11.5, 3.0];        // the SuperMini's blue LED (GPIO8); the XIAO has none
ufl_at = [19.56, 8.89];      // the XIAO's antenna socket
ant = [40, 20];              // its antenna, flat
cable_d = 1.13;

// Past the board's far end: nothing for a SuperMini; for a XIAO the
// antenna's bay, or just the room its cable needs to turn into the notch.
ant_in = xiao && antenna == "inside";
bay = !xiao ? 0 : ant_in ? ant[0] + 3.5 : 4;
// A box wider than the board (the antenna's): the board in the middle.
y_off = ant_in ? max(0, (ant[1] + 3.5 - pcb[1] - 2 * gap) / 2) : 0;

inner = [pcb[0] + 2 * gap + 1.2 + bay,
         pcb[1] + 2 * gap + 2 * y_off,
         // The lid's lip hangs 1.8 mm inside the walls: above the USB-C, not
         // on it (the pins' box first had its lip on the receptacle, 2026-12-22).
         board_z + pcb[2] + parts_h + 0.8 + 1.8];
outer = [inner[0] + 2 * wall, inner[1] + 2 * wall, inner[2] + floor_t];
r = 2.2;               // the corners

module rounded(s, rr) {
    linear_extrude(s[2])
        offset(rr) offset(-rr) square([s[0], s[1]]);
}

// The board's place: its near edge on y = 0 inside, its USB end on x = 0.
function bx(x) = wall + gap + x;
function by(y) = wall + y_off + gap + y;
// The same place in the lid, which is drawn top face down and turned over
// to close: its y runs the other way. The XIAO's BOOT is placed with it.
// The SuperMini's holes are left where they were drawn (by, not ly): if
// its lid's hole falls on RESET's side, this is why -- to check on a board.
function ly(y) = outer[1] - by(y);

module base() {
    difference() {
        rounded(outer, r);
        translate([wall, wall, floor_t]) rounded([inner[0], inner[1], inner[2] + 1], r - wall / 2);
        // The USB-C, centred on the board's end.
        translate([-1, by(pcb[1] / 2) - usb_w / 2, floor_t + board_z + pcb[2] - 0.2])
            cube([wall + 2, usb_w, usb_h]);
        // A few slots under the board: the C3 runs warm.
        for (i = [0 : 3])
            translate([bx(5 + i * 4), by(4), -1]) cube([1.6, pcb[1] - 8, floor_t + 2]);
        // The antenna's cable out, laid in from above before the lid
        // closes (its plug does not go through a hole): a notch in the far
        // wall, from just over the board to the top.
        if (xiao && !ant_in)
            translate([outer[0] - wall - 1, by(ufl_at[1]) - (cable_d + 0.5) / 2, floor_t + board_z + pcb[2] + 0.6])
                cube([wall + 2, cable_d + 0.5, inner[2]]);
    }
    // Rails the PCB slides on, and a stop at the far end so a plug pushed
    // in does not push the board.
    for (y = [by(-gap) - 0.01, by(pcb[1] - 1.2)])
        translate([bx(1.5), y, floor_t]) cube([pcb[0] - 1.5, 1.2 + gap, board_z]);
    if (!xiao)
        translate([bx(pcb[0]) + gap, by(0), floor_t]) cube([1.0, pcb[1], board_z + pcb[2] + 1.2]);
    else {
        // The XIAO's stop is two posts at the corners: between them its
        // antenna cable leaves the socket towards the bay.
        for (y = [by(0), by(pcb[1] - 3)])
            translate([bx(pcb[0]) + gap, y, floor_t]) cube([1.0, 3, board_z + pcb[2] + 1.2]);
        // In a box wider than the board, shoulders from the walls keep it
        // in the middle.
        if (y_off > 0)
            for (y = [wall - 0.01, by(pcb[1]) + gap])
                translate([bx(1.5), y, floor_t]) cube([pcb[0] - 1.5, y_off, board_z + pcb[2]]);
    }
}

module logo2d(h) {
    resize([0, h], auto = true) import("logo.svg", center = true);
}

// Upright along the box's length, centred on the lid. The lid prints top
// face down and is turned over to close: the logo is drawn mirrored so it
// reads the right way round once closed.
logo_h = outer[1] * 0.62;
// Centred, but on the XIAO's short box moved clear of the BOOT hole, which
// is at the far end there.
logo_x = xiao && !ant_in ? outer[0] / 2 - 4 : outer[0] / 2;
module logo_place() {
    translate([logo_x, outer[1] / 2, 0]) mirror([0, 1, 0]) children();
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
            // Where the antenna is stuck, under the lid past the board:
            // four corner marks, 0.3 mm proud.
            if (ant_in)
                for (cx = [0, 1], cy = [0, 1])
                    translate([bx(pcb[0]) + 3 + cx * ant[0], wall + inner[1] / 2 + (cy - 0.5) * ant[1], lid_t])
                        mirror([cx, 0, 0]) mirror([0, cy, 0]) translate([-0.6, -0.6, 0])
                            difference() { cube([3, 3, 0.3]); translate([0.6, 0.6, -1]) cube([3, 3, 2]); }
        }
        // The logo's pocket, in the top face (z = 0, printed face down).
        translate([0, 0, -0.01]) logo_place() linear_extrude(0.61) logo2d(logo_h);
        // BOOT through the lid: a paper clip, held 3 s forgets the rabbit.
        translate([bx(boot_at[0]), xiao ? ly(boot_at[1]) : by(boot_at[1]), -1]) cylinder(d = 1.8, h = lid_t + 4);
        // The LED seen through a 0.4 mm skin (the XIAO has none).
        if (!xiao)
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
