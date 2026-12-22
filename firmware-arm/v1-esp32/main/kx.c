/*
 * kx.c -- see kx.h. Naboot's adoption v3 (kx_commit), with the Karotz
 * client's rules for keeping a key (its kx.c, client 0.1.25): the key in
 * NVS instead of a file, the requests made by esp_tls.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "mbedtls/hkdf.h"
#include "mbedtls/md.h"
#include "mbedtls/sha256.h"
#include "nvs.h"
#include "mlkem_native.h"
#include "tweetnacl.h"
#include "bridge.h"
#include "kx.h"

static const char *TAG = "kx";
static struct kx_key key;
static uint8_t confirmed, refused;      /* what the Terrier said of it */

/* In NVS: the serial number the key was agreed for, the key, the colours.
 * A serial number changed on the page (the old card's, typed in) is
 * another rabbit for the Terrier: its key is not this one. */
struct kept { uint8_t sn[6], key[32], colors[5]; };
/* "was": the key of the serial number before this one, never confirmed,
 * until the Terrier is told (kx_moved). Lazare's bridge adopted under its
 * own MAC, its owner typed the label's number a minute later, and the
 * first row stayed on the Terrier with a pending key (2026-12-22). */
static struct kept was;
static uint8_t was_have;

static void hex(char *out, const uint8_t *p, size_t n);

static int hkdf(uint8_t *out, size_t outlen, const char *salt, const uint8_t *ikm, size_t ikmlen,
                const uint8_t *info, size_t infolen)
{
  return mbedtls_hkdf(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (const uint8_t *)salt, strlen(salt),
                      ikm, ikmlen, info, infolen, out, outlen);
}

/* Adoption v3 (Naboot's kx_commit, ../docs/ADOPTION-KEY.md), the Terrier's
 * kx.derive_commit: both nonces of the commit-then-reveal in the info,
 * under a salt of its own. */
static int derive_commit(const uint8_t priv[32], const uint8_t rabbit_pub[32],
                         const uint8_t warren_pub[32], const uint8_t mlkem_secret[32],
                         const uint8_t *ek, const uint8_t *ct, const uint8_t rabbit_nonce[KX_NONCE],
                         const uint8_t warren_nonce[KX_NONCE], struct kx_key *k)
{
  uint8_t ikm[64], info[6 + 64 + 64 + 2 * KX_NONCE], okm[36], z = 0;
  unsigned bits;
  int i;
  crypto_scalarmult(ikm, priv, warren_pub);
  for(i = 0; i < 32; i++) z |= ikm[i];
  if(!z) return -1;                     /* a low-order point (RFC 7748 6.1) */
  memcpy(ikm + 32, mlkem_secret, 32);
  /* The transcript: both X25519 keys, the hashes of the ML-KEM key and
   * ciphertext, then the rabbit's nonce and the warren's. */
  memcpy(info, "nabkx3", 6);
  memcpy(info + 6, rabbit_pub, 32);
  memcpy(info + 38, warren_pub, 32);
  memcpy(info + 134, rabbit_nonce, KX_NONCE);
  memcpy(info + 134 + KX_NONCE, warren_nonce, KX_NONCE);
  if(mbedtls_sha256(ek, KX_MLKEM_EK, info + 70, 0) || mbedtls_sha256(ct, KX_MLKEM_CT, info + 102, 0)
     || hkdf(okm, sizeof(okm), "nabaztag adoption v3", ikm, sizeof(ikm), info, sizeof(info))) {
    memset(ikm, 0, sizeof(ikm));
    return -1;
  }
  memcpy(k->key, okm, 32);
  bits = (unsigned)okm[32] << 8 | okm[33];
  for(i = 0; i < 5; i++) k->colors[i] = (uint8_t)((bits >> (3 * (4 - i))) & 7);
  k->have = 1;
  memset(ikm, 0, sizeof(ikm));
  memset(okm, 0, sizeof(okm));
  return 0;
}

