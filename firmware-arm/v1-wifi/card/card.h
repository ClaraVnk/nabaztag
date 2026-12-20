/**
 * @file card.h
 * @brief A Prism 2 (HFA384x) card, as Violet's v1 firmware sees it, in C.
 *
 * The logic of a board that sits in the v1's PCMCIA slot instead of its
 * Prism 2.5 card and reaches the network over modern Wi-Fi (WPA2/WPA3),
 * with no change to the PIC's firmware (2.0b or 1.4b). Portable C11: the
 * same file runs in the v1 emulator (../tools/card-proof.sh) and in the
 * RP2350 firmware (../pico).
 *
 * Two sides, two cores (../README.md, "Design"):
 *
 *  - the bus side, card_io_read / card_io_write / card_attr_*: called for
 *    every PCMCIA cycle, on the RP2350's core 1, which does nothing else.
 *    Bounded and short: no loop over buffers, no lock, no call out. A read
 *    must be answered within 1.33 us of /IORD falling (measured: the PIC
 *    samples PORTD 9 instructions after the strobe, Fosc 24 MHz, and the
 *    slot's /WAIT is not wired);
 *  - the service side, card_service: commands, BAP seeks, frames in and
 *    out, the link; on core 0 with the Wi-Fi driver. The PIC waits for it
 *    by itself: it polls EVSTAT for a command's end and OFFSETn's busy bit
 *    for a seek (measured), so this side may take its time.
 *
 * Between them, a few words written by one side and read by the other,
 * with atomic bit operations on EVSTAT (both sides change it).
 */
#ifndef V1_WIFI_CARD_H
#define V1_WIFI_CARD_H

#include <stdint.h>

/* --- the bus side (core 1) ------------------------------------------------ */

/* On the RP2350 these run from SRAM (an XIP cache miss would cost
 * microseconds): the firmware defines CARD_FAST as a section attribute. */
#ifndef CARD_FAST
#define CARD_FAST
#endif

/* A byte at I/O address a (A0-A5; the card decodes 64 bytes). */
CARD_FAST uint8_t card_io_read(uint8_t a);
CARD_FAST void    card_io_write(uint8_t a, uint8_t v);
/* Attribute memory, byte address on the slot (the v1 wires A8/A9 to A7, so
 * its write to bus address E0 is the COR at 0x3E0). */
CARD_FAST uint8_t card_attr_read(uint16_t a);
CARD_FAST void    card_attr_write(uint16_t a, uint8_t v);

/* --- the service side (core 0) -------------------------------------------- */

void card_init(const uint8_t mac[6]);
/* RESET pin of the slot: high holds the card in reset (RF4 on the v1). */
void card_reset_pin(int level);
/* Run pending work: a command, a seek, a frame for the PIC. now_ms is any
 * monotonic millisecond clock. */
void card_service(uint32_t now_ms);

/* The network, from the Wi-Fi driver: an Ethernet II frame for us. */
void card_net_rx(const uint8_t *eth, unsigned len);
/* Associated (1) or not (0) to the house network. */
void card_net_link(int up);

/* --- what the platform gives the card ------------------------------------- */

/* Send an Ethernet II frame (destination, source, type, payload). */
void card_hal_tx(const uint8_t *eth, unsigned len);
/* Called on ENABLE: join the house network (port type 1, BSS: ssid is what
 * the PIC asked for, its configuration page; the card joins the network it
 * was given itself), or open the rabbit's setup cell (port type 3, ad hoc:
 * the head held at power-on, "nabaztagXX"), which the card offers as an
 * open access point of that name so a phone can reach the setup page. */
void card_hal_join(const char *ssid, int port_type);
void card_hal_leave(void);
void card_hal_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Counters, for the proofs and the USB console. */
struct card_stats {
  unsigned long reads, writes, commands, seeks, tx, rx, rx_dropped, info;
  unsigned long seek_busy_reads;     /* OFFSETn read while the seek was pending */
};
extern struct card_stats card_stats;

/* Fault injection for the proofs' controls (card-proof.sh): 0 in use. */
enum { CARD_FAULT_NONE, CARD_FAULT_NO_LINK_RID, CARD_FAULT_BAP_ORDER };
extern int card_fault;

#endif
