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
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "esp_tls_private.h"            /* via_proxy: a handshake on a socket already open */
#include "lwip/sockets.h"
#include "bridge.h"
#include "kx.h"

struct request { unsigned gen; int tls, keyed; uint16_t port; char host[LINK_PAYLOAD]; };

static SemaphoreHandle_t lock;
static QueueHandle_t requests;
static unsigned gen;                    /* the connection asked for last */
static int state = LINK_RESET;
static esp_tls_t *tls;
static struct psk_conn *pc;             /* or this one, on the adoption key */
static bool local;                      /* this connection is answered here (the PIC's image: upd.c) */
static bool wrote;                      /* something was written on it already */
static uint8_t pending[1024];
static unsigned pending_len;
static const char *TAG = "conn";
static unsigned failures;               /* for the PIC's poll (main.c, h_tel) */

unsigned conn_failures(void) { return failures; }

/* The adoption key's state, the connection task's alone. */
static int refused;                     /* handshakes the Terrier refused, in a row */
static bool no_kx;                      /* this server has no kx.jsp: as before, until the next start */
static int64_t kx_next;                 /* no new exchange before (us since the start) */
static unsigned kx_wait = 30;           /* seconds, doubling to ten minutes */
static char terrier[LINK_PAYLOAD];      /* the server the key is for, once the PIC has named it */
static bool asked;                      /* it said the key's state since the start */
static int64_t ask_next;
#define ASK_EVERY_S 10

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

/* A plain request through the proxy names its server in full (RFC 9112,
 * 3.2.2: "GET http://host:port/path"), as Naboot's httprequest writes it;
 * the PIC wrote "GET /path". Set when such a connection opens, spent on the
 * request's first bytes. */
static char absolute[LINK_PAYLOAD + 24];

static int send_raw(const uint8_t *p, unsigned n)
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

static int send_all(const uint8_t *p, unsigned n)
{
  if(pc) return psk_write(pc, p, n);
  if(absolute[0]) {
    int r = 0;
    if(n > 4 && !memcmp(p, "GET /", 5)) {
      r = send_raw((const uint8_t *)"GET ", 4) || send_raw((const uint8_t *)absolute, (unsigned)strlen(absolute));
      p += 4; n -= 4;
    }
    absolute[0] = 0;
    if(r) return -1;
  }
  return send_raw(p, n);
}

static void drop(void)
{
  if(tls) { esp_tls_conn_destroy(tls); tls = NULL; }
  if(pc) { psk_close(pc); pc = NULL; }
  pending_len = 0;
  absolute[0] = 0;
}

/* The proxy set on the bridge's page (Naboot's rules, its review of
 * 2026-12-20): it carries only what is not the Terrier's. The exchange
 * (kx.c), the session on the key (psk.c), the key's state and the ring
 * (push.c) open their own connections and never come here; this is the
 * one path left, a server that has no kx.jsp. Plain: the request goes to
 * the proxy with its server named in full. TLS: a CONNECT tunnel, then the
 * handshake inside it, checked against the bundle as without a proxy, so
 * the proxy sees the name and the size of things, nothing else. */
static esp_tls_t *via_proxy(const struct request *r, esp_tls_cfg_t *cfg)
{
  esp_tls_cfg_t plain = { .timeout_ms = cfg->timeout_ms, .is_plain_tcp = true };
  esp_tls_t *t = esp_tls_init();
  char b[LINK_PAYLOAD + 96];
  int fd = -1, n = 0, k;
  if(!t) return NULL;
  if(!r->tls) {
    if(esp_tls_conn_new_sync(settings.proxy, (int)strlen(settings.proxy), settings.proxy_port, &plain, t) != 1) goto fail;
    return t;
  }
  if(esp_tls_plain_tcp_connect(settings.proxy, (int)strlen(settings.proxy), settings.proxy_port, &plain, t->error_handle, &fd) != ESP_OK) goto fail;
  k = snprintf(b, sizeof(b), "CONNECT %s:%u HTTP/1.1\r\nHost: %s:%u\r\n\r\n", r->host, r->port, r->host, r->port);
  if(send(fd, b, (size_t)k, 0) != k) goto fail;
  /* the proxy's answer, to its blank line: "HTTP/1.x 200" or no tunnel */
  for(;;) {
    k = recv(fd, b + n, 1, 0);
    if(k != 1 || n + 2 >= (int)sizeof(b)) goto fail;
    b[++n] = 0;
    if(n >= 4 && !memcmp(b + n - 4, "\r\n\r\n", 4)) break;
  }
  if(n < 12 || memcmp(b, "HTTP/1.", 7) || atoi(b + 9) != 200) { ESP_LOGW(TAG, "the proxy refuses the tunnel: %.12s", b); goto fail; }
  /* esp_tls from its second step: the socket is there (esp_tls.c,
   * esp_tls_low_level_conn, ESP_TLS_INIT's part done by hand) */
  mbedtls_net_init(&t->server_fd);
  t->is_tls = true;
  t->sockfd = fd; fd = -1;
  t->conn_state = ESP_TLS_CONNECTING;
  if(esp_tls_conn_new_sync(r->host, (int)strlen(r->host), r->port, cfg, t) == 1) return t;
fail:
  if(fd >= 0) close(fd);
  esp_tls_conn_destroy(t);
  return NULL;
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
  if(st == 0) { refused = 0; kx_wait = 30; asked = true; ask_next = esp_timer_get_time() + ASK_EVERY_S * 1000000LL; return; }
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
    else kx_refused(1);                 /* no key, and none to be had: the PIC is told */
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
  if(c) { refused = 0; kx_refused(0); }
  else if(why == PSK_REFUSED) {
    refused++;
    kx_refused(1);                      /* the colours of a refused key are not shown */
    ESP_LOGW(TAG, "the key was refused (%d in a row)", refused);
  }
  return c;
}

