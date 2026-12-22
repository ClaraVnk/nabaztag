/*
 * conn.c -- the rabbit's one connection: inside TLS 1.3 on its adoption
 * key (kx.c, psk.c, ../REBORN.md) to a server that knows the exchange,
 * plain or TLS against the bundle to any other.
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
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "bridge.h"
#include "kx.h"

struct request { unsigned gen; int tls, keyed; uint16_t port; char host[LINK_PAYLOAD]; };

static SemaphoreHandle_t lock;
static QueueHandle_t requests;
static unsigned gen;                    /* the connection asked for last */
static int state = LINK_RESET;
static esp_tls_t *tls;
static struct psk_conn *pc;             /* or this one, on the adoption key */
static uint8_t pending[1024];
static unsigned pending_len;
static const char *TAG = "conn";

/* The adoption key's state, the connection task's alone. */
static int refused;                     /* handshakes the Terrier refused, in a row */
static bool no_kx;                      /* this server has no kx.jsp: as before, until the next start */
static int64_t kx_next;                 /* no new exchange before (us since the start) */
static unsigned kx_wait = 30;           /* seconds, doubling to ten minutes */

#ifdef KX_PROOF
/* The proof's warren (../emulator/tools/v1-reborn-kx-proof.sh): ports of
 * its own, its kx.jsp in the clear. */
#define KX_PORT   PROOF_HTTP_PORT
#define KX_TLS    0
#undef  PSK_PORT
#define PSK_PORT  PROOF_PSK_PORT
#else
/* kx.jsp is the one request somebody on the path must not answer: in TLS
 * against the bundle unless the owner unticked it on the page. */
#define KX_PORT   (settings.tls ? 443 : 80)
#define KX_TLS    settings.tls
#endif

static int send_all(const uint8_t *p, unsigned n)
{
  int tries = 0;
  if(pc) return psk_write(pc, p, n);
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
  if(pc) { psk_close(pc); pc = NULL; }
  pending_len = 0;
}

/* The exchange, when the rabbit has no key or the Terrier refused the one
 * it has three times in a row (its owner said the colours differ, or the
 * Terrier lost it). As the Karotz client: a Terrier that already holds a
 * key for this rabbit keeps it (409), whatever is asked, and a busy or
 * absent one is not asked every ten seconds. */
static void exchange(const char *host)
{
  int st;
  if(esp_timer_get_time() < kx_next) return;
  st = kx_exchange(host, KX_PORT, KX_TLS);
  if(st == 0) { refused = 0; kx_wait = 30; return; }
  if(st == 404 && !kx_have()) {
    ESP_LOGW(TAG, "%s has no key exchange: connections as before", host);
    no_kx = true;
    return;
  }
  if(st == 409) {
    /* Only the owner answering "no" to the colours frees the way. With a
     * key of its own the bridge tries it again: the three refusals may
     * have been a Terrier that was down. */
    ESP_LOGW(TAG, "the Terrier already holds a key for this rabbit%s", kx_have() ? "; keeping ours" : "");
    if(kx_have()) refused = 0;
    kx_next = esp_timer_get_time() + 600 * 1000000LL;
    return;
  }
  kx_next = esp_timer_get_time() + (kx_wait + esp_random() % 30) * 1000000LL;
  if(kx_wait < 600) kx_wait *= 2;
}

/* The connection on the adoption key, or NULL. A rabbit that has a key,
 * or could not get one from a server that gives them, never speaks in the
 * clear: the key would buy nothing. */
static struct psk_conn *open_on_key(const char *host)
{
  struct psk_conn *c;
  uint8_t psk[32];
  char mac[13];
  int why;
  if(!kx_have() || refused >= 3) exchange(host);
  if(no_kx || !kx_have()) return NULL;
  kx_mac(mac);
  kx_tls_psk(psk);
  c = psk_open(host, PSK_PORT, mac, psk, &why);
  memset(psk, 0, sizeof(psk));
  if(c) refused = 0;
  else if(why == PSK_REFUSED) { refused++; ESP_LOGW(TAG, "the key was refused (%d in a row)", refused); }
  return c;
}

static void conn_task(void *arg)
{
  struct request r;
  (void)arg;
  for(;;) {
    esp_tls_cfg_t cfg = { .timeout_ms = 10000 };
    esp_tls_t *t = NULL;
    struct psk_conn *p = NULL;
    int ok, fd;
    if(xQueueReceive(requests, &r, portMAX_DELAY) != pdTRUE) continue;
    if(r.gen != gen) continue;                        /* closed, or asked again, since */
    /* open_on_key may find that this server has no exchange at all */
    if(r.keyed && !no_kx) p = open_on_key(r.host);
    if(r.keyed && !no_kx) ok = p != NULL;
    else {
      if(r.tls) cfg.crt_bundle_attach = esp_crt_bundle_attach;
      else cfg.is_plain_tcp = true;
      t = esp_tls_init();
      ok = t && esp_tls_conn_new_sync(r.host, (int)strlen(r.host), r.port, &cfg, t) == 1;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    if(r.gen != gen) { if(t) esp_tls_conn_destroy(t); if(p) psk_close(p); }
    else if(!ok) { if(t) esp_tls_conn_destroy(t); state = LINK_FAILED; ESP_LOGW(TAG, "%s:%u failed", r.host, r.port); }
    else {
      tls = t; pc = p;
      if(t && esp_tls_get_conn_sockfd(t, &fd) == ESP_OK) fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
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
  /* Port 80 is the rabbit's server (its poll, its sounds, its own
   * updates): the connection the adoption key is for. */
  r.keyed = port == 80;
  r.port = (settings.tls && port == 80) ? 443 : port;
#ifdef KX_PROOF
  if(port == 80) r.port = PROOF_HTTP_PORT;           /* the proof's warren has ports of its own */
#endif
  strlcpy(r.host, host, sizeof(r.host));
  push_host(host);                      /* the Terrier the rabbit polls: its broker */
#ifdef BENCH
  /* On the bench the rabbit is the emulator's, its server the bench's
   * warren, whatever name the PIC asked for (logged on the page). */
  for(const char *c = "bench: the PIC asked for "; *c; c++) portal_log((uint8_t)*c);
  for(const char *c = host; *c; c++) portal_log((uint8_t)*c);
  portal_log('\n');
  strlcpy(r.host, BENCH_HOST, sizeof(r.host)); r.port = BENCH_PORT; r.tls = 0; r.keyed = 0;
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
  } else if(state == LINK_OPEN && (tls || pc)) {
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
  if(st == LINK_OPEN && pc) {
    r = psk_read(pc, p, max);
    if(r > 0) *n = (unsigned)r;
    else if(r == 0) { drop(); state = LINK_RESET; st = LINK_EOF; }
    else if(r != PSK_AGAIN) { drop(); state = LINK_RESET; st = LINK_RESET; }
  } else if(st == LINK_OPEN && tls) {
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
