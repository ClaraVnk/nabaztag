/*
 * push.c -- the Terrier rings the rabbit: an MQTT session beside its polls.
 *
 * The PIC asks the Terrier every 10 s whether it has something for it (an
 * HTTP poll through conn.c): a sound waited up to 10 s, and the PIC cannot
 * hold a session of its own (about 4 KB of RAM, no TLS). The bridge can:
 * it keeps one MQTT session in TLS 1.3 with the Terrier's broker (the V4's,
 * port 8883), subscribed to v1/<sn>/ring. A ring carries nothing; the PIC,
 * which asks the bridge's state four times a second when idle, sees it in
 * the 'S' answer (link.c, flags) and polls at once. What it then receives
 * is the same poll answer as ever, so the Terrier's v1 code is unchanged
 * and a rabbit whose bridge has no session simply goes on polling (Clara,
 * 2026-12-21: "passer du polling au MQTT").
 *
 * The account: the bridge asks the Terrier for one (POST
 * /api/device/v1/claim with a code of its own, then /api/device/v1/token
 * until it is given), granted when the claim comes from the address the
 * rabbit polls from, or when the owner accepts it on the rabbit's page.
 * The token is the broker password; it allows v1/<sn>/ring in and
 * v1/<sn>/state out, nothing else. Refused by the broker (the owner forgot
 * the bridge on the page): the token is dropped and asked for again.
 *
 * The Terrier's name is the one the PIC connects to (conn_open), kept.
 */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "mqtt_client.h"
#include "nvs.h"
#include "bridge.h"

#define CLAIM_EVERY_S   5               /* the token asked for, as RFC 8628's interval */
#define CLAIM_FOR_S     (24 * 3600)     /* the claim's life on the Terrier (v1push.py) */
#define RETRY_S         600             /* refused: ask again in ten minutes */

static char host[96], host_new[96];
static volatile bool host_changed, rang, live, refused;
static char token[64], code[49], id[16];
static const char *TAG = "push";
static esp_mqtt_client_handle_t mq;

/* --- what the others call --------------------------------------------- */

/* conn.c, as the PIC opens: the Terrier's name, saved by the task. */
void push_host(const char *h)
{
  if(!h[0] || strlen(h) >= sizeof(host_new) || !strcmp(h, host)) return;
  strlcpy(host_new, h, sizeof(host_new));
  host_changed = true;
}

/* link.c's 'S': bit 0 rung since the last ask, bit 1 the session up. */
int push_flags(void)
{
  int f = (rang ? 1 : 0) | (live ? 2 : 0);
  rang = false;
  return f;
}

int push_stage(void)
{
  if(live) return PUSH_LIVE;
  if(!host[0]) return PUSH_NO_HOST;
  if(!token[0]) return code[0] ? PUSH_WAITS_OWNER : PUSH_NOT_ASKED;
  return PUSH_CONNECTING;
}

/* --- NVS -------------------------------------------------------------- */

static void get(nvs_handle_t h, const char *k, char *v, size_t n) { size_t l = n; if(nvs_get_str(h, k, v, &l) != ESP_OK) v[0] = 0; }

static void load(void)
{
  nvs_handle_t h;
  if(nvs_open("push", NVS_READONLY, &h) != ESP_OK) return;
  get(h, "host", host, sizeof(host));
  get(h, "token", token, sizeof(token));
  get(h, "code", code, sizeof(code));
  nvs_close(h);
}

static void save(const char *k, const char *v)
{
  nvs_handle_t h;
  if(nvs_open("push", NVS_READWRITE, &h) != ESP_OK) return;
  if(v[0]) nvs_set_str(h, k, v); else nvs_erase_key(h, k);
  nvs_commit(h);
  nvs_close(h);
}

/* --- the account ------------------------------------------------------ */

/* POST a JSON body to the Terrier; the answer's body in out. The HTTP
 * status, or -1 when nothing came back. */
static int post(const char *path, const char *body, char *out, int max)
{
  char url[160];
  int st = -1, n = 0, r;
  snprintf(url, sizeof(url), "https://%s%s", host, path);
  esp_http_client_config_t c = { .url = url, .method = HTTP_METHOD_POST, .timeout_ms = 10000,
                                 .crt_bundle_attach = esp_crt_bundle_attach };
  esp_http_client_handle_t h = esp_http_client_init(&c);
  if(!h) return -1;
  esp_http_client_set_header(h, "Content-Type", "application/json");
  if(esp_http_client_open(h, (int)strlen(body)) == ESP_OK
     && esp_http_client_write(h, body, (int)strlen(body)) == (int)strlen(body)) {
    esp_http_client_fetch_headers(h);
    st = esp_http_client_get_status_code(h);
    while(n < max - 1 && (r = esp_http_client_read(h, out + n, max - 1 - n)) > 0) n += r;
  }
  out[n] = 0;
  esp_http_client_cleanup(h);
  return st;
}

/* "key":"value" out of a small JSON answer we know the shape of. */
static bool field(const char *json, const char *key, char *v, size_t n)
{
  char k[32];
  const char *p, *e;
  snprintf(k, sizeof(k), "\"%s\"", key);
  if(!(p = strstr(json, k)) || !(p = strchr(p + strlen(k), '"'))) return false;
  if(!(e = strchr(++p, '"')) || (size_t)(e - p) >= n) return false;
  memcpy(v, p, (size_t)(e - p)); v[e - p] = 0;
  return true;
}