/* Between the PIC's connections and never beside one: two TLS sessions at
 * once is memory the chip need not spend. */
static bool idle(void)
{
  bool yes;
  xSemaphoreTake(lock, portMAX_DELAY);
  yes = state != LINK_OPEN && state != LINK_CONNECTING;
  xSemaphoreGive(lock);
  return yes;
}

/* A session on the key for the bridge's own questions (the key's state
 * and the serial number it had before, below; upd.c's orders): to the
 * Terrier the PIC named, between the PIC's connections. A handshake
 * refused counts as the PIC's do. */
struct psk_conn *conn_terrier(char host[LINK_PAYLOAD])
{
  struct psk_conn *c;
  uint8_t psk[32];
  char mac[13];
  int why;
  if(!kx_have() || no_kx || refused || !terrier[0] || wifi_state() != WIFI_UP || !idle()) return NULL;
  kx_mac(mac);
  kx_tls_psk(psk);
  c = psk_open(terrier, PSK_PORT, mac, psk, &why);
  memset(psk, 0, sizeof(psk));
  if(!c && why == PSK_REFUSED) { refused++; kx_refused(1); ESP_LOGW(TAG, "the key was refused (%d in a row)", refused); }
  if(c && host) strlcpy(host, terrier, LINK_PAYLOAD);
  return c;
}

/* One short request of the bridge's own inside such a session: `len`
 * bytes of buf out, the answer read to its end into buf. The HTTP status,
 * *body where the answer's body starts (NULL: none); ON_KEY_NONE: no
 * session (the PIC's connection is open, no network, the key refused);
 * -1: cut short. */
#define ON_KEY_NONE (-2)
static int on_key(char *buf, unsigned len, unsigned max, const char **body)
{
  struct psk_conn *c = conn_terrier(NULL);
  unsigned n = 0;
  int64_t end;
  int r;
  if(!c) return ON_KEY_NONE;
  if(psk_write(c, (const uint8_t *)buf, len)) { psk_close(c); return -1; }
  end = esp_timer_get_time() + 10 * 1000000LL;
  r = PSK_AGAIN;
  while(n + 1 < max && esp_timer_get_time() < end) {
    r = psk_read(c, (uint8_t *)buf + n, max - 1 - n);
    if(r > 0) n += (unsigned)r;
    else if(r == PSK_AGAIN) vTaskDelay(pdMS_TO_TICKS(20));
    else break;
  }
  psk_close(c);
  buf[n] = 0;
  if(r != 0 || n < 12 || memcmp(buf, "HTTP/1.", 7)) return -1;
  *body = strstr(buf, "\r\n\r\n");
  if(*body) *body += 4;
  return atoi(buf + 9);
}

/* Has the owner answered? Asked of the Terrier inside a session on the
 * key (../REBORN.md, 2): once after each start, then every ten seconds
 * while the key waits. The answer's body is "pending" or "confirmed"; a
 * rejected key is refused at the handshake instead, which the PIC's own
 * connections count. */
static void ask_state(void)
{
  char mac[13], buf[320];
  const char *body = NULL;
  int64_t now = esp_timer_get_time();
  int st;
  if(!kx_have() || no_kx || refused || !terrier[0] || now < ask_next || wifi_state() != WIFI_UP) return;
  if(asked && kx_state(NULL) != LINK_KEY_PENDING) return;
  ask_next = now + ASK_EVERY_S * 1000000LL;
  kx_mac(mac);
  st = snprintf(buf, sizeof(buf), "GET /vl/kx.jsp?m=%s&s=1&bv=" BRIDGE_VERSION " HTTP/1.0\r\nHost: %s\r\n"
                "User-Agent: nabaztag-v1-bridge/" BRIDGE_VERSION "\r\n\r\n", mac, terrier);
  st = on_key(buf, (unsigned)st, sizeof(buf), &body);
  if(st == ON_KEY_NONE) ask_next = now + 2 * 1000000LL;         /* busy, or no network: soon again */
  if(st < 0) return;                    /* cut short: asked again */
  asked = true;
  if(st != 200 || !body) { ESP_LOGW(TAG, "the key's state: HTTP %d", st); return; }
  if(!strcmp(body, "confirmed")) kx_confirmed(1);
  else if(!strcmp(body, "pending")) kx_confirmed(0);
  else ESP_LOGW(TAG, "the key's state: an answer that is neither pending nor confirmed");
}

