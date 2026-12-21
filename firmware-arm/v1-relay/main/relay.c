/* A Nabaztag v1's Wi-Fi relay on an ESP32-C3 (README.md).
 *
 * The rabbit's Prism card knows open and WEP networks only; the house is
 * WPA2/WPA3. The relay is a station of the house network and an access
 * point of its own for the rabbit, with NAT between the two -- and the
 * guard (guard.c) on everything that comes from the rabbit's side: one
 * station, bound once; the Terrier's name and ports only; no LAN. ESP-IDF's
 * soft-AP has no WEP (esp_wifi_types_generic.h: "Do not support AUTH_WEP
 * ... in soft-AP mode"), so the cell is open and the guard is what holds.
 *
 * Set up over USB: Improv Wi-Fi on the serial line (the protocol ESP Web
 * Tools speaks from a browser), or plain lines typed in a terminal ("wifi",
 * "host", "forget", "status"). Or from a phone, as the Karotz and the tag
 * do (Clara, 2026-12-21: "pourquoi en mode violet tu n'as pas mis aussi le
 * hotspot"): a cell of its own, terrier-reglage-XXXX, up on the first start
 * and for ten minutes after a short press on BOOT, never otherwise; its
 * page sets the house network, and nothing on it reaches further than the
 * relay (guard_setup).
 */
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_net_stack.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "dnsmsg.h"
#include "guard.h"
#include "relay_hooks.h"

#define TAG "relay"
#define RELAY_VERSION "0.1.0"
#define DEFAULT_HOST "terrier.cyberloutre.fr"
#define LED_GPIO  8         /* the SuperMini's blue LED, lit low */
#define BOOT_GPIO 9         /* its BOOT button: held 3 s, the rabbit is forgotten */
#define PAIR_WINDOW_MS (10 * 60 * 1000)
#define SETUP_WINDOW_MS (10 * 60 * 1000)

static guard_t s_guard;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static esp_netif_t *s_ap, *s_sta;
static struct netif *s_ap_lwip;
static char s_ssid[33], s_pass[65], s_host[GUARD_NAME_LEN] = DEFAULT_HOST, s_cell[33];
static volatile bool s_sta_up;
static int8_t s_tx_dbm = 20;           /* "tx N": lower when fed by the rabbit (README) */
static TickType_t s_pair_until;
static volatile bool s_setup;          /* the set-up cell is up instead of the rabbit's */
static TickType_t s_setup_until;       /* 0: until a house network is set (first start) */
static char s_setup_cell[33];
static uint32_t s_ap_ip;

/* --- the rules, under the lock (the hook runs in lwIP's thread) ----------- */

int relay_ip4_input(struct pbuf *p, struct netif *inp)
{
    if (!s_ap_lwip || inp != s_ap_lwip)
        return 0;                               /* the house side: lwIP as usual */
    uint8_t head[64];
    size_t n = pbuf_copy_partial(p, head, sizeof head, 0);
    bool ok;
    taskENTER_CRITICAL(&s_mux);
    ok = guard_packet(&s_guard, head, n);
    taskEXIT_CRITICAL(&s_mux);
    if (ok)
        return 0;
    pbuf_free(p);                               /* eaten: never routed */
    return 1;
}

/* --- settings ------------------------------------------------------------- */

static void load(void)
{
    nvs_handle_t h;
    if (nvs_open("relay", NVS_READONLY, &h) != ESP_OK)
        return;
    size_t l = sizeof s_ssid;
    nvs_get_str(h, "ssid", s_ssid, &l);
    l = sizeof s_pass;
    nvs_get_str(h, "pass", s_pass, &l);
    l = sizeof s_host;
    nvs_get_str(h, "host", s_host, &l);
    nvs_get_i8(h, "tx", &s_tx_dbm);
    uint8_t mac[6];
    l = sizeof mac;
    if (nvs_get_blob(h, "bound", mac, &l) == ESP_OK && l == 6) {
        memcpy(s_guard.bound, mac, 6);
        s_guard.has_bound = true;
        s_guard.pairing = false;
    }
    nvs_close(h);
}

static void save_str(const char *k, const char *v)
{
    nvs_handle_t h;
    if (nvs_open("relay", NVS_READWRITE, &h) != ESP_OK)
        return;
    nvs_set_str(h, k, v);
    nvs_commit(h);
    nvs_close(h);
}