/* Until a token is in hand: claim, then ask. */
static void get_token(void)
{
  char body[160], ans[256], err[32] = "";
  int st;
  if(!code[0]) {
    uint8_t r[24];
    esp_fill_random(r, sizeof(r));
    for(int i = 0; i < 24; i++) sprintf(code + 2 * i, "%02x", r[i]);
    snprintf(body, sizeof(body), "{\"sn\":\"%s\",\"device_code\":\"%s\"}", id, code);
    st = post("/api/device/v1/claim", body, ans, sizeof(ans));
    if(st != 200) {
      ESP_LOGW(TAG, "claim: %d %s", st, ans);
      code[0] = 0;
      vTaskDelay(pdMS_TO_TICKS((st < 0 ? 30 : RETRY_S) * 1000));
      return;
    }
    save("code", code);
    ESP_LOGI(TAG, "claimed");
  }
  snprintf(body, sizeof(body), "{\"device_code\":\"%s\"}", code);
  st = post("/api/device/v1/token", body, ans, sizeof(ans));
  if(st == 200 && field(ans, "access_token", token, sizeof(token))) {
    save("token", token);
    code[0] = 0; save("code", "");
    ESP_LOGI(TAG, "token received");
    return;
  }
  if(st < 0) { vTaskDelay(pdMS_TO_TICKS(30000)); return; }
  if(field(ans, "error", err, sizeof(err)) && !strcmp(err, "authorization_pending")) {
    vTaskDelay(pdMS_TO_TICKS(CLAIM_EVERY_S * 1000));
    return;
  }
  if(!strcmp(err, "slow_down")) { vTaskDelay(pdMS_TO_TICKS(2 * CLAIM_EVERY_S * 1000)); return; }
  /* denied, expired, unknown: a new claim later */
  ESP_LOGW(TAG, "token: %d %s", st, ans);
  code[0] = 0; save("code", "");
  vTaskDelay(pdMS_TO_TICKS(RETRY_S * 1000));
}

/* --- the session ------------------------------------------------------ */

static void on_mqtt(void *arg, esp_event_base_t base, int32_t ev, void *data)
{
  esp_mqtt_event_handle_t e = data;
  char t[48];
  (void)arg; (void)base;
  switch(ev) {
    case MQTT_EVENT_CONNECTED:
      snprintf(t, sizeof(t), "v1/%s/ring", id);
      esp_mqtt_client_subscribe(mq, t, 1);
      snprintf(t, sizeof(t), "v1/%s/state", id);
      esp_mqtt_client_publish(mq, t, "1", 1, 1, 1);
      live = true;
      rang = true;                      /* what was rung while we were away */
      upd_rung();                       /* and what was asked of the bridge itself */
      ESP_LOGI(TAG, "live");
      break;
    case MQTT_EVENT_DISCONNECTED:
      live = false;
      break;
    case MQTT_EVENT_DATA:
      /* A ring still carries no order: 'b' only says the bridge itself has
       * something to ask (upd.c), and it asks inside a session on the
       * adoption key. The PIC polls as for any ring. */
      if(e->data_len > 0 && e->data[0] == 'b') upd_rung();
      rang = true;
      break;
    case MQTT_EVENT_ERROR:
      if(e->error_handle && e->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED
         && (e->error_handle->connect_return_code == MQTT_CONNECTION_REFUSE_BAD_USERNAME
             || e->error_handle->connect_return_code == MQTT_CONNECTION_REFUSE_NOT_AUTHORIZED))
        refused = true;
      break;
    default:
      break;
  }
}

static void start_session(void)
{
  static char uri[128], user[20], will[48];
  snprintf(uri, sizeof(uri), "mqtts://%s:8883", host);
  snprintf(user, sizeof(user), "v1-%s", id);
  snprintf(will, sizeof(will), "v1/%s/state", id);
  esp_mqtt_client_config_t c = {
    .broker = { .address.uri = uri, .verification.crt_bundle_attach = esp_crt_bundle_attach },
    .credentials = { .username = user, .client_id = user, .authentication.password = token },
    .session = { .keepalive = 60, .last_will = { .topic = will, .msg = "0", .msg_len = 1, .qos = 1, .retain = 1 } },
    .network = { .reconnect_timeout_ms = 10000 },
  };
  mq = esp_mqtt_client_init(&c);
  esp_mqtt_client_register_event(mq, ESP_EVENT_ANY_ID, on_mqtt, NULL);
  esp_mqtt_client_start(mq);
}

static void stop_session(void)
{
  if(!mq) return;
  esp_mqtt_client_destroy(mq);
  mq = NULL;
  live = false;
}

static void push_task(void *arg)
{
  (void)arg;
  load();
  snprintf(id, sizeof(id), "%02x%02x%02x%02x%02x%02x",
           settings.sn[0], settings.sn[1], settings.sn[2], settings.sn[3], settings.sn[4], settings.sn[5]);
  for(;;) {
    if(host_changed) {
      host_changed = false;
      stop_session();
      strlcpy(host, host_new, sizeof(host));
      save("host", host);
    }
    if(refused) {
      ESP_LOGW(TAG, "the broker refused the token: asked for anew");
      refused = false;
      stop_session();
      token[0] = 0; save("token", "");
      vTaskDelay(pdMS_TO_TICKS(RETRY_S * 1000));
      continue;
    }
    if(wifi_state() != WIFI_UP || !host[0]) { vTaskDelay(pdMS_TO_TICKS(1000)); continue; }
    if(!token[0]) { get_token(); continue; }
    if(!mq) start_session();
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

void push_start(void)
{
  xTaskCreate(push_task, "push", 8192, NULL, 4, NULL);
}
