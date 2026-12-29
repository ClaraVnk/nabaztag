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
 *
 * And the relay sets the rabbit up itself (Clara, 2026-12-22: "le but
 * c'est que les gens n'utilisent que le C3"): the rabbit's own setup page
 * lives on an ad hoc cell that no phone or Mac joins, so the relay talks
 * to it by hand (ibss.c) and writes it this cell and this server
 * (v1setup.c), from the page's button, a second press on BOOT, or the
 * "rabbit" line on USB.
 *
 * An option (2026-12-23, a Nabaztag:tag behind a TP-Link mesh that drops
 * it): the rabbit's cell on WPA2-PSK, CCMP, 802.11b/g, for a v2 running
 * Naboot -- the relay then hides the mesh's roaming and band steering from
 * it. Off unless a key is set (the page, or "cell wpa2 KEY" on USB): a v1
 * cannot join it. The guard opens the v2's XMPP ports with it, nothing else.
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
#include "freertos/ringbuf.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "board.h"
#include "dnsmsg.h"
#include "guard.h"
#include "page.h"
#include "panel.h"
#include "relay_hooks.h"
#include "v1setup.h"

#define TAG "relay"
#define RELAY_VERSION "0.3.0"
#define DEFAULT_HOST "terrier.cyberloutre.fr"
/* The light and the BOOT button are the board's (board.h). BOOT: a press,
 * the set-up cell; another, the rabbit is set up; held 3 s, the rabbit is
 * forgotten. */
#define PAIR_WINDOW_MS (10 * 60 * 1000)
#define SETUP_WINDOW_MS (10 * 60 * 1000)

static guard_t s_guard;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static esp_netif_t *s_ap, *s_sta;
static struct netif *s_ap_lwip;
static char s_ssid[33], s_pass[65], s_host[GUARD_NAME_LEN] = DEFAULT_HOST, s_cell[33];
/* The WPA2 key of the rabbit's cell; empty, the default: an open cell, a v1's. */
static char s_cellkey[64];
static volatile bool s_sta_up;
/* 8 dBm unless told otherwise ("tx N", the page). At 20 a SuperMini's
 * badly matched antenna garbles its own frames: Clara's iPhone never
 * associated with the set-up cell (no AP_STACONNECTED at all), and did at
 * the first try after "tx 8" (2026-12-22). The rabbit sits beside it. */
#define TX_DBM_DEFAULT 8
static int8_t s_tx_dbm = TX_DBM_DEFAULT;
static TickType_t s_pair_until;
static volatile bool s_setup;          /* the set-up cell is up instead of the rabbit's */
static TickType_t s_setup_until;       /* 0: until a house network is set (first start) */
static char s_setup_cell[33];
static uint32_t s_ap_ip;
/* The rabbit's set-up: 0 never run, 1 running, 2 ended (s_rabbit_rep). */
static volatile int s_rabbit_run;
static volatile bool s_rabbit_stop;
static v1setup_report_t s_rabbit_rep;
static char s_rabbit_log[3072];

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
    /* Each new kind of packet from the cell said once, with its verdict:
     * Lazare joined and nothing reached the Terrier, with no line to say
     * where it stopped (2026-12-22). */
    if (n >= 20 && (head[0] >> 4) == 4) {
        static uint32_t seen[24];
        static unsigned nseen;
        unsigned ihl = (head[0] & 15) * 4;
        uint16_t port = n >= ihl + 4 ? (uint16_t)(head[ihl + 2] << 8 | head[ihl + 3]) : 0;
        uint32_t key = (uint32_t)head[19] << 24 ^ (uint32_t)head[9] << 16 ^ port ^ (ok ? 0x8000u : 0);
        unsigned i;
        for (i = 0; i < nseen && seen[i] != key; i++)
            ;
        if (i == nseen && nseen < 24) {
            seen[nseen++] = key;
            ESP_LOGI(TAG, "cell packet: proto %u to %u.%u.%u.%u port %u: %s", head[9],
                     head[16], head[17], head[18], head[19], port, ok ? "passed" : "refused");
        }
    }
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
    l = sizeof s_cellkey;
    if (nvs_get_str(h, "cellkey", s_cellkey, &l) != ESP_OK || !guard_key_ok(s_cellkey))
        s_cellkey[0] = 0;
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
    if (!s_ssid[0] || s_rabbit_run == 1)        /* the radio is the rabbit's for now */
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
        if (s_rabbit_run != 1)                  /* the radio is the rabbit's for now */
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
    else if (id == IP_EVENT_AP_STAIPASSIGNED) {
        ip_event_ap_staipassigned_t *e = data;
        ESP_LOGI(TAG, "dhcp: the cell's station got " IPSTR, IP2STR(&e->ip));
    }
}