/* The serial number changed on the page after a first exchange (kx.h,
 * kx_moved; ../REBORN.md, 6): once this one has a key, the Terrier is told
 * inside a session on it, with the proof that this bridge held the other.
 * On the poll's path, which is what the Terrier's core hands to its site;
 * "gone" or "kept" (an adopted or confirmed rabbit stays, and so does
 * anything the proof does not open). Any answer ends it: what the Terrier
 * kept it would keep again. No session, or a cut: said again in a minute. */
static int64_t moved_next;
#define MOVED_EVERY_S 60

static void tell_moved(void)
{
  char mac[13], old[13], tag[65], buf[320];
  const char *body = NULL;
  int64_t now = esp_timer_get_time();
  int st;
  if(!kx_have() || no_kx || refused || !terrier[0] || now < moved_next || wifi_state() != WIFI_UP) return;
  if(!kx_moved(old, tag) || !idle()) return;
  moved_next = now + MOVED_EVERY_S * 1000000LL;
  kx_mac(mac);
  st = snprintf(buf, sizeof(buf), "GET /vl/p3.jsp?m=%s&was=%s&wt=%s HTTP/1.0\r\nHost: %s\r\n"
                "User-Agent: nabaztag-v1-bridge/" BRIDGE_VERSION "\r\n\r\n", mac, old, tag, terrier);
  st = on_key(buf, (unsigned)st, sizeof(buf), &body);
  if(st < 0) return;
  ESP_LOGI(TAG, "told the Terrier this rabbit was %s: HTTP %d, %.8s; stack left %u B", old, st, body ? body : "",
           (unsigned)uxTaskGetStackHighWaterMark(NULL));
  kx_moved_told();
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
    if(xQueueReceive(requests, &r, pdMS_TO_TICKS(1000)) != pdTRUE) { ask_state(); tell_moved(); upd_tick(); continue; }
    if(r.gen != gen) continue;                        /* closed, or asked again, since */
    /* open_on_key may find that this server has no exchange at all */
    if(r.keyed && !no_kx) { strlcpy(terrier, r.host, sizeof(terrier)); p = open_on_key(r.host); }
    if(r.keyed && !no_kx) ok = p != NULL;
    else {
      if(r.tls) cfg.crt_bundle_attach = esp_crt_bundle_attach;
      else cfg.is_plain_tcp = true;
      if(settings.proxy[0]) {
        t = via_proxy(&r, &cfg);
        ok = t != NULL;
        ESP_LOGI(TAG, "%s:%u through the proxy %s:%u%s", r.host, r.port, settings.proxy, settings.proxy_port, ok ? "" : ": failed");
      } else {
        t = esp_tls_init();
        ok = t && esp_tls_conn_new_sync(r.host, (int)strlen(r.host), r.port, &cfg, t) == 1;
      }
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    if(r.gen != gen) { if(t) esp_tls_conn_destroy(t); if(p) psk_close(p); }
    else if(!ok) { if(t) esp_tls_conn_destroy(t); state = LINK_FAILED; failures++; ESP_LOGW(TAG, "%s:%u failed", r.host, r.port); }
    else {
      tls = t; pc = p;
      absolute[0] = 0;
      if(t && settings.proxy[0] && !r.tls) snprintf(absolute, sizeof(absolute), "http://%s:%u", r.host, r.port);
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
  local = wrote = false;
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
  /* The PIC's request for its own image never leaves the rabbit once it
   * told its key: the answer is the image this bridge checked, both
   * signatures, or none (upd.c; REBORN.md 6). The connection asked for is
   * given up. */
  if(!wrote && !local && (state == LINK_CONNECTING || state == LINK_OPEN) && upd_pic_local(p, n)) {
    gen++;
    drop();
    local = true;
    state = LINK_OPEN;
  }
  wrote = true;
  if(local) { xSemaphoreGive(lock); return 0; }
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
  if(st == LINK_OPEN && local) {
    if(upd_pic_read(p, max, n) && !*n) { local = false; state = LINK_RESET; st = LINK_EOF; }
  } else if(st == LINK_OPEN && pc) {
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
  local = false;
  state = LINK_RESET;
  xSemaphoreGive(lock);
}
