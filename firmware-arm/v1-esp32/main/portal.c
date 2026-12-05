/*
 * portal.c -- the bridge's page, and the answers that bring a phone to it.
 *
 * Reading (the Wi-Fi's state, the line's counters, the PIC's log, which
 * the rabbit never had a way to show) is open on both sides. Changing
 * anything (the network, the serial number, the bridge's own firmware) is
 * accepted only from the bridge's own access point, 192.168.4.1: the
 * house's network cannot re-flash the rabbit's Wi-Fi.
 */
#include <ctype.h>
#include <string.h>
#include <sys/param.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "lwip/sockets.h"
#include "bridge.h"

#define AP_IP 0x0104A8C0u               /* 192.168.4.1, as the socket holds it */

static char pic_log[4096];
static unsigned log_head, log_len;

void portal_log(uint8_t c)
{
  if(c != '\n' && (c < 0x20 || c > 0x7E)) return;
  pic_log[log_head] = (char)c;
  log_head = (log_head + 1) % sizeof(pic_log);
  if(log_len < sizeof(pic_log)) log_len++;
}

static bool from_ap(httpd_req_t *req)
{
  struct sockaddr_in6 a;
  socklen_t n = sizeof(a);
  if(getsockname(httpd_req_to_sockfd(req), (struct sockaddr *)&a, &n)) return false;
  if(a.sin6_family == AF_INET) return ((struct sockaddr_in *)&a)->sin_addr.s_addr == AP_IP;
  return a.sin6_addr.un.u32_addr[3] == AP_IP;       /* an IPv4 address in an IPv6 socket */
}

static void html(httpd_req_t *req, const char *s)
{
  for(; *s; s++) {
    if(*s == '<') httpd_resp_sendstr_chunk(req, "&lt;");
    else if(*s == '&') httpd_resp_sendstr_chunk(req, "&amp;");
    else if(*s == '"') httpd_resp_sendstr_chunk(req, "&quot;");
    else { char c[2] = { *s, 0 }; httpd_resp_sendstr_chunk(req, c); }
  }
}

static esp_err_t page(httpd_req_t *req)
{
  static const char *states[] = { "connecté", "connexion en cours", "en attente de réglage" };
  char b[320];
  unsigned i, start = (log_head + sizeof(pic_log) - log_len) % sizeof(pic_log);
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_sendstr_chunk(req, "<!doctype html><meta name=viewport content='width=device-width'><title>Nabaztag</title>"
    "<style>body{font:16px sans-serif;max-width:34em;margin:1em auto;padding:0 1em}input{font:inherit;width:100%;margin:.2em 0 .8em}"
    "pre{background:#eee;color:#111;padding:.5em;overflow:auto}</style><h1>Nabaztag v1, le Wi-Fi</h1>");
  snprintf(b, sizeof(b), "<p>Wi-Fi : %s, %d dBm. Version " BRIDGE_VERSION ".<br>Numéro de série : %02x%02x%02x%02x%02x%02x.<br>"
           "Ligne série : %u trames, %u CRC faux, %u répétées, %u abandonnées.</p>",
           states[wifi_state()], wifi_rssi(), settings.sn[0], settings.sn[1], settings.sn[2], settings.sn[3], settings.sn[4], settings.sn[5],
           pic_link.frames, pic_link.bad_crc, pic_link.repeats, pic_link.aborted);
  httpd_resp_sendstr_chunk(req, b);
  if(from_ap(req)) {
    httpd_resp_sendstr_chunk(req, "<form method=post action=/wifi><h2>Réseau</h2>Nom du réseau<input name=ssid maxlength=32 value=\"");
    html(req, settings.ssid);
    httpd_resp_sendstr_chunk(req, "\">Mot de passe (vide : inchangé)<input name=pass type=password maxlength=64>"
      "Numéro de série du lapin, 12 chiffres hexadécimaux (vide : inchangé)<input name=sn maxlength=12>"
      "<label><input type=checkbox name=tls style='width:auto'");
    httpd_resp_sendstr_chunk(req, settings.tls ? " checked" : "");
    httpd_resp_sendstr_chunk(req, "> Chiffrer les échanges avec le serveur (HTTPS)</label><p><button>Enregistrer et redémarrer</button></form>"
      "<h2>Mise à jour du pont</h2><input type=file id=f><button onclick=\"fetch('/update',{method:'POST',body:f.files[0]})"
      ".then(r=>r.text()).then(t=>alert(t))\">Envoyer</button>");
  } else
    httpd_resp_sendstr_chunk(req, "<p>Pour changer de réseau ou mettre le pont à jour : débrancher le lapin, le rebrancher en tenant "
      "le bouton de sa tête, puis rejoindre le réseau « Nabaztag-xxxx ».</p>");
  httpd_resp_sendstr_chunk(req, "<h2>Journal du lapin</h2><pre>");
  for(i = 0; i < log_len; i++) { char c[2] = { pic_log[(start + i) % sizeof(pic_log)], 0 }; html(req, c); }
  httpd_resp_sendstr_chunk(req, "</pre>");
  return httpd_resp_sendstr_chunk(req, NULL);
}

/* name=value out of a form's body, decoded in place into out. */
static bool field(const char *body, const char *name, char *out, size_t max)
{
  size_t nl = strlen(name), n = 0;
  const char *p = body;
  while(p && *p) {
    if(!strncmp(p, name, nl) && p[nl] == '=') {
      for(p += nl + 1; *p && *p != '&' && n + 1 < max; p++) {
        if(*p == '+') out[n++] = ' ';
        else if(*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
          char h[3] = { p[1], p[2], 0 };
          out[n++] = (char)strtol(h, NULL, 16); p += 2;
        } else out[n++] = *p;
      }
      out[n] = 0;
      return true;
    }
    p = strchr(p, '&');
    if(p) p++;
  }
  out[0] = 0;
  return false;
}