/* The relay's cell under this name: the set-up cell and a v1's are open
 * and 802.11b; a v2's, the option, WPA2-PSK. */
static void cell_apply(const char *name, uint8_t channel)
{
    bool wpa2 = s_cellkey[0] && strcmp(name, s_setup_cell);
    wifi_config_t ap = { 0 };
    strcpy((char *)ap.ap.ssid, name);
    ap.ap.ssid_len = strlen(name);
    ap.ap.max_connection = 1;
    ap.ap.beacon_interval = 100;
    ap.ap.channel = channel;
    if (wpa2) {
        /* What Naboot's 802.11 takes (ieee80211.c, eapol.c): RSN with CCMP
         * for the pairwise and the group key, AKM PSK. Named, or the
         * soft-AP offers TKIP beside CCMP with a TKIP group key
         * (esp_hostap.c). No WPA3, and no management frame protection
         * asked: the rabbit claims none on a PSK network. */
        ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
        ap.ap.pairwise_cipher = WIFI_CIPHER_TYPE_CCMP;
        ap.ap.pmf_cfg.required = false;
        strcpy((char *)ap.ap.password, s_cellkey);
    } else {
        ap.ap.authmode = WIFI_AUTH_OPEN;
    }
    esp_wifi_set_config(WIFI_IF_AP, &ap);
    if (wpa2)
        esp_wifi_disable_pmf_config(WIFI_IF_AP);    /* else "capable" is announced */
    /* 802.11b alone for a v1: with g and n on, the cell's basic rates include OFDM
     * ones a Prism 2.5 (b only) cannot meet, and Lazare never joined it,
     * on channel 13 or 6 (2026-12-22; with b alone it joined in 3 s, and reached the Terrier).
     * A v2's RT2501 is b/g: both for its cell, never n. */
    esp_wifi_set_protocol(WIFI_IF_AP, wpa2 ? (WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G) : WIFI_PROTOCOL_11B);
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
    esp_event_handler_register(IP_EVENT, IP_EVENT_AP_STAIPASSIGNED, on_ip, NULL);
    esp_wifi_set_mode(WIFI_MODE_APSTA);

    /* The rabbit's cell: its own name per relay, open (the Prism card knows
     * no WPA, and the soft-AP no WEP), one station, 802.11b rates on. */
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(s_cell, sizeof s_cell, "terrier-%02x%02x", mac[4], mac[5]);
    snprintf(s_setup_cell, sizeof s_setup_cell, "terrier-reglage-%02x%02x", mac[4], mac[5]);
    load();                                     /* the cell's key decides its security */
    /* Channel 11 while no house network moves it: where Violet's firmware
     * puts its setup cell, so setting a rabbit up from a new relay's page
     * moves nothing under the phone. */
    cell_apply(s_cell, 11);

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
    load();                                     /* again: the bound rabbit goes in the guard */
    taskENTER_CRITICAL(&s_mux);
    guard_add_name(&s_guard, s_host);
    guard_v2(&s_guard, s_cellkey[0] != 0);
    taskEXIT_CRITICAL(&s_mux);
    s_pair_until = xTaskGetTickCount() + pdMS_TO_TICKS(PAIR_WINDOW_MS);

    esp_wifi_start();
    esp_wifi_set_max_tx_power((int8_t)(s_tx_dbm * 4));   /* in 0.25 dBm */
    s_ap_lwip = esp_netif_get_netif_impl(s_ap);
    esp_netif_napt_enable(s_ap);
    ESP_LOGI(TAG, "cell %s (%s), Terrier %s, rabbit %s", s_cell, s_cellkey[0] ? "WPA2, a v2's" : "open, a v1's",
             s_host, s_guard.has_bound ? "bound" : "to bind");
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
        ESP_LOGI(TAG, "dns: %s type %u asked", name, qt);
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
    cell_apply(name, ap.ap.channel);            /* the set-up cell is open, whatever the rabbit's is */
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

static void to_browser(void *ctx, const char *text)
{
    if (*text)
        httpd_resp_sendstr_chunk(ctx, text);
}

/* French unless the browser asks for something else first. */
static bool french(httpd_req_t *req)
{
    char l[8] = "fr";
    httpd_req_get_hdr_value_str(req, "Accept-Language", l, sizeof l);
    return !strncasecmp(l, "fr", 2);
}

static void view(page_view_t *v)
{
    memset(v, 0, sizeof *v);
    v->version = RELAY_VERSION;
    v->cell = s_cell;
    v->ssid = s_ssid;
    v->host = s_host;
    v->house_up = s_sta_up;
    v->tx_dbm = s_tx_dbm;
    taskENTER_CRITICAL(&s_mux);
    v->addrs = s_guard.n_addrs;
    v->bound = s_guard.has_bound;
    v->here = s_guard.has_bound && s_guard.stations && !s_guard.setup;
    memcpy(v->rabbit, s_guard.bound, 6);
    taskEXIT_CRITICAL(&s_mux);
    v->run = s_rabbit_run;
    v->end = s_rabbit_rep.end;
    v->log = s_rabbit_log;
    v->cell_wpa2 = s_cellkey[0] != 0;
    v->light = BOARD_HAS_LIGHT;
}

static esp_err_t page(httpd_req_t *req)
{
    page_view_t v;
    if (!from_setup(req))
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "");
    view(&v);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    page_main(to_browser, req, french(req), &v);
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t state(httpd_req_t *req)
{
    page_view_t v;
    if (!from_setup(req))
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "");
    view(&v);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    page_state(to_browser, req, french(req), &v);
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t note(httpd_req_t *req, int what)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    page_note(to_browser, req, french(req), what);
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
static bool rabbit_start(void);
static void set_cell(const char *key);

static void after_setup(void *arg)
{
    bool restart = (bool)(intptr_t)arg;
    vTaskDelay(pdMS_TO_TICKS(1500));            /* the answer reaches the phone first */
    if (restart)
        esp_restart();                          /* a new Terrier: resolved afresh */
    if (wait_house(30) && s_rabbit_run != 1)
        setup_cell(false, 0);                   /* joined: the rabbit's cell is back */
    vTaskDelete(NULL);
}

static esp_err_t post_wifi(httpd_req_t *req)
{
    char body[640], ssid[33], pass[65], host[GUARD_NAME_LEN], v[8], cell[8], key[80];
    int n;
    if (!from_setup(req))
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "");
    n = httpd_req_recv(req, body, sizeof body - 1);
    if (n <= 0)
        return ESP_FAIL;
    body[n] = 0;
    field(body, "ssid", ssid, sizeof ssid);
    field(body, "pass", pass, sizeof pass);
    /* The rabbit's cell first: a key that cannot be one changes nothing. */
    field(body, "cell", cell, sizeof cell);
    field(body, "cellkey", key, sizeof key);
    if (!strcmp(cell, "wpa2") && !(key[0] ? guard_key_ok(key) : s_cellkey[0] != 0))
        return note(req, PAGE_BAD_KEY);
    if (!strcmp(cell, "wpa2") && key[0] && strcmp(key, s_cellkey))
        set_cell(key);
    else if (!strcmp(cell, "open") && s_cellkey[0])
        set_cell("");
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
    if (!new_host && !ssid[0])
        return note(req, PAGE_SAVED);
    note(req, new_host ? PAGE_SAVED_RESTART : PAGE_SAVED_JOINING);
    if (ssid[0] && !pass[0] && !strcmp(ssid, s_ssid))
        snprintf(pass, sizeof pass, "%s", s_pass);   /* same network, password unchanged */
    if (ssid[0])
        set_wifi(ssid, pass);
    xTaskCreate(after_setup, "after", 3072, (void *)(intptr_t)new_host, 4, NULL);
    return ESP_OK;
}