void kx_tls_psk(uint8_t psk[32])
{
  hkdf(psk, 32, "nabaztag tls v1", key.key, 32, (const uint8_t *)"nabtls psk", 10);
}

int  kx_have(void) { return key.have; }

int kx_state(uint8_t five[5])
{
  if(five && key.have) memcpy(five, key.colors, 5);
  if(refused) return LINK_KEY_REFUSED;
  if(!key.have) return LINK_KEY_NONE;
  return confirmed ? LINK_KEY_CONFIRMED : LINK_KEY_PENDING;
}

void kx_refused(int yes) { refused = yes != 0; }

void kx_confirmed(int yes)
{
  nvs_handle_t h;
  if((yes != 0) == confirmed) return;
  confirmed = yes != 0;
  ESP_LOGI(TAG, "the Terrier says the key is %s", confirmed ? "confirmed" : "pending");
  if(nvs_open("kx", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_u8(h, "ok", confirmed);
  nvs_commit(h);
  nvs_close(h);
}
void kx_colors(uint8_t five[5]) { memcpy(five, key.colors, 5); }

void kx_mac(char mac[13])
{
  snprintf(mac, 13, "%02x%02x%02x%02x%02x%02x", settings.sn[0], settings.sn[1], settings.sn[2],
           settings.sn[3], settings.sn[4], settings.sn[5]);
}

int kx_moved(char old[13], char tag[65])
{
  uint8_t msg[11 + 12], sum[32];
  if(!was_have) return 0;
  if(!memcmp(was.sn, settings.sn, 6)) { kx_moved_told(); return 0; }   /* typed back: it is this rabbit */
  memcpy(msg, "nabv1 moved", 11);
  memcpy(msg + 11, was.sn, 6);
  memcpy(msg + 17, settings.sn, 6);
  if(mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), was.key, 32, msg, sizeof(msg), sum)) return 0;
  hex(old, was.sn, 6);
  hex(tag, sum, 32);
  return 1;
}

