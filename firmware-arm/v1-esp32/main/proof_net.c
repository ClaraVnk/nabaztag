/*
 * proof_net.c -- wifi.c's place in the adoption key's proof
 * (../emulator/tools/v1-reborn-kx-proof.sh): Espressif's QEMU has no Wi-Fi
 * for the ESP32-C3, but it has an OpenCores Ethernet, which the IDF drives
 * (CONFIG_ETH_USE_OPENETH). The network comes up on it, DHCP from QEMU's
 * own; everything above (conn.c, kx.c, psk.c, the line) is the rabbit's.
 * Never built into an image for a real bridge.
 */
#include <string.h>
#include "esp_eth.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "bridge.h"

static volatile bool up, by_button;
static esp_netif_t *nif;

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
  (void)arg; (void)base; (void)id; (void)data;
  up = true;
  ESP_LOGI("net", "up");
}

void wifi_start(void)
{
  /* the proof's rabbit: the repository's placeholder serial number */
  static const uint8_t sn[6] = { 0x00, 0x19, 0xdb, 0xde, 0xad, 0xbe };
  esp_netif_config_t ncfg = ESP_NETIF_DEFAULT_ETH();
  eth_mac_config_t mcfg = ETH_MAC_DEFAULT_CONFIG();
  eth_phy_config_t pcfg = ETH_PHY_DEFAULT_CONFIG();
  esp_eth_handle_t eth = NULL;
  esp_eth_mac_t *mac;
  esp_eth_phy_t *phy;
  /* in the clear unless the page says otherwise: the proof's warren has
   * no certificate */
  settings_load(sn, false);
  esp_netif_init();
  esp_event_loop_create_default();
  nif = esp_netif_new(&ncfg);
  pcfg.autonego_timeout_ms = 100;
  mac = esp_eth_mac_new_openeth(&mcfg);
  phy = esp_eth_phy_new_dp83848(&pcfg);
  {
    esp_eth_config_t cfg = ETH_DEFAULT_CONFIG(mac, phy);
    ESP_ERROR_CHECK(esp_eth_driver_install(&cfg, &eth));
  }
  esp_netif_attach(nif, esp_eth_new_netif_glue(eth));
  settings_static(nif);                 /* the page's fixed address, as wifi.c */
  esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_ip, NULL);
  esp_eth_start(eth);
}

int  wifi_state(void) { return up ? WIFI_UP : WIFI_JOINING; }
/* What a real bridge reads off its radio, fixed here so that the proof can
 * look for it in 'S' (v1-reborn-kx-proof.sh, case tel). */
int  wifi_rssi(void) { return -61; }
int  wifi_channel(void) { return 6; }
unsigned wifi_drops(void) { return 2; }
bool wifi_setup_open(void) { return false; }
/* The PIC's 'P': there is no access point to open here, but the page's
 * side that stands for it (portal.c, PROOF_AP_PORT) learns that the head
 * button asked. */
void wifi_setup(void) { by_button = true; }
bool wifi_setup_by_button(void) { return by_button; }
void wifi_tick(void) {}

void wifi_addr(char out[16])
{
  esp_netif_ip_info_t ip;
  out[0] = 0;
  if(up && esp_netif_get_ip_info(nif, &ip) == ESP_OK) esp_ip4addr_ntoa(&ip.ip, out, 16);
}

/* No radio in QEMU: a list of the proof's own, one network of each kind
 * the page must name, and a name the page must escape. */
int wifi_scan(struct wifi_net *out, int max)
{
  static const struct wifi_net heard[] = {
    { "Terrier", -48, SEC_WPA2_WPA3 }, { "Garenne-WPA3", -57, SEC_WPA3 }, { "Clapier", -63, SEC_WPA2 },
    { "<b>&\"Lapin\"", -70, SEC_OPEN }, { "Vieux-WEP", -81, SEC_WEP }, { "Bureau-802.1X", -84, SEC_OTHER },
  };
  int n = (int)(sizeof(heard) / sizeof(heard[0]));
  if(n > max) n = max;
  memcpy(out, heard, (size_t)n * sizeof(heard[0]));
  return n;
}