static void save_bound(void)
{
    nvs_handle_t h;
    if (nvs_open("relay", NVS_READWRITE, &h) != ESP_OK)
        return;
    if (s_guard.has_bound)
        nvs_set_blob(h, "bound", s_guard.bound, 6);
    else
        nvs_erase_key(h, "bound");
    nvs_commit(h);
    nvs_close(h);
}

/* --- Wi-Fi ---------------------------------------------------------------- */

static void connect_house(void)
{
    if (!s_ssid[0])
        return;
    wifi_config_t c = { 0 };
    strncpy((char *)c.sta.ssid, s_ssid, sizeof c.sta.ssid);
    strncpy((char *)c.sta.password, s_pass, sizeof c.sta.password);
    c.sta.threshold.authmode = s_pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    c.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    c.sta.pmf_cfg.capable = true;
    esp_wifi_disconnect();
    esp_wifi_set_config(WIFI_IF_STA, &c);
    esp_wifi_connect();
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id == WIFI_EVENT_STA_START) {
        connect_house();
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        s_sta_up = false;
        vTaskDelay(pdMS_TO_TICKS(2000));
        connect_house();
    } else if (id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t *e = data;
        guard_join_t j;
        taskENTER_CRITICAL(&s_mux);
        if (!s_guard.has_bound && s_guard.pairing && xTaskGetTickCount() > s_pair_until)
            s_guard.pairing = false;            /* the window closed unused */
        j = guard_join(&s_guard, e->mac);
        taskEXIT_CRITICAL(&s_mux);
        if (j == GUARD_REFUSE) {
            ESP_LOGW(TAG, "station …%02x%02x refused", e->mac[4], e->mac[5]);
            esp_wifi_deauth_sta(e->aid);
        } else {
            if (j == GUARD_BIND)
                save_bound();
            ESP_LOGI(TAG, "rabbit …%02x%02x %s", e->mac[4], e->mac[5],
                     j == GUARD_BIND ? "bound" : "back");
        }
    } else if (id == WIFI_EVENT_AP_STADISCONNECTED) {
        wifi_event_ap_stadisconnected_t *e = data;
        taskENTER_CRITICAL(&s_mux);
        guard_leave(&s_guard, e->mac);
        taskEXIT_CRITICAL(&s_mux);
    }
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id == IP_EVENT_STA_GOT_IP)
        s_sta_up = true;
}

static void start_wifi(void)
{
    esp_netif_init();
    esp_event_loop_create_default();
    s_sta = esp_netif_create_default_wifi_sta();
    s_ap = esp_netif_create_default_wifi_ap();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&cfg);
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL);
    esp_wifi_set_mode(WIFI_MODE_APSTA);

    /* The rabbit's cell: its own name per relay, open (the Prism card knows
     * no WPA, and the soft-AP no WEP), one station, 802.11b rates on. */
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(s_cell, sizeof s_cell, "terrier-%02x%02x", mac[4], mac[5]);
    snprintf(s_setup_cell, sizeof s_setup_cell, "terrier-reglage-%02x%02x", mac[4], mac[5]);
    wifi_config_t ap = { 0 };
    strcpy((char *)ap.ap.ssid, s_cell);
    ap.ap.ssid_len = strlen(s_cell);
    ap.ap.authmode = WIFI_AUTH_OPEN;
    ap.ap.max_connection = 1;
    ap.ap.beacon_interval = 100;
    esp_wifi_set_config(WIFI_IF_AP, &ap);
    esp_wifi_set_protocol(WIFI_IF_AP, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N);

    /* Its DHCP gives the relay as the only DNS (dns task below). */
    esp_netif_ip_info_t ipi;
    esp_netif_get_ip_info(s_ap, &ipi);
    s_ap_ip = ipi.ip.addr;
    esp_netif_dns_info_t dns = { .ip.u_addr.ip4.addr = ipi.ip.addr, .ip.type = ESP_IPADDR_TYPE_V4 };
    esp_netif_dhcps_stop(s_ap);
    esp_netif_set_dns_info(s_ap, ESP_NETIF_DNS_MAIN, &dns);
    uint8_t offer = 1;
    esp_netif_dhcps_option(s_ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &offer, sizeof offer);
    esp_netif_dhcps_start(s_ap);

    taskENTER_CRITICAL(&s_mux);
    guard_init(&s_guard, ipi.ip.addr);
    taskEXIT_CRITICAL(&s_mux);
    load();
    taskENTER_CRITICAL(&s_mux);
    guard_add_name(&s_guard, s_host);
    taskEXIT_CRITICAL(&s_mux);
    s_pair_until = xTaskGetTickCount() + pdMS_TO_TICKS(PAIR_WINDOW_MS);

    esp_wifi_start();
    esp_wifi_set_max_tx_power((int8_t)(s_tx_dbm * 4));   /* in 0.25 dBm */
    s_ap_lwip = esp_netif_get_netif_impl(s_ap);
    esp_netif_napt_enable(s_ap);
    ESP_LOGI(TAG, "cell %s, Terrier %s, rabbit %s", s_cell, s_host,
             s_guard.has_bound ? "bound" : "to bind");
}

