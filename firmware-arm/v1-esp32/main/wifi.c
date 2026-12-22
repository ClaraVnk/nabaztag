/*
 * wifi.c -- the bridge's Wi-Fi: a station on the house's network (WPA2 or
 * WPA3), and an access point of its own to be set up from.
 *
 * The access point "Nabaztag-xxxx" is open (the rabbit has no screen to
 * show a password on) and so is kept rare: by itself only while the bridge
 * knows no network at all; once it knows one, only when the rabbit asks
 * for it (the head button held at power-on, the PIC's 'P'), for ten
 * minutes. A network that does not answer is retried for ever, never an
 * excuse to open the door.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "bridge.h"

static volatile bool up, ap_open, ap_wanted, by_button, scanning;
static volatile unsigned drops;
static int ap_seconds;
static esp_netif_t *sta_if;
static const char *TAG = "wifi";

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
  (void)arg; (void)data;
  if(base == WIFI_EVENT && id == WIFI_EVENT_STA_START) { if(settings.ssid[0]) esp_wifi_connect(); }
  else if(base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) { if(up) drops++; up = false; if(!scanning && settings.ssid[0]) esp_wifi_connect(); }
  else if(base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) { up = true; ESP_LOGI(TAG, "up"); }
}

static void apply(void)
{
  wifi_config_t sta = { 0 }, ap = { 0 };
  bool want_sta = settings.ssid[0] != 0;
  esp_wifi_stop();
  /* The station is up beside the access point even with no network to
   * join: in AP mode alone the IDF refuses a scan, and a new bridge's page
   * listed no network at all (Lazare, 2026-12-22: typed by hand). */
  esp_wifi_set_mode(ap_open ? WIFI_MODE_APSTA : WIFI_MODE_STA);
  if(want_sta) {
    strlcpy((char *)sta.sta.ssid, settings.ssid, sizeof(sta.sta.ssid));
    strlcpy((char *)sta.sta.password, settings.pass, sizeof(sta.sta.password));
    /* WPA2 or WPA3, whichever the access point offers; protected
     * management frames when it can; both ways to the SAE element. */
    sta.sta.threshold.authmode = settings.pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    sta.sta.pmf_cfg.capable = true;
    sta.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    esp_wifi_set_config(WIFI_IF_STA, &sta);
  }
  if(ap_open) {
    snprintf((char *)ap.ap.ssid, sizeof(ap.ap.ssid), "Nabaztag-%02x%02x", settings.sn[4], settings.sn[5]);
    ap.ap.authmode = WIFI_AUTH_OPEN;
    ap.ap.max_connection = 2;
    ap.ap.channel = 1;
    esp_wifi_set_config(WIFI_IF_AP, &ap);
  }
  esp_wifi_start();
  /* 8 dBm, not the 20 the IDF starts with: on the relay, the same
   * SuperMini, an iPhone never associated with the set-up cell at 20 (its
   * badly matched antenna garbles its own frames) and did at the first try
   * at 8 (2026-12-22, ../v1-relay). Asked for in 0.25 dBm. */
  esp_wifi_set_max_tx_power(8 * 4);
}

void wifi_start(void)
{
  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  uint8_t mac[6];
  /* TLS unless the owner unticks it: since 0.2.0 (2026-12-21) a bridge
   * set up anew sends the rabbit's polls and sounds in TLS, checked
   * against the IDF's bundle; before, in the clear unless ticked. */
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  settings_load(mac, true);
  esp_netif_init();
  esp_event_loop_create_default();
  sta_if = esp_netif_create_default_wifi_sta();
  settings_static(sta_if);              /* the page's fixed address, if any */
  esp_netif_create_default_wifi_ap();
  esp_wifi_init(&cfg);
  esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
  esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  ap_open = settings.ssid[0] == 0;
  apply();
}

int wifi_state(void) { return up ? WIFI_UP : ap_open ? WIFI_SETUP : WIFI_JOINING; }
bool wifi_setup_open(void) { return ap_open; }

int wifi_rssi(void)
{
  wifi_ap_record_t r;
  return up && esp_wifi_sta_get_ap_info(&r) == ESP_OK ? r.rssi : 0;
}

int wifi_channel(void)
{
  wifi_ap_record_t r;
  return up && esp_wifi_sta_get_ap_info(&r) == ESP_OK ? r.primary : 0;
}

unsigned wifi_drops(void) { return drops; }

void wifi_addr(char out[16])
{
  esp_netif_ip_info_t ip;
  out[0] = 0;
  if(up && esp_netif_get_ip_info(sta_if, &ip) == ESP_OK) esp_ip4addr_ntoa(&ip.ip, out, 16);
}

/* The networks around, for the page's list: one line a name (the scan's
 * records come the strongest first), hidden ones left out. Asked by the
 * page on the access point's side only. A station that is still trying to
 * join refuses a scan: the attempt is dropped for its length, and taken up
 * again after. Not run anywhere but on a real bridge (QEMU has no radio:
 * proof_net.c has a list of its own). */
int wifi_scan(struct wifi_net *out, int max)
{
  static wifi_ap_record_t rec[20];
  uint16_t n = 20;
  int i, j, k = 0;
  scanning = true;
  if(!up) esp_wifi_disconnect();
  if(esp_wifi_scan_start(NULL, true) != ESP_OK || esp_wifi_scan_get_ap_records(&n, rec) != ESP_OK) n = 0;
  scanning = false;
  if(!up && settings.ssid[0]) esp_wifi_connect();
  for(i = 0; i < n && k < max; i++) {
    if(!rec[i].ssid[0]) continue;
    for(j = 0; j < k; j++) if(!strcmp(out[j].ssid, (const char *)rec[i].ssid)) break;
    if(j < k) continue;
    strlcpy(out[k].ssid, (const char *)rec[i].ssid, sizeof(out[k].ssid));
    out[k].rssi = rec[i].rssi;
    switch(rec[i].authmode) {
      case WIFI_AUTH_OPEN: out[k].sec = SEC_OPEN; break;
      case WIFI_AUTH_WEP: out[k].sec = SEC_WEP; break;
      case WIFI_AUTH_WPA_PSK: out[k].sec = SEC_WPA; break;
      case WIFI_AUTH_WPA2_PSK: case WIFI_AUTH_WPA_WPA2_PSK: out[k].sec = SEC_WPA2; break;
      case WIFI_AUTH_WPA2_WPA3_PSK: out[k].sec = SEC_WPA2_WPA3; break;
      case WIFI_AUTH_WPA3_PSK: out[k].sec = SEC_WPA3; break;
      default: out[k].sec = SEC_OTHER; break;
    }
    k++;
  }
  return k;
}

/* From the serial task: only a flag, the Wi-Fi is restarted by wifi_tick. */
void wifi_setup(void) { ap_wanted = true; by_button = true; }
bool wifi_setup_by_button(void) { return by_button && ap_open; }

/* Once a second, from the main task. */
void wifi_tick(void)
{
  if(ap_wanted) {
    ap_wanted = false; ap_seconds = 0;
    if(!ap_open) { ap_open = true; up = false; apply(); }
  }
  if(ap_open && settings.ssid[0] && ++ap_seconds >= 600) { ap_open = false; by_button = false; up = false; apply(); }
}