static esp_err_t post_rabbit(httpd_req_t *req)
{
    if (!from_setup(req))
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "");
    return note(req, rabbit_start() ? PAGE_RABBIT_STARTED : PAGE_RABBIT_BUSY);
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
    static const httpd_uri_t st = { .uri = "/state", .method = HTTP_GET, .handler = state };
    static const httpd_uri_t rabbit = { .uri = "/rabbit", .method = HTTP_POST, .handler = post_rabbit };
    cfg.stack_size = 6144;
    cfg.lru_purge_enable = true;
    if (httpd_start(&srv, &cfg) != ESP_OK)
        return;
    httpd_register_uri_handler(srv, &get);
    httpd_register_uri_handler(srv, &wifi);
    httpd_register_uri_handler(srv, &st);
    httpd_register_uri_handler(srv, &rabbit);
    httpd_register_err_handler(srv, HTTPD_404_NOT_FOUND, elsewhere);
}

/* --- the rabbit set up by the relay (v1setup.h) --------------------------- */

static RingbufHandle_t s_air;
static volatile bool s_air_on;
static uint8_t s_sta_mac[6];
static int s_tx_errors;

static void rabbit_note(void *ctx, const char *l)
{
    size_t have = strlen(s_rabbit_log), n = strlen(l);
    (void)ctx;
    printf("rabbit: %s\n", l);
    if (have + n + 2 < sizeof s_rabbit_log) {
        memcpy(s_rabbit_log + have, l, n);
        s_rabbit_log[have + n] = '\n';
        s_rabbit_log[have + n + 1] = 0;
    }
}

