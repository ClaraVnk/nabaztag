/*
 * settings.c -- what the owner set on the bridge's page (portal.c), kept in
 * NVS: the network and its passphrase, the rabbit's serial number, HTTPS,
 * the rabbit's server, a fixed address, a proxy. Shared by wifi.c and by
 * the proofs' proof_net.c, so that what QEMU proves of the page's saves is
 * the code a real bridge runs.
 */
#include <string.h>
#include "esp_log.h"
#include "esp_netif.h"
#include "nvs.h"
#include "bridge.h"

struct settings settings;

static void str(nvs_handle_t h, const char *k, char *v, size_t n)
{
  size_t l = n;
  if(nvs_get_str(h, k, v, &l) != ESP_OK) v[0] = 0;
}

void settings_load(const uint8_t sn[6], bool tls_default)
{
  nvs_handle_t h;
  size_t n;
  uint8_t tls = tls_default;
  memset(&settings, 0, sizeof(settings));
  memcpy(settings.sn, sn, 6);
  settings.tls = tls;                   /* a new bridge: nothing in NVS yet */
  /* The Terrier unless the owner names another: an empty server left the
   * PIC on its build's own, p.nabaztag.com, gone since 2011, and a new
   * Reborn called it in a loop (Lazare, 2026-12-22). */
  strlcpy(settings.server, DEFAULT_SERVER, sizeof(settings.server));
  if(nvs_open("bridge", NVS_READONLY, &h) != ESP_OK) return;
  str(h, "ssid", settings.ssid, sizeof(settings.ssid));
  str(h, "pass", settings.pass, sizeof(settings.pass));
  n = sizeof(settings.sn); nvs_get_blob(h, "sn", settings.sn, &n);
  nvs_get_u8(h, "tls", &tls); settings.tls = tls;
  str(h, "server", settings.server, sizeof(settings.server));
  if(!settings.server[0]) strlcpy(settings.server, DEFAULT_SERVER, sizeof(settings.server));
  str(h, "ip", settings.ip, sizeof(settings.ip));
  str(h, "mask", settings.mask, sizeof(settings.mask));
  str(h, "gw", settings.gw, sizeof(settings.gw));
  str(h, "dns", settings.dns, sizeof(settings.dns));
  str(h, "proxy", settings.proxy, sizeof(settings.proxy));
  nvs_get_u16(h, "pport", &settings.proxy_port);
  nvs_close(h);
}

void settings_save(void)
{
  nvs_handle_t h;
  if(nvs_open("bridge", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_str(h, "ssid", settings.ssid);
  nvs_set_str(h, "pass", settings.pass);
  nvs_set_blob(h, "sn", settings.sn, sizeof(settings.sn));
  nvs_set_u8(h, "tls", settings.tls);
  nvs_set_str(h, "server", settings.server);
  nvs_set_str(h, "ip", settings.ip);
  nvs_set_str(h, "mask", settings.mask);
  nvs_set_str(h, "gw", settings.gw);
  nvs_set_str(h, "dns", settings.dns);
  nvs_set_str(h, "proxy", settings.proxy);
  nvs_set_u16(h, "pport", settings.proxy_port);
  nvs_commit(h);
  nvs_close(h);
}

bool settings_ip(const char *s)
{
  esp_ip4_addr_t a;
  return esp_netif_str_to_ip4(s, &a) == ESP_OK;
}

/* The fixed address, in place of DHCP's: before the interface starts. The
 * page refuses an address or a mask it cannot read, so what is here parses;
 * anything else leaves DHCP on, never a rabbit with no address at all. */
bool settings_static(struct esp_netif_obj *nif)
{
  esp_netif_ip_info_t ip = { 0 };
  esp_netif_dns_info_t d = { 0 };
  if(!settings.ip[0]) return false;
  if(esp_netif_str_to_ip4(settings.ip, &ip.ip) != ESP_OK || esp_netif_str_to_ip4(settings.mask, &ip.netmask) != ESP_OK) return false;
  if(settings.gw[0]) esp_netif_str_to_ip4(settings.gw, &ip.gw);
  esp_netif_dhcpc_stop(nif);
  if(esp_netif_set_ip_info(nif, &ip) != ESP_OK) { esp_netif_dhcpc_start(nif); return false; }
  /* no DNS given: the gateway, as most houses' routers answer it */
  d.ip.type = ESP_IPADDR_TYPE_V4;
  if(esp_netif_str_to_ip4(settings.dns[0] ? settings.dns : settings.gw, &d.ip.u_addr.ip4) == ESP_OK)
    esp_netif_set_dns_info(nif, ESP_NETIF_DNS_MAIN, &d);
  ESP_LOGI("net", "fixed address %s mask %s gateway %s", settings.ip, settings.mask, settings.gw);
  return true;
}