/* --- the cell's DNS: the Terrier's name, NXDOMAIN for any other ----------- */

static void resolve_task(void *arg)
{
    for (;;) {
        if (s_sta_up) {
            struct addrinfo hints = { .ai_family = AF_INET }, *res = NULL;
            if (getaddrinfo(s_host, NULL, &hints, &res) == 0) {
                for (struct addrinfo *a = res; a; a = a->ai_next) {
                    uint32_t ad = ((struct sockaddr_in *)a->ai_addr)->sin_addr.s_addr;
                    taskENTER_CRITICAL(&s_mux);
                    guard_note_addr(&s_guard, ad);
                    taskEXIT_CRITICAL(&s_mux);
                }
                freeaddrinfo(res);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(s_guard.n_addrs ? 300000 : 5000));
    }
}

static void dns_task(void *arg)
{
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    esp_netif_ip_info_t ipi;
    esp_netif_get_ip_info(s_ap, &ipi);
    struct sockaddr_in me = { .sin_family = AF_INET, .sin_port = htons(53),
                              .sin_addr.s_addr = ipi.ip.addr };
    if (s < 0 || bind(s, (struct sockaddr *)&me, sizeof me) < 0) {
        ESP_LOGE(TAG, "dns: cannot bind");
        vTaskDelete(NULL);
    }
    uint8_t q[512], a[512];
    char name[GUARD_NAME_LEN + 8];
    for (;;) {
        struct sockaddr_in from;
        socklen_t fl = sizeof from;
        int n = recvfrom(s, q, sizeof q, 0, (struct sockaddr *)&from, &fl);
        uint16_t qt;
        size_t qend;
        if (n <= 0 || !dns_question(q, (size_t)n, name, sizeof name, &qt, &qend))
            continue;
        uint32_t addrs[GUARD_MAX_ADDRS];
        int k;
        taskENTER_CRITICAL(&s_mux);
        bool ok = guard_name_allowed(&s_guard, name);
        k = ok ? s_guard.n_addrs : 0;
        memcpy(addrs, s_guard.addrs, sizeof addrs);
        taskEXIT_CRITICAL(&s_mux);
        if (s_setup) {                          /* every name is the relay: the phone's sheet opens */
            ok = true;
            addrs[0] = s_ap_ip;
            k = 1;
        }
        if (ok && qt != 1)
            k = -1;                             /* AAAA and others: no record, no error */
        else if (ok && k == 0)
            continue;                           /* not resolved yet: let it ask again */
        size_t l = dns_answer(q, qend, addrs, k, a, sizeof a);
        if (l)
            sendto(s, a, l, 0, (struct sockaddr *)&from, fl);
    }
}

/* --- the set-up cell and its page ---------------------------------------- */

static void setup_cell(bool on, uint32_t ms)
{
    wifi_config_t ap = { 0 };
    const char *name = on ? s_setup_cell : s_cell;
    esp_wifi_deauth_sta(0);
    taskENTER_CRITICAL(&s_mux);
    guard_setup(&s_guard, on);
    taskEXIT_CRITICAL(&s_mux);
    s_setup = on;
    s_setup_until = on && ms ? xTaskGetTickCount() + pdMS_TO_TICKS(ms) : 0;
    esp_wifi_get_config(WIFI_IF_AP, &ap);
    memset(ap.ap.ssid, 0, sizeof ap.ap.ssid);
    strcpy((char *)ap.ap.ssid, name);
    ap.ap.ssid_len = strlen(name);
    esp_wifi_set_config(WIFI_IF_AP, &ap);
    printf("%s\n", on ? "set-up cell up: join it from a phone" : "set-up cell closed: the rabbit's cell is back");
    ESP_LOGI(TAG, "cell now %s", name);
}

/* Only on the relay's own cell while the set-up cell is up: the house's
 * network never sees the page (httpd listens on every interface). */
static bool from_setup(httpd_req_t *req)
{
    struct sockaddr_in6 a;
    socklen_t n = sizeof a;
    if (!s_setup || getsockname(httpd_req_to_sockfd(req), (struct sockaddr *)&a, &n))
        return false;
    if (a.sin6_family == AF_INET)
        return ((struct sockaddr_in *)&a)->sin_addr.s_addr == s_ap_ip;
    return a.sin6_addr.un.u32_addr[3] == s_ap_ip;
}

static void html(httpd_req_t *req, const char *v)
{
    for (; *v; v++) {
        if (*v == '<') httpd_resp_sendstr_chunk(req, "&lt;");
        else if (*v == '&') httpd_resp_sendstr_chunk(req, "&amp;");
        else if (*v == '"') httpd_resp_sendstr_chunk(req, "&quot;");
        else { char c[2] = { *v, 0 }; httpd_resp_sendstr_chunk(req, c); }
    }
}

static esp_err_t page(httpd_req_t *req)
{
    char b[200];
    if (!from_setup(req))
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "");
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(req, "<!doctype html><meta name=viewport content='width=device-width'><title>Relais Nabaztag</title>"
        "<style>body{font:16px sans-serif;max-width:34em;margin:1em auto;padding:0 1em}input{font:inherit;width:100%;margin:.2em 0 .8em}</style>"
        "<h1>Relais Wi-Fi du Nabaztag v1</h1>");
    snprintf(b, sizeof b, "<p>Version " RELAY_VERSION ". Réseau de la maison : %s. Lapin : %s.</p>",
             s_sta_up ? "connecté" : (s_ssid[0] ? "pas joint" : "pas encore réglé"),
             s_guard.has_bound ? "associé" : "pas encore venu");
    httpd_resp_sendstr_chunk(req, b);
    httpd_resp_sendstr_chunk(req, "<form method=post action=/wifi>Nom du réseau de la maison<input name=ssid maxlength=32 value=\"");
    html(req, s_ssid);
    httpd_resp_sendstr_chunk(req, "\">Mot de passe (vide : inchangé)<input name=pass type=password maxlength=64>"
        "Serveur (vide : inchangé)<input name=host maxlength=63 placeholder=\"");
    html(req, s_host);
    snprintf(b, sizeof b, "\">Puissance d'émission, 2 à 20 dBm<input name=tx type=number min=2 max=20 value=%d>"
             "<p><button>Enregistrer</button></form>", s_tx_dbm);
    httpd_resp_sendstr_chunk(req, b);
    httpd_resp_sendstr_chunk(req, "<p>Ensuite, le relais rejoint la maison et ce réseau de réglage disparaît. "
        "Le lapin se règle sur le réseau ouvert « ");
    html(req, s_cell);
    httpd_resp_sendstr_chunk(req, " ».</p>");
    return httpd_resp_sendstr_chunk(req, NULL);
}