/* Promiscuous mode's callback, in the Wi-Fi task: what an ad hoc station
 * would hear, queued for the set-up's task. Beacons and probe responses
 * of ad hoc cells only (the house's access points' are not for it), and
 * plain data frames between stations, for this one or for all. */
static void air_cb(void *buf, wifi_promiscuous_pkt_type_t type)
{
    const wifi_promiscuous_pkt_t *p = buf;
    const uint8_t *f = p->payload;
    size_t n = p->rx_ctrl.sig_len;
    void *item;
    if (!s_air_on || n < 24 + 4)
        return;
    n -= 4;                                     /* the FCS */
    if (n > IBSS_FRAME_MAX)
        return;
    if (type == WIFI_PKT_MGMT) {
        if ((f[0] != 0x80 && f[0] != 0x50) || n < 36 || (f[34] & 3) != 2)
            return;
    } else if (type == WIFI_PKT_DATA) {
        if (f[0] != 0x08 || (f[1] & 3) || (memcmp(f + 4, s_sta_mac, 6) && !(f[4] & 1)))
            return;
    } else {
        return;
    }
    if (xRingbufferSendAcquire(s_air, &item, n + 1, 0) != pdTRUE)
        return;                                 /* full: lost, as on the air */
    *(int8_t *)item = (int8_t)p->rx_ctrl.rssi;
    memcpy((uint8_t *)item + 1, f, n);
    xRingbufferSendComplete(s_air, item);
}