void kx_moved_told(void)
{
  nvs_handle_t h;
  memset(&was, 0, sizeof(was));
  was_have = 0;
  if(nvs_open("kx", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_erase_key(h, "was");
  nvs_commit(h);
  nvs_close(h);
}

void kx_load(void)
{
  struct kept k;
  size_t n = sizeof(k);
  nvs_handle_t h;
  memset(&key, 0, sizeof(key));
  memset(&was, 0, sizeof(was));
  confirmed = refused = was_have = 0;
  if(nvs_open("kx", NVS_READONLY, &h) != ESP_OK) return;
  if(nvs_get_blob(h, "was", &was, &n) == ESP_OK && n == sizeof(was)) was_have = 1;
  n = sizeof(k);
  if(nvs_get_blob(h, "key", &k, &n) == ESP_OK && n == sizeof(k) && !memcmp(k.sn, settings.sn, 6)) {
    memcpy(key.key, k.key, 32);
    memcpy(key.colors, k.colors, 5);
    key.have = 1;
    if(nvs_get_u8(h, "ok", &confirmed) != ESP_OK) confirmed = 0;
    ESP_LOGI(TAG, "a key is kept for this rabbit, colours %d%d%d%d%d, %s", k.colors[0], k.colors[1],
             k.colors[2], k.colors[3], k.colors[4], confirmed ? "confirmed" : "pending");
  }
  memset(&k, 0, sizeof(k));
  nvs_close(h);
}

static int save(const struct kx_key *n)
{
  struct kept k;
  size_t len = sizeof(k);
  uint8_t sure = 0;
  nvs_handle_t h;
  int ok;
  if(nvs_open("kx", NVS_READWRITE, &h) != ESP_OK) return -1;
  /* The key this one replaces was another serial number's, and its owner
   * never confirmed it: kept apart, for the Terrier to be told (kx_moved).
   * A confirmed one is somebody's rabbit there, and stays. */
  if(nvs_get_blob(h, "key", &k, &len) == ESP_OK && len == sizeof(k) && memcmp(k.sn, settings.sn, 6)
     && (nvs_get_u8(h, "ok", &sure) != ESP_OK || !sure) && nvs_set_blob(h, "was", &k, sizeof(k)) == ESP_OK) {
    was = k;
    was_have = 1;
  }
  memcpy(k.sn, settings.sn, 6);
  memcpy(k.key, n->key, 32);
  memcpy(k.colors, n->colors, 5);
  /* a new key is nobody's yet: its owner has the colours to compare */
  ok = nvs_set_u8(h, "ok", 0) == ESP_OK && nvs_set_blob(h, "key", &k, sizeof(k)) == ESP_OK && nvs_commit(h) == ESP_OK;
  memset(&k, 0, sizeof(k));
  nvs_close(h);
  return ok ? 0 : -1;
}

/* A key the Terrier keeps and the bridge cannot save locks the rabbit out:
 * every later exchange is refused (409). The Karotz client once asked
 * first and found nowhere to save (nabaztag#167, 2026-11-15); so the place
 * is tried before the Terrier is asked. */
static int can_save(void)
{
  nvs_handle_t h;
  int ok;
  if(nvs_open("kx", NVS_READWRITE, &h) != ESP_OK) return 0;
  ok = nvs_set_u8(h, "probe", 1) == ESP_OK && nvs_commit(h) == ESP_OK;
  nvs_close(h);
  return ok;
}

static void hex(char *out, const uint8_t *p, size_t n)
{
  static const char d[] = "0123456789abcdef";
  while(n--) { *out++ = d[*p >> 4]; *out++ = d[*p++ & 15]; }
  *out = 0;
}

static int unhex(uint8_t *out, const char *s, size_t n)
{
  while(n--) {
    int v = 0, i;
    for(i = 0; i < 2; i++, s++) {
      if(*s >= '0' && *s <= '9') v = v << 4 | (*s - '0');
      else if(*s >= 'a' && *s <= 'f') v = v << 4 | (*s - 'a' + 10);
      else if(*s >= 'A' && *s <= 'F') v = v << 4 | (*s - 'A' + 10);
      else return -1;
    }
    *out++ = (uint8_t)v;
  }
  return 0;
}

/* One request, HTTP/1.0, the whole answer into resp (NUL-ended). The
 * status, or -1; *body is where the answer's body starts. */
static int http(const char *host, uint16_t port, int tls, const char *req, size_t len, char *resp, size_t max,
                char **body, size_t *bodylen)
{
  esp_tls_cfg_t cfg = { .timeout_ms = 15000 };
  esp_tls_t *t = esp_tls_init();
  size_t n = 0;
  int st = -1, r;
  char *b;
  if(tls) cfg.crt_bundle_attach = esp_crt_bundle_attach;
  else cfg.is_plain_tcp = true;
  if(!t || esp_tls_conn_new_sync(host, (int)strlen(host), port, &cfg, t) != 1) {
    if(t) esp_tls_conn_destroy(t);
    return -1;
  }
  while(len) {
    r = esp_tls_conn_write(t, req, len);
    if(r == ESP_TLS_ERR_SSL_WANT_READ || r == ESP_TLS_ERR_SSL_WANT_WRITE) continue;
    if(r <= 0) { esp_tls_conn_destroy(t); return -1; }
    req += r; len -= (size_t)r;
  }
  while(n + 1 < max) {
    r = esp_tls_conn_read(t, resp + n, max - 1 - n);
    if(r == ESP_TLS_ERR_SSL_WANT_READ || r == ESP_TLS_ERR_SSL_WANT_WRITE) continue;
    if(r <= 0) break;
    n += (size_t)r;
  }
  esp_tls_conn_destroy(t);
  resp[n] = 0;
  b = strstr(resp, "\r\n\r\n");         /* the headers are text; the body may not be */
  if(n > 12 && !memcmp(resp, "HTTP/1.", 7) && b) {
    st = atoi(resp + 9);
    *body = b + 4;
    *bodylen = n - (size_t)(b + 4 - resp);
  }
  return st;
}

struct job { const char *host; uint16_t port; int tls, result; SemaphoreHandle_t done; };

/* The offer: the Terrier's X25519 key in hex, its ML-KEM key, its commitment. */
#define OFFER    (64 + KX_MLKEM_EK + 32)
#define REQ_MAX  (400 + KX_MLKEM_CT + KX_NONCE)
#define RESP_MAX (OFFER + 1024)

/* Adoption v3, as a Naboot with kx_commit runs it against the Terrier's
 * kx.jsp (its protocol.py, _kx_offer_mlkem and _serve_kx_ct):
 *
 *   GET  kx.jsp?m=<mac>&p=<X25519, 64 hex>&v=3&hw=v1reborn
 *        <- the Terrier's X25519 key (64 hex), its ML-KEM-768 key (1184
 *           raw), C = SHA-256("nabkx3 commit" || Nw) (32 raw)
 *   POST kx.jsp?m=<mac>&c=3, the ciphertext || Nr (1120 raw)
 *        <- "ok" || Nw
 *
 * The Terrier commits to its nonce before it sees ours, and has our
 * ciphertext and nonce before it reveals its own: whoever sits in the
 * middle chooses last on neither side, so cannot grind an answer until
 * the two sets of colours agree (v2 let them, in 32,768 tries on
 * average). Only an answer with a commitment is taken, and only the
 * committed nonce: no way down to v2. */
static int exchange(const struct job *j)
{
  uint8_t priv[32], pub[32], warren[32], coins[32], ss[32], commit[32], nr[KX_NONCE], sum[32];
  char hexpub[65], mac[13], *body = NULL;
  size_t bodylen = 0;
  struct kx_key n;
  int64_t t0 = esp_timer_get_time();
  int st, r, at, i;
  /* the Terrier's ML-KEM key, our ciphertext, a request and an answer: 5 KB,
   * for the exchange only */
  uint8_t *ek = malloc(KX_MLKEM_EK + KX_MLKEM_CT + REQ_MAX + RESP_MAX);
  uint8_t *ct = ek + KX_MLKEM_EK;
  char *req = (char *)ct + KX_MLKEM_CT, *resp = req + REQ_MAX;
  if(!ek) return -1;
  if(!can_save()) {
    ESP_LOGW(TAG, "nowhere to keep a key; not asking the Terrier");
    free(ek);
    return -1;
  }
  esp_fill_random(priv, 32);
  crypto_scalarmult_base(pub, priv);
  hex(hexpub, pub, 32);
  kx_mac(mac);
  at = snprintf(req, REQ_MAX, "GET /vl/kx.jsp?m=%s&p=%s&v=3&hw=" KX_HW " HTTP/1.0\r\nHost: %s\r\n"
                "User-Agent: nabaztag-v1-bridge/" BRIDGE_VERSION "\r\nConnection: close\r\n\r\n",
                mac, hexpub, j->host);
  ESP_LOGI(TAG, "asking %s:%u%s for adoption v3", j->host, j->port, j->tls ? " (TLS)" : "");
  st = http(j->host, j->port, j->tls, req, (size_t)at, resp, RESP_MAX, &body, &bodylen);
  /* Exactly the three parts. 64 digits alone (v1), or with the ML-KEM key
   * and no commitment (v2), is a warren that does not speak v3 or somebody
   * who would rather we did not: refused. */
  if(st != 200 || bodylen != OFFER || unhex(warren, body, 32)) {
    ESP_LOGW(TAG, "no adoption v3 offer (HTTP %d, %u bytes)", st, (unsigned)bodylen);
    if(st == 200) st = -1;
    goto out;
  }
  memcpy(ek, body + 64, KX_MLKEM_EK);
  memcpy(commit, body + 64 + KX_MLKEM_EK, 32);
  esp_fill_random(coins, sizeof(coins));
  esp_fill_random(nr, sizeof(nr));
  r = mlkem_enc_derand(ct, ss, ek, coins);      /* refuses a key that fails FIPS 203's modulus check */
  memset(coins, 0, sizeof(coins));
  if(r) { ESP_LOGW(TAG, "the Terrier's ML-KEM key is unusable"); st = -1; goto out; }
  at = snprintf(req, REQ_MAX, "POST /vl/kx.jsp?m=%s&c=3 HTTP/1.0\r\nHost: %s\r\n"
                "User-Agent: nabaztag-v1-bridge/" BRIDGE_VERSION "\r\nContent-Type: application/octet-stream\r\n"
                "Content-Length: %d\r\nConnection: close\r\n\r\n", mac, j->host, KX_MLKEM_CT + KX_NONCE);
  memcpy(req + at, ct, KX_MLKEM_CT);
  memcpy(req + at + KX_MLKEM_CT, nr, KX_NONCE);
  st = http(j->host, j->port, j->tls, req, (size_t)at + KX_MLKEM_CT + KX_NONCE, resp, RESP_MAX, &body, &bodylen);
  if(st != 200 || bodylen != 2 + KX_NONCE || memcmp(body, "ok", 2)) {
    ESP_LOGW(TAG, "the ciphertext was not taken (HTTP %d, %u bytes)", st, (unsigned)bodylen);
    st = -1;
    goto out;
  }
  /* The reveal against the commitment: another nonce is another's answer. */
  memcpy(resp, "nabkx3 commit", 13);
  memmove(resp + 13, body + 2, KX_NONCE);
  r = mbedtls_sha256((const uint8_t *)resp, 13 + KX_NONCE, sum, 0);
  for(i = 0; i < 32; i++) r |= sum[i] ^ commit[i];
  if(r) { ESP_LOGW(TAG, "the Terrier revealed a nonce it had not committed to: no key"); st = -1; goto out; }
  r = derive_commit(priv, pub, warren, ss, ek, ct, nr, (const uint8_t *)resp + 13, &n);
  /* Saved before it is used: the Terrier keeps this key from now on. */
  if(r || save(&n)) { ESP_LOGW(TAG, "the key could not be made or kept"); st = -1; goto out; }
  key = n;
  confirmed = refused = 0;
  memset(&n, 0, sizeof(n));
  st = 0;
  ESP_LOGI(TAG, "hybrid key agreed (adoption v3, committed) in %d ms, colours %d%d%d%d%d -- waiting for the owner; stack left %u B",
           (int)((esp_timer_get_time() - t0) / 1000), key.colors[0], key.colors[1], key.colors[2],
           key.colors[3], key.colors[4], (unsigned)uxTaskGetStackHighWaterMark(NULL));
out:
  memset(priv, 0, sizeof(priv));
  memset(ss, 0, sizeof(ss));
  free(ek);
  return st;
}

static void task(void *arg)
{
  struct job *j = arg;
  j->result = exchange(j);
  xSemaphoreGive(j->done);
  vTaskDelete(NULL);
}

int kx_exchange(const char *host, uint16_t port, int tls)
{
  struct job j = { host, port, tls, -1, xSemaphoreCreateBinary() };
  if(!j.done || xTaskCreate(task, "kx", KX_STACK, &j, 5, NULL) != pdPASS) {
    ESP_LOGW(TAG, "no room for the exchange");
    if(j.done) vSemaphoreDelete(j.done);
    return -1;
  }
  xSemaphoreTake(j.done, portMAX_DELAY);
  vSemaphoreDelete(j.done);
  return j.result;
}