/* name=value out of a form's body, decoded into out (portal.c's, v1-esp32). */
static bool field(const char *body, const char *name, char *out, size_t max)
{
    size_t nl = strlen(name), n = 0;
    const char *p = body;
    while (p && *p) {
        if (!strncmp(p, name, nl) && p[nl] == '=') {
            for (p += nl + 1; *p && *p != '&' && n + 1 < max; p++) {
                if (*p == '+') out[n++] = ' ';
                else if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
                    char h[3] = { p[1], p[2], 0 };
                    out[n++] = (char)strtol(h, NULL, 16);
                    p += 2;
                } else out[n++] = *p;
            }
            out[n] = 0;
            return true;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
    out[0] = 0;
    return false;
}

static void set_wifi(const char *ssid, const char *pass);
static bool wait_house(int seconds);

static void after_setup(void *arg)
{
    bool restart = (bool)(intptr_t)arg;
    vTaskDelay(pdMS_TO_TICKS(1500));            /* the answer reaches the phone first */
    if (restart)
        esp_restart();                          /* a new Terrier: resolved afresh */
    if (wait_house(30))
        setup_cell(false, 0);                   /* joined: the rabbit's cell is back */
    vTaskDelete(NULL);
}

static esp_err_t post_wifi(httpd_req_t *req)
{
    char body[512], ssid[33], pass[65], host[GUARD_NAME_LEN], v[8];
    int n;
    if (!from_setup(req))
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "");
    n = httpd_req_recv(req, body, sizeof body - 1);
    if (n <= 0)
        return ESP_FAIL;
    body[n] = 0;
    field(body, "ssid", ssid, sizeof ssid);
    field(body, "pass", pass, sizeof pass);
    bool new_host = field(body, "host", host, sizeof host) && host[0] && strcmp(host, s_host);
    if (field(body, "tx", v, sizeof v)) {
        int tx = atoi(v);
        if (tx >= 2 && tx <= 20) {
            s_tx_dbm = (int8_t)tx;
            esp_wifi_set_max_tx_power((int8_t)(tx * 4));
            nvs_handle_t h;
            if (nvs_open("relay", NVS_READWRITE, &h) == ESP_OK) {
                nvs_set_i8(h, "tx", s_tx_dbm);
                nvs_commit(h);
                nvs_close(h);
            }
        }
    }
    if (new_host) {
        snprintf(s_host, sizeof s_host, "%s", host);
        save_str("host", s_host);
    }
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    if (new_host) {
        httpd_resp_sendstr(req, "Enregistré. Le relais redémarre.");
    } else if (ssid[0]) {
        httpd_resp_sendstr(req, "Enregistré. Le relais rejoint la maison ; ce réseau de réglage disparaît quand c'est fait.");
    } else {
        return httpd_resp_sendstr(req, "Enregistré.");
    }
    if (ssid[0] && !pass[0] && !strcmp(ssid, s_ssid))
        snprintf(pass, sizeof pass, "%s", s_pass);   /* same network, password unchanged */
    if (ssid[0])
        set_wifi(ssid, pass);
    xTaskCreate(after_setup, "after", 3072, (void *)(intptr_t)new_host, 4, NULL);
    return ESP_OK;
}

