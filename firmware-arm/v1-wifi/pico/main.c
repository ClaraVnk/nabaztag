/**
 * @file main.c
 * @brief The v1 card on a Raspberry Pi Pico 2 W: the Prism card's place in
 *        the slot, WPA2/WPA3 on the air.
 *
 * Core 1 does nothing but the bus: four PIO state machines (bus.pio) push
 * each card cycle, core 1 answers it through ../card/card.c with its
 * interrupts off and its code in SRAM. The PIC samples a read 1.33 us after
 * /IORD falls (measured, ../README.md): the state machine waits for core 1's
 * byte and never drives once the strobe is back up.
 *
 * Core 0: the CYW43439 (station, WPA2/WPA3 personal), the card's service
 * side (commands, seeks, frames), RESET from the slot, and a USB console to
 * give the card the house network: no flashing tool and nothing on the
 * rabbit, a serial terminal on the USB port:
 *
 *   wifi <ssid> <password>   remembered in the last flash sector
 *   status                   link, counters
 *   forget
 *
 * Frames are bridged as they are: the PIC does its own DHCP, ARP and TCP
 * with the CYW43's MAC address as its serial number.
 *
 * Built by build.sh in the SDK container (Containerfile.sdk); not run on
 * hardware yet (2026-12-20).
 */
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/cyw43_arch.h"
#include "hardware/pio.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "cyw43.h"

#include "bus.pio.h"
#include "card.h"

#define PIN_D0     0
#define PIN_A0     8
#define PIN_IORD   16
#define PIN_IOWR   17
#define PIN_OE     18
#define PIN_WE     19
#define PIN_RESET  20

enum { SM_IORD, SM_IOWR, SM_OE, SM_WE };

/* --- the house network, in the last flash sector ------------------------ */

#define CFG_OFFSET (PICO_FLASH_SIZE_BYTES - FLASH_SECTOR_SIZE)
#define CFG_MAGIC  0x56315746u          /* "V1WF" */
struct cfg { uint32_t magic; char ssid[33]; char pass[64]; };
static struct cfg cfg;

static void cfg_load(void)
{
  const struct cfg *f = (const struct cfg *)(XIP_BASE + CFG_OFFSET);
  if(f->magic == CFG_MAGIC) cfg = *f; else memset(&cfg, 0, sizeof(cfg));
  cfg.ssid[32] = 0; cfg.pass[63] = 0;
}

static void cfg_save(void)
{
  static uint8_t page[FLASH_PAGE_SIZE * 2];
  memset(page, 0xFF, sizeof(page));
  memcpy(page, &cfg, sizeof(cfg));
  /* Core 1 runs from SRAM and never reads flash, so only core 0 stops. */
  uint32_t s = save_and_disable_interrupts();
  flash_range_erase(CFG_OFFSET, FLASH_SECTOR_SIZE);
  flash_range_program(CFG_OFFSET, page, sizeof(page));
  restore_interrupts(s);
}

/* --- core 1: the bus ------------------------------------------------------- */

static volatile uint32_t late_reads;

static void __not_in_flash_func(core1_bus)(void)
{
  PIO p = pio0;
  (void)save_and_disable_interrupts();
  for(;;) {
    uint32_t st = p->fstat;
    if(!(st & (1u << (PIO_FSTAT_RXEMPTY_LSB + SM_IORD))))
      p->txf[SM_IORD] = card_io_read((uint8_t)(p->rxf[SM_IORD] & 0x3F));
    if(!(st & (1u << (PIO_FSTAT_RXEMPTY_LSB + SM_IOWR)))) {
      uint32_t w = p->rxf[SM_IOWR];
      card_io_write((uint8_t)((w >> 8) & 0x3F), (uint8_t)w);
    }
    /* attribute memory: the v1 ties A8 and A9 to A7 */
    if(!(st & (1u << (PIO_FSTAT_RXEMPTY_LSB + SM_OE)))) {
      uint32_t a = p->rxf[SM_OE] & 0xFF;
      p->txf[SM_OE] = card_attr_read((uint16_t)(a | ((a & 0x80) ? 0x300 : 0)));
    }
    if(!(st & (1u << (PIO_FSTAT_RXEMPTY_LSB + SM_WE)))) {
      uint32_t w = p->rxf[SM_WE], a = (w >> 8) & 0xFF;
      card_attr_write((uint16_t)(a | ((a & 0x80) ? 0x300 : 0)), (uint8_t)w);
    }
    if(p->irq & 1u) { p->irq = 1u; late_reads++; }
  }
}

