/*
 * kx.c -- see kx.h. The Karotz client's exchange (its kx.c, client 0.1.25),
 * with the key in NVS instead of a file and the request made by esp_tls.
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

/* In NVS: the serial number the key was agreed for, the key, the colours.
 * A serial number changed on the page (the old card's, typed in) is
 * another rabbit for the Terrier: its key is not this one. */
struct kept { uint8_t sn[6], key[32], colors[5]; };

static int hkdf(uint8_t *out, size_t outlen, const char *salt, const uint8_t *ikm, size_t ikmlen,
                const uint8_t *info, size_t infolen)
{
  return mbedtls_hkdf(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (const uint8_t *)salt, strlen(salt),
                      ikm, ikmlen, info, infolen, out, outlen);
}

static int derive_hybrid(const uint8_t priv[32], const uint8_t rabbit_pub[32],
                         const uint8_t warren_pub[32], const uint8_t mlkem_secret[32],
                         const uint8_t *ek, size_t eklen, const uint8_t *ct, size_t ctlen,
                         struct kx_key *k)
{
  uint8_t ikm[64], info[6 + 64 + 64], okm[36], z = 0;
  unsigned bits;
  int i;
  crypto_scalarmult(ikm, priv, warren_pub);
  for(i = 0; i < 32; i++) z |= ikm[i];
  if(!z) return -1;                     /* a low-order point (RFC 7748 6.1) */
  memcpy(ikm + 32, mlkem_secret, 32);
  /* The transcript, as the Terrier's kx.py: both X25519 keys, the hashes
   * of the ML-KEM key and ciphertext, so neither half is another
   * exchange's. */
  memcpy(info, "nabkx2", 6);
  memcpy(info + 6, rabbit_pub, 32);
  memcpy(info + 38, warren_pub, 32);
  if(mbedtls_sha256(ek, eklen, info + 70, 0) || mbedtls_sha256(ct, ctlen, info + 102, 0)
     || hkdf(okm, sizeof(okm), "nabaztag adoption v2", ikm, sizeof(ikm), info, sizeof(info))) {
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
void kx_colors(uint8_t five[5]) { memcpy(five, key.colors, 5); }

void kx_mac(char mac[13])
{
  snprintf(mac, 13, "%02x%02x%02x%02x%02x%02x", settings.sn[0], settings.sn[1], settings.sn[2],
           settings.sn[3], settings.sn[4], settings.sn[5]);
}

void kx_load(void)
{
  struct kept k;
  size_t n = sizeof(k);
  nvs_handle_t h;
  memset(&key, 0, sizeof(key));
  if(nvs_open("kx", NVS_READONLY, &h) != ESP_OK) return;
  if(nvs_get_blob(h, "key", &k, &n) == ESP_OK && n == sizeof(k) && !memcmp(k.sn, settings.sn, 6)) {
    memcpy(key.key, k.key, 32);
    memcpy(key.colors, k.colors, 5);
    key.have = 1;
    ESP_LOGI(TAG, "a key is kept for this rabbit, colours %d%d%d%d%d", k.colors[0], k.colors[1],
             k.colors[2], k.colors[3], k.colors[4]);
  }
  memset(&k, 0, sizeof(k));
  nvs_close(h);
}

static int save(const struct kx_key *n)
{
  struct kept k;
  nvs_handle_t h;
  int ok;
  if(nvs_open("kx", NVS_READWRITE, &h) != ESP_OK) return -1;
  memcpy(k.sn, settings.sn, 6);
  memcpy(k.key, n->key, 32);
  memcpy(k.colors, n->colors, 5);
  ok = nvs_set_blob(h, "key", &k, sizeof(k)) == ESP_OK && nvs_commit(h) == ESP_OK;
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

/* One GET, HTTP/1.0, the whole answer into resp (NUL-ended). The status,
 * or -1; *body is where the answer's body starts. */
static int http_get(const char *host, uint16_t port, int tls, const char *req, char *resp, size_t max,
                    char **body, size_t *bodylen)
{
  esp_tls_cfg_t cfg = { .timeout_ms = 15000 };
  esp_tls_t *t = esp_tls_init();
  size_t n = 0, len = strlen(req);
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
  b = strstr(resp, "\r\n\r\n");
  if(n > 12 && !memcmp(resp, "HTTP/1.", 7) && b) {
    st = atoi(resp + 9);
    *body = b + 4;
    *bodylen = n - (size_t)(b + 4 - resp);
  }
  return st;
}

struct job { const char *host; uint16_t port; int tls, result; SemaphoreHandle_t done; };

#define REQ_MAX  (2 * KX_MLKEM_EK + 400)
#define RESP_MAX (2 * KX_MLKEM_CT + 1024)

static int exchange(const struct job *j)
{
  uint8_t priv[32], pub[32], warren[32], coins[64], ss[32];
  char hexpub[65], mac[13], *body = NULL;
  size_t bodylen = 0;
  struct kx_key n;
  int64_t t0 = esp_timer_get_time();
  int st, r, at;
  /* ek, dk, ct, the request and the answer: 10 KB, for the exchange only */
  uint8_t *ek = malloc(KX_MLKEM_EK + KX_MLKEM_DK + KX_MLKEM_CT + REQ_MAX + RESP_MAX);
  uint8_t *dk = ek + KX_MLKEM_EK, *ct = dk + KX_MLKEM_DK;
  char *req = (char *)ct + KX_MLKEM_CT, *resp = req + REQ_MAX;
  if(!ek) return -1;
  if(!can_save()) {
    ESP_LOGW(TAG, "nowhere to keep a key; not asking the Terrier");
    free(ek);
    return -1;
  }
  esp_fill_random(priv, 32);
  crypto_scalarmult_base(pub, priv);
  esp_fill_random(coins, sizeof(coins));
  r = mlkem_keypair_derand(ek, dk, coins);
  memset(coins, 0, sizeof(coins));
  if(r) { ESP_LOGW(TAG, "the ML-KEM key pair failed"); st = -1; goto out; }
  hex(hexpub, pub, 32);
  kx_mac(mac);
  at = snprintf(req, REQ_MAX, "GET /vl/kx.jsp?m=%s&p=%s&hw=" KX_HW "&e=", mac, hexpub);
  hex(req + at, ek, KX_MLKEM_EK);
  at += 2 * KX_MLKEM_EK;
  snprintf(req + at, REQ_MAX - (size_t)at, " HTTP/1.0\r\nHost: %s\r\nUser-Agent: nabaztag-v1-bridge/" BRIDGE_VERSION
           "\r\nConnection: close\r\n\r\n", j->host);
  ESP_LOGI(TAG, "X25519 and ML-KEM-768 key pairs made in %d ms, asking %s:%u%s",
           (int)((esp_timer_get_time() - t0) / 1000), j->host, j->port, j->tls ? " (TLS)" : "");
  st = http_get(j->host, j->port, j->tls, req, resp, RESP_MAX, &body, &bodylen);
  /* "<64 hex> <2176 hex>": the Terrier's X25519 key, then its ML-KEM
   * ciphertext. Without the ciphertext the exchange is refused rather
   * than done in X25519 alone. */
  if(st != 200 || bodylen < 64 + 1 + 2 * KX_MLKEM_CT || unhex(warren, body, 32) || body[64] != ' '
     || unhex(ct, body + 65, KX_MLKEM_CT)) {
    ESP_LOGW(TAG, "the exchange failed (HTTP %d, %u bytes)", st, (unsigned)bodylen);
    if(st == 200) st = -1;
    goto out;
  }
  r = mlkem_dec(ss, ct, dk);
  if(!r) r = derive_hybrid(priv, pub, warren, ss, ek, KX_MLKEM_EK, ct, KX_MLKEM_CT, &n);
  memset(ss, 0, sizeof(ss));
  /* Saved before it is used: the Terrier keeps this key from now on. */
  if(r || save(&n)) { ESP_LOGW(TAG, "the key could not be made or kept"); st = -1; goto out; }
  key = n;
  memset(&n, 0, sizeof(n));
  st = 0;
  ESP_LOGI(TAG, "hybrid key agreed in %d ms, colours %d%d%d%d%d -- waiting for the owner; stack left %u B",
           (int)((esp_timer_get_time() - t0) / 1000), key.colors[0], key.colors[1], key.colors[2],
           key.colors[3], key.colors[4], (unsigned)uxTaskGetStackHighWaterMark(NULL));
out:
  memset(priv, 0, sizeof(priv));
  memset(dk, 0, KX_MLKEM_DK);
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
