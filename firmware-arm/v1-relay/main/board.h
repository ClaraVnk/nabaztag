/* Which ESP32-C3 board the relay is built for (build.sh: BOARD=supermini,
 * the default, or BOARD=xiao). Both are a bare ESP32-C3 with 4 MB of flash
 * and its own USB (USB-Serial-JTAG); what differs is the light and the
 * antenna, and the antenna is nothing the firmware sets.
 *
 * supermini  the ESP32-C3 SuperMini: a blue LED on GPIO8, lit low; a
 *            ceramic antenna on the board.
 * xiao       Seeed Studio XIAO ESP32C3 (the board with an EU declaration
 *            of conformity, README.md "Which board"). Read on Seeed's
 *            schematic v1.3 (2026-01-15): BOOT0 on GPIO9 with a 10 k
 *            pull-up, as the SuperMini's; the only LED (CHG0) hangs on the
 *            charger's /CHG, nothing the chip drives; the radio goes to a
 *            U.FL connector and nowhere else. So no light of its own: what
 *            the light says is said in words (panel.h), and the same
 *            blinks go to D10 (GPIO10) for whoever solders an LED and its
 *            resistor between the 3V3 and D10 pads, side by side on the
 *            board's edge, lit low as the SuperMini's. D10 and not D8:
 *            GPIO8 is a strapping pin, and on a XIAO it is a pad anything
 *            may hang on; GPIO10 straps nothing.
 */
#ifndef BOARD_H
#define BOARD_H

#if defined(BOARD_XIAO)
#define BOARD_NAME      "xiao"
#define BOARD_HAS_LIGHT 0           /* none on the board; D10 for one's own */
#define BOARD_LED_GPIO  10
#else
#define BOARD_NAME      "supermini"
#define BOARD_HAS_LIGHT 1
#define BOARD_LED_GPIO  8
#endif
#define BOARD_LED_LIT   0           /* lit low on both */
#define BOARD_BOOT_GPIO 9           /* BOOT, to ground when pressed, on both */

#endif