static void bus_init(void)
{
  PIO p = pio0;
  uint rd = pio_add_program(p, &v1_read_program);
  uint wr = pio_add_program(p, &v1_write_program);
  for(uint i = PIN_D0; i < PIN_D0 + 8; i++) { pio_gpio_init(p, i); gpio_set_pulls(i, false, false); }
  for(uint i = PIN_A0; i <= PIN_WE; i++) { gpio_init(i); gpio_set_dir(i, GPIO_IN); }
  for(uint i = PIN_IORD; i <= PIN_WE; i++) gpio_pull_up(i);       /* idle high with no PIC */
  gpio_init(PIN_RESET); gpio_set_dir(PIN_RESET, GPIO_IN); gpio_pull_down(PIN_RESET);
  pio_sm_set_consecutive_pindirs(p, SM_IORD, PIN_D0, 8, false);

  static const uint8_t strobe[4] = { PIN_IORD, PIN_IOWR, PIN_OE, PIN_WE };
  for(int sm = 0; sm < 4; sm++) {
    int read = sm == SM_IORD || sm == SM_OE;
    pio_sm_config c = read ? v1_read_program_get_default_config(rd) : v1_write_program_get_default_config(wr);
    sm_config_set_jmp_pin(&c, strobe[sm]);
    sm_config_set_in_pins(&c, read ? PIN_A0 : PIN_D0);
    sm_config_set_in_shift(&c, false, false, 32);
    if(read) {
      sm_config_set_out_pins(&c, PIN_D0, 8);
      sm_config_set_out_shift(&c, true, false, 32);
      sm_config_set_mov_status(&c, STATUS_TX_LESSTHAN, 1);
    }
    sm_config_set_clkdiv(&c, 1.0f);
    pio_sm_init(p, sm, read ? rd : wr, &c);
    pio_sm_set_enabled(p, sm, true);
  }
}

/* --- core 0: the card's platform ------------------------------------------- */

void card_hal_log(const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  vprintf(fmt, ap);
  va_end(ap);
  putchar('\n');
}

/* The interface the PIC's frames go through: the house network (station),
 * or the setup cell the card opens as an access point. */
static int itf = CYW43_ITF_STA, ap_up;
static char ap_ssid[33];

void card_hal_tx(const uint8_t *eth, unsigned len)
{
  cyw43_send_ethernet(&cyw43_state, itf, len, eth, false);
}

static int want_join;
void card_hal_join(const char *ssid, int port_type)
{
  if(port_type == 3) {                  /* the rabbit's setup cell: an open AP of its name */
    snprintf(ap_ssid, sizeof(ap_ssid), "%s", ssid[0] ? ssid : "nabaztag");
    itf = CYW43_ITF_AP;
    cyw43_arch_enable_ap_mode(ap_ssid, NULL, CYW43_AUTH_OPEN);
    ap_up = 1;
    want_join = 0;
    return;
  }
  if(ap_up) { cyw43_arch_disable_ap_mode(); ap_up = 0; }
  itf = CYW43_ITF_STA;
  want_join = 1;
}
void card_hal_leave(void)
{
  want_join = 0;
  if(ap_up) { cyw43_arch_disable_ap_mode(); ap_up = 0; }
  cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
}

/* Frames from the CYW43 arrive in its driver's context: a ring hands them
 * to the main loop, where card_service runs, so the card's buffers have one
 * owner. */
#define RING 24
static uint8_t ring[RING][1600];
static uint16_t ring_len[RING];
static volatile unsigned ring_w, ring_r;

/* With pico_cyw43_arch_none the driver has no lwIP to give frames to: these
 * are its callbacks (cyw43.h). */
void cyw43_cb_process_ethernet(void *cb_data, int itf_in, size_t len, const uint8_t *buf)
{
  (void)cb_data;
  if(itf_in != itf || len > sizeof(ring[0]) || ring_w - ring_r >= RING) return;
  memcpy(ring[ring_w % RING], buf, len);
  ring_len[ring_w % RING] = (uint16_t)len;
  ring_w++;
}
/* cyw43_ll.c names lwIP's pbuf_copy_partial for pbuf sends even built
 * without lwIP; this firmware only sends flat buffers. */