static uint32_t air_now(void *ctx)
{
    (void)ctx;
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

static bool air_tx(void *ctx, const uint8_t *f, size_t n)
{
    /* From the station interface, its own MAC as the sender, the driver's
     * sequence numbers: the radio waits for the rabbit's ACK and repeats. */
    esp_err_t e = esp_wifi_80211_tx(WIFI_IF_STA, f, (int)n, true);
    (void)ctx;
    if (e != ESP_OK && s_tx_errors++ < 3) {
        char l[64];
        snprintf(l, sizeof l, "radio: esp_wifi_80211_tx refused a frame of %u bytes: 0x%x", (unsigned)n, e);
        rabbit_note(NULL, l);
    }
    return e == ESP_OK;
}

static size_t air_rx(void *ctx, uint8_t *f, size_t max, uint32_t ms, int8_t *rssi)
{
    size_t n = 0;
    TickType_t t = pdMS_TO_TICKS(ms);
    (void)ctx;
    uint8_t *item = xRingbufferReceive(s_air, &n, t ? t : 1);
    if (!item)
        return 0;
    if (n < 2 || n - 1 > max) {
        vRingbufferReturnItem(s_air, item);
        return 0;
    }
    *rssi = (int8_t)item[0];
    memcpy(f, item + 1, n - 1);
    vRingbufferReturnItem(s_air, item);
    return n - 1;
}

static bool air_channel(void *ctx, int ch)
{
    size_t n;
    void *item;
    (void)ctx;
    if (esp_wifi_set_channel((uint8_t)ch, WIFI_SECOND_CHAN_NONE) != ESP_OK)
        return false;
    while ((item = xRingbufferReceive(s_air, &n, 0)) != NULL)
        vRingbufferReturnItem(s_air, item);     /* what was heard on the old one */
    return true;
}

static bool air_stopped(void *ctx)
{
    (void)ctx;
    return s_rabbit_stop;
}

static void rabbit_task(void *arg)
{
    static const ibss_port_t port = { NULL, air_now, air_tx, air_rx, air_channel, rabbit_note, air_stopped };
    static v1setup_report_t r;
    v1setup_ask_t ask = { .port = 80, .find_ms = 120000 };
    wifi_promiscuous_filter_t filter = { .filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA };
    wifi_second_chan_t second;
    uint8_t primary = 0;
    char l[200];
    (void)arg;
    snprintf(ask.cell, sizeof ask.cell, "%s", s_cell);
    snprintf(ask.host, sizeof ask.host, "%s", s_host);
    esp_wifi_get_mac(WIFI_IF_STA, s_sta_mac);
    vTaskDelay(pdMS_TO_TICKS(1500));            /* the page's answer reaches the phone first */

    /* The radio is the rabbit's until this ends: the house is left, and
     * whoever is on the cell too if the cell has to move to channel 11. */
    s_sta_up = false;
    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_wifi_get_channel(&primary, &second);
    if (primary != 11)
        esp_wifi_deauth_sta(0);
    s_tx_errors = 0;
    s_air = xRingbufferCreate(16384, RINGBUF_TYPE_NOSPLIT);
    if (!s_air) {
        rabbit_note(NULL, "no memory for the frames");
        r.end = V1SETUP_STOPPED;
        goto over;
    }
    esp_wifi_set_promiscuous_filter(&filter);
    esp_wifi_set_promiscuous_rx_cb(air_cb);
    s_air_on = true;
    esp_wifi_set_promiscuous(true);
    snprintf(l, sizeof l, "relay " RELAY_VERSION ", %d dBm, was on channel %u; the rabbit gets \"%s\" and %s:80",
             s_tx_dbm, primary, ask.cell, ask.host);
    rabbit_note(NULL, l);

    v1setup_run(&port, s_sta_mac, &ask, &r);

    s_air_on = false;
    esp_wifi_set_promiscuous(false);
    vTaskDelay(pdMS_TO_TICKS(100));             /* a callback still in the Wi-Fi task */
    vRingbufferDelete(s_air);
    s_air = NULL;
over:
    if (r.end == V1SETUP_DONE) {                /* this rabbit and no other, from now on */
        taskENTER_CRITICAL(&s_mux);
        guard_bind(&s_guard, r.rabbit);
        taskEXIT_CRITICAL(&s_mux);
        save_bound();
    }
    s_rabbit_rep = r;
    s_rabbit_run = 2;
    if (s_setup && s_ssid[0]) {
        if (r.end == V1SETUP_DONE)
            setup_cell(false, 0);               /* the rabbit's cell, for it to join */
        else
            s_setup_until = xTaskGetTickCount() + pdMS_TO_TICKS(SETUP_WINDOW_MS);   /* time to read why */
    }
    connect_house();
    if (r.end == V1SETUP_DONE && !s_ssid[0]) {
        rabbit_note(NULL, "the rabbit waits for the relay's cell: set the house network, the cell opens when it is joined");
    } else if (r.end == V1SETUP_DONE) {
        TickType_t t0 = xTaskGetTickCount();
        bool here = false;
        while (!here && xTaskGetTickCount() - t0 < pdMS_TO_TICKS(120000)) {
            vTaskDelay(pdMS_TO_TICKS(500));
            taskENTER_CRITICAL(&s_mux);
            here = s_guard.stations && !s_guard.setup && !memcmp(s_guard.present, r.rabbit, 6);
            taskEXIT_CRITICAL(&s_mux);
        }
        snprintf(l, sizeof l, here ? "the rabbit joined %s %lu s after its restart" : "the rabbit has not joined %s in %lu s",
                 s_cell, (unsigned long)((xTaskGetTickCount() - t0) * portTICK_PERIOD_MS / 1000));
        rabbit_note(NULL, l);
    }
    printf("rabbit set-up: %s\n", v1setup_end_name(r.end));
    vTaskDelete(NULL);
}

/* False when one is already running. */
static bool rabbit_start(void)
{
    if (s_rabbit_run == 1)
        return false;
    s_rabbit_log[0] = 0;
    s_rabbit_stop = false;
    s_rabbit_run = 1;
    if (xTaskCreate(rabbit_task, "rabbit", 8192, NULL, 4, NULL) != pdPASS) {
        s_rabbit_run = 0;
        return false;
    }
    return true;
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
    printf("relay %s: cell %s (%s), house %s (%s), Terrier %s (%d address%s), rabbit %s%s, "
           "%d dBm, %lu packets refused, %lu joins refused, up %lu s", RELAY_VERSION, s_cell,
           s_cellkey[0] ? "WPA2, v2" : "open, v1", s_ssid[0] ? s_ssid : "-", s_sta_up ? "up" : "down", s_host, addrs,
           addrs == 1 ? "" : "es", m, here ? " (here)" : "", s_tx_dbm, (unsigned long)dropped,
           (unsigned long)refused, (unsigned long)(xTaskGetTickCount() * portTICK_PERIOD_MS / 1000));
#if !BOARD_HAS_LIGHT
    /* No light on this board: what it would say, in words. */
    printf(", no light on a %s: %s", BOARD_NAME,
           panel_words(panel_state(s_sta_up, here, s_setup, s_rabbit_run == 1)));
#endif
    printf("\n");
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

/* The rabbit's cell changes kind: another rabbit's from now on (a v1's
 * open cell, or a v2's on WPA2), so the one bound is forgotten and the
 * next station within ten minutes is bound. Not forget(): from the page
 * that would put the phone off the set-up cell before it read the answer. */
static void set_cell(const char *key)
{
    snprintf(s_cellkey, sizeof s_cellkey, "%s", key);
    save_str("cellkey", s_cellkey);
    taskENTER_CRITICAL(&s_mux);
    guard_v2(&s_guard, s_cellkey[0] != 0);
    guard_unbind(&s_guard);
    taskEXIT_CRITICAL(&s_mux);
    s_pair_until = xTaskGetTickCount() + pdMS_TO_TICKS(PAIR_WINDOW_MS);
    save_bound();
    if (!s_setup) {                             /* else when the set-up cell closes */
        wifi_config_t ap = { 0 };
        esp_wifi_get_config(WIFI_IF_AP, &ap);
        cell_apply(s_cell, ap.ap.channel);      /* the cell restarts: whoever was on it is off */
    }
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
    } else if (sscanf(l, "cell %7s %64s", a, b) >= 1 && (!strcmp(a, "open") || !strcmp(a, "wpa2"))) {
        /* The option: "cell wpa2 KEY", a Nabaztag:tag's (a v1 cannot join
         * it); "cell open", back to a v1's. */
        if (!strcmp(a, "open")) {
            set_cell("");
            printf("rabbit's cell open (a Nabaztag v1's): the rabbit bound is forgotten\n");
        } else if (!guard_key_ok(b)) {
            printf("cell wpa2 KEY: the key is 8 to 63 characters, no space; nothing changed\n");
        } else {
            set_cell(b);
            printf("rabbit's cell on WPA2 (a Nabaztag:tag's only, a v1 cannot join it): the rabbit bound is forgotten\n");
        }
    } else if (!strncmp(l, "rabbit stop", 11)) {
        s_rabbit_stop = true;
    } else if (!strncmp(l, "rabbit", 6)) {
        /* Its telemetry follows on this line, "rabbit: ...", and ends with
         * "rabbit set-up: <how it ended>". */
        printf(rabbit_start() ? "rabbit set-up: started (its head held at power-on, belly blinking blue)\n"
                              : "rabbit set-up: already running\n");
    } else if (!strncmp(l, "forget", 6)) {
        forget();
    } else if (!strncmp(l, "status", 6)) {
        status_line();
    } else if (l[0]) {
        printf("wifi SSID [PASSWORD] | host NAME | tx DBM (2-20) | rabbit [stop] | forget | status | "
               "cell open | cell wpa2 KEY (a v2 only)\n");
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
    gpio_reset_pin(BOARD_LED_GPIO);
    gpio_set_direction(BOARD_LED_GPIO, GPIO_MODE_OUTPUT);
    gpio_reset_pin(BOARD_BOOT_GPIO);
    gpio_set_direction(BOARD_BOOT_GPIO, GPIO_MODE_INPUT);
    gpio_pullup_en(BOARD_BOOT_GPIO);
    int held = 0, t = 0;
    for (;;) {
        /* Steady: the rabbit is here. Slow blink: house joined, no rabbit.
         * Fast blink: no house network. Two quick blinks a second: the
         * set-up cell. Lit with a short wink: setting the rabbit up
         * (panel.c). On a board with no light the same goes to a pad for
         * an LED of one's own, and `status` says it in words (board.h). */
        bool on = panel_lit(panel_state(s_sta_up, s_guard.stations, s_setup, s_rabbit_run == 1), t);
        bool down = gpio_get_level(BOARD_BOOT_GPIO) == 0;
        if (!down && held >= 1 && held < 15) {   /* a short press, released */
            if (s_setup)
                rabbit_start();                  /* the set-up cell is up: the rabbit's turn */
            else
                setup_cell(true, SETUP_WINDOW_MS);
        }
        held = down ? held + 1 : 0;
        if (held == 30)                          /* held 3 s: the rabbit is forgotten */
            forget();
        if (s_rabbit_run == 1) {
            /* the cell stays as it is while the rabbit is being set up */
        } else if (s_setup && s_setup_until && xTaskGetTickCount() > s_setup_until) {
            setup_cell(false, 0);                /* ten minutes, unused or done */
        } else if (s_setup && !s_setup_until && s_sta_up) {
            setup_cell(false, 0);                /* first start, set over USB meanwhile */
        }
        gpio_set_level(BOARD_LED_GPIO, on ? BOARD_LED_LIT : !BOARD_LED_LIT);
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
    ESP_LOGI(TAG, "board %s: %s GPIO%d, BOOT on GPIO%d", BOARD_NAME,
             BOARD_HAS_LIGHT ? "its light on" : "no light of its own, an LED of yours on",
             BOARD_LED_GPIO, BOARD_BOOT_GPIO);
    status_line();
}