/* Anything else a phone asks for when it joins ("is this the internet?"):
 * sent to the page, which opens the set-up sheet. */
static esp_err_t elsewhere(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    if (!from_setup(req))
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "");
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    return httpd_resp_send(req, NULL, 0);
}

static void page_start(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    httpd_handle_t srv;
    static const httpd_uri_t get = { .uri = "/", .method = HTTP_GET, .handler = page };
    static const httpd_uri_t wifi = { .uri = "/wifi", .method = HTTP_POST, .handler = post_wifi };
    cfg.stack_size = 6144;
    cfg.lru_purge_enable = true;
    if (httpd_start(&srv, &cfg) != ESP_OK)
        return;
    httpd_register_uri_handler(srv, &get);
    httpd_register_uri_handler(srv, &wifi);
    httpd_register_err_handler(srv, HTTPD_404_NOT_FOUND, elsewhere);
}

/* --- setup over USB: Improv Wi-Fi, and plain lines ------------------------ */

static void improv_send(uint8_t type, const uint8_t *d, uint8_t n)
{
    uint8_t b[300] = { 'I', 'M', 'P', 'R', 'O', 'V', 1, type, n };
    memcpy(b + 9, d, n);
    uint8_t sum = 0;
    for (int i = 0; i < 9 + n; i++)
        sum += b[i];
    b[9 + n] = sum;
    b[10 + n] = '\n';
    usb_serial_jtag_write_bytes(b, 11 + n, pdMS_TO_TICKS(100));
}

static void improv_state(uint8_t st) { improv_send(0x01, &st, 1); }
static void improv_error(uint8_t e) { improv_send(0x02, &e, 1); }

static void improv_strings(uint8_t cmd, const char **s, int n)
{
    uint8_t d[250];
    int p = 2;
    for (int i = 0; i < n; i++) {
        size_t l = strlen(s[i]);
        if (p + 1 + l > sizeof d)
            break;
        d[p++] = (uint8_t)l;
        memcpy(d + p, s[i], l);
        p += l;
    }
    d[0] = cmd;
    d[1] = (uint8_t)(p - 2);
    improv_send(0x04, d, (uint8_t)p);
}

static bool wait_house(int seconds)
{
    for (int i = 0; i < seconds * 10 && !s_sta_up; i++)
        vTaskDelay(pdMS_TO_TICKS(100));
    return s_sta_up;
}

