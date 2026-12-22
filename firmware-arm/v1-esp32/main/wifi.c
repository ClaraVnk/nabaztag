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

struct settings settings;
static volatile bool up, ap_open, ap_wanted;
static int ap_seconds;
static const char *TAG = "wifi";

static void load(void)
{
  nvs_handle_t h;
  size_t n;
  /* TLS unless the owner unticks it: since 0.2.0 (2026-12-21) a bridge
   * set up anew sends the rabbit's polls and sounds in TLS, checked
   * against the IDF's bundle; before, in the clear unless ticked. */
  uint8_t tls = 1;
  esp_read_mac(settings.sn, ESP_MAC_WIFI_STA);
  settings.tls = tls;                   /* a new bridge: nothing in NVS yet */
  if(nvs_open("bridge", NVS_READONLY, &h) != ESP_OK) return;
  n = sizeof(settings.ssid); nvs_get_str(h, "ssid", settings.ssid, &n);
  n = sizeof(settings.pass); nvs_get_str(h, "pass", settings.pass, &n);
  n = sizeof(settings.sn); nvs_get_blob(h, "sn", settings.sn, &n);
  nvs_get_u8(h, "tls", &tls); settings.tls = tls;
  nvs_close(h);
}

void wifi_save(void)
{
  nvs_handle_t h;
  if(nvs_open("bridge", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_str(h, "ssid", settings.ssid);
  nvs_set_str(h, "pass", settings.pass);
  nvs_set_blob(h, "sn", settings.sn, sizeof(settings.sn));
  nvs_set_u8(h, "tls", settings.tls);
  nvs_commit(h);
  nvs_close(h);
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
  (void)arg; (void)data;
  if(base == WIFI_EVENT && id == WIFI_EVENT_STA_START) esp_wifi_connect();
  else if(base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) { up = false; esp_wifi_connect(); }
  else if(base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) { up = true; ESP_LOGI(TAG, "up"); }
}

static void apply(void)
{
  wifi_config_t sta = { 0 }, ap = { 0 };
  bool want_sta = settings.ssid[0] != 0;
  esp_wifi_stop();
  esp_wifi_set_mode(ap_open ? (want_sta ? WIFI_MODE_APSTA : WIFI_MODE_AP) : WIFI_MODE_STA);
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
  load();
  esp_netif_init();
  esp_event_loop_create_default();
  esp_netif_create_default_wifi_sta();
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

/* From the serial task: only a flag, the Wi-Fi is restarted by wifi_tick. */
void wifi_setup(void) { ap_wanted = true; }

/* Once a second, from the main task. */
void wifi_tick(void)
{
  if(ap_wanted) {
    ap_wanted = false; ap_seconds = 0;
    if(!ap_open) { ap_open = true; up = false; apply(); }
  }
  if(ap_open && settings.ssid[0] && ++ap_seconds >= 600) { ap_open = false; up = false; apply(); }
}
