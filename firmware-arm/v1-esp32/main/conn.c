/*
 * conn.c -- the rabbit's one connection, plain or TLS.
 *
 * The PIC opens, writes its request at once and then reads: the name is
 * resolved and the connection made by a task of its own, what the PIC
 * wrote meanwhile is kept and sent when the connection is up, and a read
 * never waits (LINK_CONNECTING, then LINK_OPEN with what there is).
 */
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_tls.h"
#include "bridge.h"

struct request { unsigned gen; int tls; uint16_t port; char host[LINK_PAYLOAD]; };

static SemaphoreHandle_t lock;
static QueueHandle_t requests;
static unsigned gen;                    /* the connection asked for last */
static int state = LINK_RESET;
static esp_tls_t *tls;
static uint8_t pending[1024];
static unsigned pending_len;
static const char *TAG = "conn";

static int send_all(const uint8_t *p, unsigned n)
{
  int tries = 0;
  while(n) {
    int r = esp_tls_conn_write(tls, p, n);
    if(r > 0) { p += r; n -= (unsigned)r; continue; }
    if((r == ESP_TLS_ERR_SSL_WANT_WRITE || r == ESP_TLS_ERR_SSL_WANT_READ || errno == EAGAIN) && ++tries < 50) { vTaskDelay(1); continue; }
    return -1;
  }
  return 0;
}

static void drop(void)
{
  if(tls) { esp_tls_conn_destroy(tls); tls = NULL; }
  pending_len = 0;
}

static void conn_task(void *arg)
{
  struct request r;
  (void)arg;
  for(;;) {
    esp_tls_cfg_t cfg = { .timeout_ms = 10000 };
    esp_tls_t *t;
    int ok, fd;
    if(xQueueReceive(requests, &r, portMAX_DELAY) != pdTRUE) continue;
    if(r.gen != gen) continue;                        /* closed, or asked again, since */
    if(r.tls) cfg.crt_bundle_attach = esp_crt_bundle_attach;
    else cfg.is_plain_tcp = true;
    t = esp_tls_init();
    ok = t && esp_tls_conn_new_sync(r.host, (int)strlen(r.host), r.port, &cfg, t) == 1;
    xSemaphoreTake(lock, portMAX_DELAY);
    if(r.gen != gen) { if(t) esp_tls_conn_destroy(t); }
    else if(!ok) { if(t) esp_tls_conn_destroy(t); state = LINK_FAILED; ESP_LOGW(TAG, "%s:%u failed", r.host, r.port); }
    else {
      tls = t;
      if(esp_tls_get_conn_sockfd(t, &fd) == ESP_OK) fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
      state = LINK_OPEN;
      if(pending_len && send_all(pending, pending_len)) { drop(); state = LINK_RESET; }
      pending_len = 0;
    }
    xSemaphoreGive(lock);
  }
}

void conn_start(void)
{
  lock = xSemaphoreCreateMutex();
  requests = xQueueCreate(2, sizeof(struct request));
  xTaskCreate(conn_task, "conn", 8192, NULL, 5, NULL);
}

void conn_open(int want_tls, uint16_t port, const char *host)
{
  static struct request r;
  xSemaphoreTake(lock, portMAX_DELAY);
  drop();
  r.gen = ++gen;
  /* The rabbit's firmware speaks HTTP on port 80; with "TLS" set on the
   * bridge's page the same request goes out as HTTPS on 443. */
  r.tls = want_tls || settings.tls;
  r.port = (settings.tls && port == 80) ? 443 : port;
  strlcpy(r.host, host, sizeof(r.host));
  push_host(host);                      /* the Terrier the rabbit polls: its broker */
#ifdef BENCH
  /* On the bench the rabbit is the emulator's, its server the bench's
   * warren, whatever name the PIC asked for (logged on the page). */
  for(const char *c = "bench: the PIC asked for "; *c; c++) portal_log((uint8_t)*c);
  for(const char *c = host; *c; c++) portal_log((uint8_t)*c);
  portal_log('\n');
  strlcpy(r.host, BENCH_HOST, sizeof(r.host)); r.port = BENCH_PORT; r.tls = 0;
#endif
  state = wifi_state() == WIFI_UP ? LINK_CONNECTING : LINK_NO_WIFI;
  if(state == LINK_CONNECTING && xQueueSend(requests, &r, 0) != pdTRUE) state = LINK_FAILED;
  xSemaphoreGive(lock);
}

int conn_write(const uint8_t *p, unsigned n)
{
  int st = 0;
  xSemaphoreTake(lock, portMAX_DELAY);
  if(state == LINK_CONNECTING) {
    if(pending_len + n <= sizeof(pending)) { memcpy(pending + pending_len, p, n); pending_len += n; }
    else st = LINK_FAILED;
  } else if(state == LINK_OPEN && tls) {
    if(send_all(p, n)) { drop(); state = LINK_RESET; st = LINK_RESET; }
  } else st = state;
  xSemaphoreGive(lock);
  return st;
}

int conn_read(uint8_t *p, unsigned max, unsigned *n)
{
  int st, r;
  *n = 0;
  xSemaphoreTake(lock, portMAX_DELAY);
  st = state;
  if(st == LINK_OPEN && tls) {
    r = esp_tls_conn_read(tls, p, max);
    if(r > 0) *n = (unsigned)r;
    else if(r == 0) { drop(); state = LINK_RESET; st = LINK_EOF; }
    else if(r != ESP_TLS_ERR_SSL_WANT_READ && r != ESP_TLS_ERR_SSL_WANT_WRITE && errno != EAGAIN && errno != EWOULDBLOCK) {
      drop(); state = LINK_RESET; st = LINK_RESET;
    }
  }
  xSemaphoreGive(lock);
  return st;
}

void conn_close(void)
{
  xSemaphoreTake(lock, portMAX_DELAY);
  gen++;
  drop();
  state = LINK_RESET;
  xSemaphoreGive(lock);
}