static void set_wifi(const char *ssid, const char *pass)
{
    snprintf(s_ssid, sizeof s_ssid, "%s", ssid);
    snprintf(s_pass, sizeof s_pass, "%s", pass);
    save_str("ssid", s_ssid);
    save_str("pass", s_pass);
    s_sta_up = false;
    connect_house();
}

static void improv_rpc(const uint8_t *d, uint8_t n)
{
    if (n < 2 || d[1] + 2 > n) {
        improv_error(0x01);
        return;
    }
    if (d[0] == 0x01) {                         /* Wi-Fi settings */
        const uint8_t *p = d + 2;
        uint8_t sl = p[0];
        if (sl > 32 || 1 + sl + 1 > d[1]) {
            improv_error(0x01);
            return;
        }
        uint8_t pl = p[1 + sl];
        if (pl > 64 || 2 + sl + pl > d[1]) {
            improv_error(0x01);
            return;
        }
        char ssid[33] = { 0 }, pass[65] = { 0 };
        memcpy(ssid, p + 1, sl);
        memcpy(pass, p + 2 + sl, pl);
        improv_state(0x03);
        set_wifi(ssid, pass);
        if (wait_house(30)) {
            improv_state(0x04);
            improv_strings(0x01, NULL, 0);
        } else {
            improv_error(0x03);
            improv_state(0x02);
        }
    } else if (d[0] == 0x02) {                  /* current state */
        improv_state(s_sta_up ? 0x04 : 0x02);
    } else if (d[0] == 0x03) {                  /* device info */
        const char *s[] = { "Terrier v1 relay", RELAY_VERSION, "ESP32-C3", s_cell };
        improv_strings(0x03, s, 4);
    } else {
        improv_error(0x02);
    }
}

static void status_line(void)
{
    char m[16] = "none";
    taskENTER_CRITICAL(&s_mux);
    if (s_guard.has_bound)
        snprintf(m, sizeof m, "…%02x%02x", s_guard.bound[4], s_guard.bound[5]);
    uint32_t dropped = s_guard.dropped, refused = s_guard.refused_joins;
    int addrs = s_guard.n_addrs, here = s_guard.stations;
    taskEXIT_CRITICAL(&s_mux);
    printf("relay %s: cell %s, house %s (%s), Terrier %s (%d address%s), rabbit %s%s, "
           "%d dBm, %lu packets refused, %lu joins refused\n", RELAY_VERSION, s_cell,
           s_ssid[0] ? s_ssid : "-", s_sta_up ? "up" : "down", s_host, addrs,
           addrs == 1 ? "" : "es", m, here ? " (here)" : "", s_tx_dbm, (unsigned long)dropped,
           (unsigned long)refused);
}

static void forget(void)
{
    taskENTER_CRITICAL(&s_mux);
    guard_unbind(&s_guard);
    taskEXIT_CRITICAL(&s_mux);
    s_pair_until = xTaskGetTickCount() + pdMS_TO_TICKS(PAIR_WINDOW_MS);
    save_bound();
    esp_wifi_deauth_sta(0);                     /* everyone off: the next one is bound */
    printf("rabbit forgotten: the next station in 10 minutes is bound\n");
}

static void line(char *l)
{
    char a[65] = { 0 }, b[65] = { 0 };
    int tx;
    if (sscanf(l, "wifi %64s %64s", a, b) >= 1) {
        set_wifi(a, b);
        printf(wait_house(30) ? "house network joined\n" : "house network not joined\n");
    } else if (sscanf(l, "host %63s", a) == 1) {
        memcpy(s_host, a, sizeof s_host - 1);   /* %63s: it fits, with its NUL */
        s_host[sizeof s_host - 1] = 0;
        save_str("host", s_host);
        printf("Terrier set to %s: restarting\n", s_host);
        vTaskDelay(pdMS_TO_TICKS(200));
        esp_restart();
    } else if (sscanf(l, "tx %d", &tx) == 1 && tx >= 2 && tx <= 20) {
        /* The transmit power, both sides (one radio): fed from the rabbit's
         * 3.3 V, less power is a smaller current peak (README, "Power"). */
        s_tx_dbm = (int8_t)tx;
        esp_wifi_set_max_tx_power((int8_t)(tx * 4));
        nvs_handle_t h;
        if (nvs_open("relay", NVS_READWRITE, &h) == ESP_OK) {
            nvs_set_i8(h, "tx", s_tx_dbm);
            nvs_commit(h);
            nvs_close(h);
        }
        printf("transmit power %d dBm\n", tx);
    } else if (!strncmp(l, "forget", 6)) {
        forget();
    } else if (!strncmp(l, "status", 6)) {
        status_line();
    } else if (l[0]) {
        printf("wifi SSID [PASSWORD] | host NAME | tx DBM (2-20) | forget | status\n");
    }
}