static void restart_soon(void *arg) { (void)arg; vTaskDelay(pdMS_TO_TICKS(1500)); esp_restart(); }

static esp_err_t post_wifi(httpd_req_t *req)
{
  char body[512], v[80];
  int n;
  if(!from_ap(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "depuis le réseau Nabaztag-xxxx seulement");
  n = httpd_req_recv(req, body, sizeof(body) - 1);
  if(n <= 0) return ESP_FAIL;
  body[n] = 0;
  if(field(body, "ssid", v, sizeof(settings.ssid))) strlcpy(settings.ssid, v, sizeof(settings.ssid));
  if(field(body, "pass", v, sizeof(settings.pass)) && v[0]) strlcpy(settings.pass, v, sizeof(settings.pass));
  if(field(body, "sn", v, 13) && strlen(v) == 12) {
    for(int i = 0; i < 6; i++) { char h[3] = { v[2 * i], v[2 * i + 1], 0 }; settings.sn[i] = (uint8_t)strtol(h, NULL, 16); }
  }
  settings.tls = field(body, "tls", v, sizeof(v));
  wifi_save();
  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  httpd_resp_sendstr(req, "Enregistré. Le pont redémarre et rejoint le réseau.");
  xTaskCreate(restart_soon, "restart", 2048, NULL, 5, NULL);
  return ESP_OK;
}

/* The bridge's own firmware, as the raw image in the request's body, into
 * the slot that is not running; the bootloader comes back to this one if
 * the new one does not hold 30 s (main.c). */
static esp_err_t post_update(httpd_req_t *req)
{
  const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
  esp_ota_handle_t h;
  char buf[1024];
  int left = (int)req->content_len, n;
  if(!from_ap(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "depuis le réseau Nabaztag-xxxx seulement");
  if(!part || left <= 0 || esp_ota_begin(part, OTA_SIZE_UNKNOWN, &h) != ESP_OK)
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "pas de place pour l'image");
  while(left > 0) {
    n = httpd_req_recv(req, buf, MIN((size_t)left, sizeof(buf)));
    if(n == HTTPD_SOCK_ERR_TIMEOUT) continue;
    if(n <= 0 || esp_ota_write(h, buf, (size_t)n) != ESP_OK) { esp_ota_abort(h); return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "envoi interrompu"); }
    left -= n;
  }
  /* esp_ota_end checks the image (magic, chip, SHA-256) before it is ever chosen */
  if(esp_ota_end(h) != ESP_OK || esp_ota_set_boot_partition(part) != ESP_OK)
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "ce fichier n'est pas une image du pont");
  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  httpd_resp_sendstr(req, "Image reçue. Le pont redémarre dessus.");
  xTaskCreate(restart_soon, "restart", 2048, NULL, 5, NULL);
  return ESP_OK;
}

/* Anything else a phone asks for when it joins (its "is this the internet"
 * pages): sent to the page, which is what opens the set-up sheet. */
static esp_err_t elsewhere(httpd_req_t *req, httpd_err_code_t err)
{
  (void)err;
  httpd_resp_set_status(req, "302 Found");
  httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
  return httpd_resp_send(req, NULL, 0);
}

/* Every name is the bridge, for whoever asks the access point's DNS. */
static void dns_task(void *arg)
{
  uint8_t q[512];
  struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = htonl(INADDR_ANY) };
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  (void)arg;
  if(s < 0 || bind(s, (struct sockaddr *)&a, sizeof(a))) { vTaskDelete(NULL); return; }
  for(;;) {
    struct sockaddr_in from;
    socklen_t fl = sizeof(from);
    static const uint8_t answer[16] = { 0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 192, 168, 4, 1 };
    int n = recvfrom(s, q, sizeof(q) - sizeof(answer), 0, (struct sockaddr *)&from, &fl), i = 12;
    if(n < 17 || (q[2] & 0x80) || q[5] != 1) continue;          /* a query, one question */
    while(i < n && q[i]) i += q[i] + 1;
    i += 5;                                                     /* the name's end, type, class */
    if(i > n) continue;
    q[2] = 0x81; q[3] = 0x80; q[6] = 0; q[7] = 1; q[8] = q[9] = q[10] = q[11] = 0;
    memcpy(q + i, answer, sizeof(answer));
    sendto(s, q, (size_t)i + sizeof(answer), 0, (struct sockaddr *)&from, fl);
  }
}

void portal_start(void)
{
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  httpd_handle_t srv;
  static const httpd_uri_t get = { .uri = "/", .method = HTTP_GET, .handler = page };
  static const httpd_uri_t wifi = { .uri = "/wifi", .method = HTTP_POST, .handler = post_wifi };
  static const httpd_uri_t update = { .uri = "/update", .method = HTTP_POST, .handler = post_update };
  cfg.stack_size = 8192;
  cfg.lru_purge_enable = true;
  if(httpd_start(&srv, &cfg) != ESP_OK) return;
  httpd_register_uri_handler(srv, &get);
  httpd_register_uri_handler(srv, &wifi);
  httpd_register_uri_handler(srv, &update);
  httpd_register_err_handler(srv, HTTPD_404_NOT_FOUND, elsewhere);
  xTaskCreate(dns_task, "dns", 3072, NULL, 4, NULL);
}
