/*
 * esp.c -- the Wi-Fi through an ESP32 on the serial header J3, in place of
 * the PCMCIA card (make LINK=esp; DESIGN.md section 11, the bridge's
 * firmware in ../../v1-esp32).
 *
 * J3 is UART1 (RC6 TX, RC7 RX, 100 ohm in series each, 3.3 V and ground
 * beside them on Violet's schematic): two wires for data, two for power.
 * The PIC is the master and the bridge never speaks unasked, because
 * nothing here is interrupt-driven: a byte that came while the PIC was
 * writing a flash page or feeding the OKI would be lost (the receiver
 * holds two). One command, one answer, read at once in a tight loop.
 *
 *   command  01 seq cmd len payload... crc16   (CRC-16/CCITT-FALSE over
 *   answer   02 seq sta len payload... crc16    seq..payload, high first)
 *
 * No answer in 300 ms, or a wrong CRC: the same command again with the
 * same seq, three times; the bridge answers a seq it has already served
 * with the answer it kept, without doing the thing twice (a read is not
 * lost, a write not doubled). The log shares the wire: its text never
 * holds a 01, and the bridge keeps what is outside a frame as the log.
 *
 *   'S'  state: 0 Wi-Fi up, 1 joining, 2 waiting to be set up; payload
 *        the serial number (6: the bridge's MAC, or the one given to it),
 *        its firmware version, the signal, and since version 2 the
 *        Terrier's ring (bit 0: poll now, bit 1: its session is up)
 *        and since version 3 the adoption key: its state (0 none, 1
 *        waiting for its owner, 2 confirmed, 3 refused), then the 15
 *        bits of its colours, shown while it waits (main.c, leds_key)
 *   'O'  open: flags (1: TLS), port (2), the server's name
 *   'W'  write
 *   'R'  read: at most payload[0] bytes; status ESP_OPEN .. ESP_NO_WIFI
 *   'C'  close
 *   'P'  open the set-up access point (the head button held at power-on)
 */
#include "board.h"

#ifdef LINK_ESP

__data uint8_t our_mac[6];
uint8_t esp_status, esp_len;
uint8_t esp_setup_wanted;
static uint8_t seq;

static void put(uint8_t b) { uart_putc((char)b); crc_add(b); }

/* A byte from the bridge, or 0x100 after about 30 ms (300 for the first). */
static uint8_t wait;
static uint16_t get(void)
{
  uint16_t t0 = ticks();
  while(!PIR1bits.RC1IF) {
    timer_poll(); clrwdt();
    oki_pump(1);                /* a sound playing as it arrives: one short step (oki.c) */
    if((uint8_t)(ticks() - t0) > wait) return 0x100;
  }
  wait = 3;
  return RCREG1;
}

uint8_t esp_cmd(uint8_t cmd, uint8_t len)
{
  uint8_t try, i, n;
  uint16_t c;
  for(try = 0; try < 3; try++) {
    if(cmd == 'R') { net_tx[0] = ESP_MAX; len = 1; }
    /* whatever is left of an earlier answer, and an overrun's lock */
    if(RCSTA1bits.OERR) { RCSTA1bits.CREN = 0; RCSTA1bits.CREN = 1; }
    while(PIR1bits.RC1IF) i = RCREG1;
    uart_putc(0x01);
    crc_v = 0xFFFF;
    put(seq); put(cmd); put(len);
    for(i = 0; i < len; i++) put(net_tx[i]);
    c = crc_v;
    uart_putc((char)(c >> 8)); uart_putc((char)c);
    wait = 28;
    do c = get(); while(c != 0x02 && c != 0x100);
    if(c == 0x100) continue;
    crc_v = 0xFFFF;
    c = get(); if(c != seq) continue;
    crc_add((uint8_t)c);
    c = get(); if(c & 0x100) continue;
    esp_status = (uint8_t)c; crc_add(esp_status);
    c = get(); if(c > ESP_MAX) continue;
    n = (uint8_t)c; crc_add(n);
    for(i = 0; i < n; i++) {
      c = get(); if(c & 0x100) break;
      net_tx[i] = (uint8_t)c; crc_add((uint8_t)c);
    }
    if(i < n) continue;
    c = get(); if(c & 0x100) continue;
    crc_add((uint8_t)c);
    c = get(); if(c & 0x100) continue;
    crc_add((uint8_t)c);
    if(crc_v) continue;                   /* a CRC over its own CRC is 0 */
    esp_len = n;
    seq++;
    return 0;
  }
  seq++;
  return 1;
}

/* main.c's calls to the card. The card itself, if it is still in its slot,
 * is held in reset (RF4 high, RST_WLAN on the schematic) with its strobes
 * idle: it draws on the same 3.3 V as the bridge. */
uint8_t prism_init(void)
{
  CARD_IORD = 1; CARD_IOWR = 1; CARD_OE = 1; CARD_WE = 1;
  TRISFbits.TRISF5 = 0; TRISFbits.TRISF6 = 0; TRISFbits.TRISF7 = 0;
  TRISGbits.TRISG4 = 0;
  LATFbits.LATF4 = 1; TRISFbits.TRISF4 = 0;
  esp_setup_wanted = BUTTON_DOWN;
  return 0;
}

uint8_t prism_join(__data const char *ssid) { (void)ssid; return 0; }

/* The network's name and passphrase are the bridge's, set on its own page;
 * the head button held at power-on asks for that page (net.c sends 'P' once
 * the bridge has answered). */
void prism_poll(void) {}

uint8_t prism_link(void) { return net_state() != NET_DOWN; }
void prism_report(uint8_t join_result) { (void)join_result; }

uint8_t ee_get(uint8_t a)
{
  EEADRH = 0; EEADR = a; EECON1 = 0x01;   /* the data EEPROM, RD */
  return EEDATA;
}

void ee_put(uint8_t a, uint8_t v)
{
  EEADRH = 0; EEADR = a; EEDATA = v;
  EECON1 = 0x04;                          /* the data EEPROM, WREN */
  __asm__("movlw 0x55\n\tmovwf _EECON2\n\tmovlw 0xaa\n\tmovwf _EECON2\n\tbsf _EECON1, 1");
  while(EECON1 & 0x02) clrwdt();
  EECON1 = 0;
}
#endif