static void usb_task(void *arg)
{
    usb_serial_jtag_driver_config_t c = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    usb_serial_jtag_driver_install(&c);
    uint8_t buf[300];
    size_t have = 0;
    for (;;) {
        int n = usb_serial_jtag_read_bytes(buf + have, sizeof buf - have, pdMS_TO_TICKS(200));
        if (n <= 0)
            continue;
        have += (size_t)n;
        for (;;) {
            /* An Improv packet anywhere in what came, else lines. */
            uint8_t *imp = memmem(buf, have, "IMPROV", 6);
            if (imp && imp == buf) {
                if (have < 9 || have < 10 + (size_t)buf[8])
                    break;
                size_t len = 10 + buf[8];
                uint8_t sum = 0;
                for (size_t i = 0; i < len - 1; i++)
                    sum += buf[i];
                if (buf[6] == 1 && buf[7] == 0x03 && sum == buf[len - 1])
                    improv_rpc(buf + 9, buf[8]);
                else if (buf[7] == 0x03)
                    improv_error(0x01);
                memmove(buf, buf + len, have - len);
                have -= len;
                continue;
            }
            uint8_t *nl = memchr(buf, '\n', imp ? (size_t)(imp - buf) : have);
            if (!nl && imp) {
                memmove(buf, imp, have - (size_t)(imp - buf));
                have -= (size_t)(imp - buf);
                continue;
            }
            if (!nl)
                break;
            *nl = 0;
            if (nl > buf && nl[-1] == '\r')
                nl[-1] = 0;
            line((char *)buf);
            have -= (size_t)(nl + 1 - buf);
            memmove(buf, nl + 1, have);
        }
        if (have == sizeof buf)
            have = 0;                           /* a line too long: dropped */
    }
}

/* --- the LED and the button ----------------------------------------------- */

static void panel_task(void *arg)
{
    gpio_reset_pin(LED_GPIO);
    gpio_set_direction(LED_GPIO, GPIO_MODE_OUTPUT);
    gpio_reset_pin(BOOT_GPIO);
    gpio_set_direction(BOOT_GPIO, GPIO_MODE_INPUT);
    gpio_pullup_en(BOOT_GPIO);
    int held = 0, t = 0;
    for (;;) {
        /* Steady: the rabbit is here. Slow blink: house joined, no rabbit.
         * Fast blink: no house network. */
        bool on;
        if (!s_sta_up)
            on = (t % 2) == 0;
        else if (s_guard.stations)
            on = true;
        else
            on = (t % 10) == 0;
        /* Set-up cell: two quick blinks a second. */
        if (s_setup)
            on = (t % 10) == 0 || (t % 10) == 2;
        bool down = gpio_get_level(BOOT_GPIO) == 0;
        if (!down && held >= 1 && held < 15)     /* a short press, released: the set-up cell */
            setup_cell(true, SETUP_WINDOW_MS);
        held = down ? held + 1 : 0;
        if (held == 30)                          /* held 3 s: the rabbit is forgotten */
            forget();
        if (s_setup && s_setup_until && xTaskGetTickCount() > s_setup_until)
            setup_cell(false, 0);                /* ten minutes, unused or done */
        if (s_setup && !s_setup_until && s_sta_up)
            setup_cell(false, 0);                /* first start, set over USB meanwhile */
        gpio_set_level(LED_GPIO, on ? 0 : 1);
        t++;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

void app_main(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    start_wifi();
    xTaskCreate(usb_task, "usb", 4096, NULL, 5, NULL);
    xTaskCreate(dns_task, "dns", 4096, NULL, 5, NULL);
    xTaskCreate(resolve_task, "resolve", 4096, NULL, 4, NULL);
    page_start();
    if (!s_ssid[0])
        setup_cell(true, 0);                    /* first start: until it is set */
    xTaskCreate(panel_task, "panel", 3072, NULL, 3, NULL);
    status_line();
}