struct pbuf;
uint16_t pbuf_copy_partial(const struct pbuf *p, void *d, uint16_t len, uint16_t off)
{
  (void)p; (void)d; (void)len; (void)off;
  return 0;
}

void cyw43_cb_tcpip_init(cyw43_t *self, int itf) { (void)self; (void)itf; }
void cyw43_cb_tcpip_deinit(cyw43_t *self, int itf) { (void)self; (void)itf; }
void cyw43_cb_tcpip_set_link_up(cyw43_t *self, int itf) { (void)self; (void)itf; }
void cyw43_cb_tcpip_set_link_down(cyw43_t *self, int itf) { (void)self; (void)itf; }

static void console(void)
{
  static char line[128];
  static unsigned n;
  int c = getchar_timeout_us(0);
  if(c < 0) return;
  if(c != '\r' && c != '\n') { if(n < sizeof(line) - 1) line[n++] = (char)c; return; }
  line[n] = 0; n = 0;
  if(!strncmp(line, "wifi ", 5)) {
    char *ssid = line + 5, *pass = strchr(ssid, ' ');
    if(pass) *pass++ = 0; else pass = "";
    memset(&cfg, 0, sizeof(cfg));
    cfg.magic = CFG_MAGIC;
    snprintf(cfg.ssid, sizeof(cfg.ssid), "%.32s", ssid);
    snprintf(cfg.pass, sizeof(cfg.pass), "%.63s", pass);
    cfg_save();
    printf("saved \"%s\"; joining\n", cfg.ssid);
    if(want_join) cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
  } else if(!strcmp(line, "forget")) {
    memset(&cfg, 0, sizeof(cfg));
    cfg_save();
    printf("forgotten\n");
  } else if(!strcmp(line, "status")) {
    printf("network \"%s\", link %d, late reads %lu, card: %lu reads %lu writes %lu commands, %lu out %lu in %lu dropped\n",
           cfg.ssid, cyw43_wifi_link_status(&cyw43_state, CYW43_ITF_STA), (unsigned long)late_reads,
           card_stats.reads, card_stats.writes, card_stats.commands, card_stats.tx, card_stats.rx, card_stats.rx_dropped);
  } else if(line[0]) {
    printf("wifi <ssid> <password> | status | forget\n");
  }
}

int main(void)
{
  uint8_t mac[6];
  /* The bus first: the PIC lowers RESET 283 ms after power-on and writes
   * the COR 113 ms later. Commands wait for core 0 (the PIC polls EVSTAT
   * for as long as it takes: card-proof.sh, boot runs). */
  bus_init();
  card_init((const uint8_t[6]){ 0x02, 0, 0, 0, 0, 0 });
  multicore_launch_core1(core1_bus);

  stdio_init_all();
  cfg_load();
  if(cyw43_arch_init()) { printf("cyw43: init failed\n"); for(;;) tight_loop_contents(); }
  cyw43_arch_enable_sta_mode();
  cyw43_wifi_get_mac(&cyw43_state, CYW43_ITF_STA, mac);
  card_init(mac);                       /* FC01: the rabbit's serial number */
  printf("v1 card: MAC %02x:%02x:%02x:%02x:%02x:%02x, network \"%s\"\n",
         mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], cfg.ssid);

  int joined = 0;
  absolute_time_t retry = get_absolute_time();
  for(;;) {
    cyw43_arch_poll();
    card_reset_pin(gpio_get(PIN_RESET));
    while(ring_r != ring_w) { card_net_rx(ring[ring_r % RING], ring_len[ring_r % RING]); ring_r++; }
    card_service(to_ms_since_boot(get_absolute_time()));
    int link = ap_up || cyw43_wifi_link_status(&cyw43_state, CYW43_ITF_STA) == CYW43_LINK_JOIN;
    if(link != joined) { joined = link; card_net_link(link); printf("wifi: %s\n", link ? "associated" : "not associated"); }
    if(want_join && !link && cfg.ssid[0] && absolute_time_diff_us(retry, get_absolute_time()) > 0) {
      cyw43_arch_wifi_connect_async(cfg.ssid, cfg.pass[0] ? cfg.pass : NULL,
                                    cfg.pass[0] ? CYW43_AUTH_WPA3_WPA2_AES_PSK : CYW43_AUTH_OPEN);
      retry = make_timeout_time_ms(15000);
    }
    console();
  }
}
