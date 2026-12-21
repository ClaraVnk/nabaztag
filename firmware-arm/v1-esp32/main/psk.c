/*
 * psk.c -- a connection to the Terrier's TLS port, proved by the adoption
 * key: TLS 1.3, an external PSK derived from the key (kx.c), the rabbit's
 * serial number as its identity, psk_dhe_ke alone (an X25519 share, so
 * what is recorded today is not read with the key tomorrow). No
 * certificate on that port: the key is the only proof, either way.
 *
 * The Karotz client's conn_tls_psk (its conn.c), on lwIP's sockets.
 * esp_tls is not used here: it has no way to ask for a TLS 1.3 PSK alone.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"
#include "psa/crypto.h"
#include "bridge.h"

struct psk_conn {
  int fd;
  mbedtls_ssl_context ssl;
  mbedtls_ssl_config conf;
};

static const char *TAG = "psk";
static mbedtls_entropy_context entropy;
static mbedtls_ctr_drbg_context drbg;
static int crypto_ready;

static int crypto_init(void)
{
  if(crypto_ready) return 0;
  mbedtls_entropy_init(&entropy);
  mbedtls_ctr_drbg_init(&drbg);
  if(psa_crypto_init() != PSA_SUCCESS
     || mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, (const uint8_t *)"v1-bridge", 9)) return -1;
  crypto_ready = 1;
  return 0;
}

static int tcp(const char *host, uint16_t port, int timeout_ms)
{
  struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *res = NULL;
  struct timeval tv = { timeout_ms / 1000, 0 };
  char ports[8];
  int fd;
  snprintf(ports, sizeof(ports), "%u", port);
  if(getaddrinfo(host, ports, &hints, &res) || !res) return -1;
  fd = socket(res->ai_family, res->ai_socktype, 0);
  if(fd >= 0) {
    /* the connection and the handshake wait this long at most */
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if(connect(fd, res->ai_addr, res->ai_addrlen)) { close(fd); fd = -1; }
  }
  freeaddrinfo(res);
  return fd;
}

static int bio_send(void *ctx, const unsigned char *buf, size_t len)
{
  int n = send(*(int *)ctx, buf, len, 0);
  if(n < 0) return errno == EAGAIN || errno == EWOULDBLOCK ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_NET_SEND_FAILED;
  return n;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len)
{
  int n = recv(*(int *)ctx, buf, len, 0);
  if(n < 0) return errno == EAGAIN || errno == EWOULDBLOCK ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_NET_RECV_FAILED;
  if(n == 0) return MBEDTLS_ERR_NET_CONN_RESET;
  return n;
}

struct psk_conn *psk_open(const char *host, uint16_t port, const char *identity, const uint8_t psk[32], int *why)
{
  struct psk_conn *c = calloc(1, sizeof(*c));
  int64_t t0 = esp_timer_get_time();
  int r = -1, tries = 0;
  *why = PSK_NETWORK;
  if(!c || crypto_init()) { free(c); return NULL; }
  c->fd = tcp(host, port, 15000);
  if(c->fd < 0) { ESP_LOGW(TAG, "%s:%u does not answer", host, port); free(c); return NULL; }
  mbedtls_ssl_init(&c->ssl);
  mbedtls_ssl_config_init(&c->conf);
  if(mbedtls_ssl_config_defaults(&c->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT)) goto fail;
  mbedtls_ssl_conf_rng(&c->conf, mbedtls_ctr_drbg_random, &drbg);
  mbedtls_ssl_conf_min_tls_version(&c->conf, MBEDTLS_SSL_VERSION_TLS1_3);
  mbedtls_ssl_conf_max_tls_version(&c->conf, MBEDTLS_SSL_VERSION_TLS1_3);
  mbedtls_ssl_conf_authmode(&c->conf, MBEDTLS_SSL_VERIFY_NONE);
  /* psk_dhe_ke alone: psk_ke has no forward secrecy (the Karotz client's
   * review, 2026-12-20), and is not even built here (sdkconfig.defaults). */
  mbedtls_ssl_conf_tls13_key_exchange_modes(&c->conf, MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_PSK_EPHEMERAL);
  if(mbedtls_ssl_conf_psk(&c->conf, psk, 32, (const uint8_t *)identity, strlen(identity))
     || mbedtls_ssl_setup(&c->ssl, &c->conf)) goto fail;
  mbedtls_ssl_set_bio(&c->ssl, &c->fd, bio_send, bio_recv, NULL);
  while((r = mbedtls_ssl_handshake(&c->ssl)) != 0) {
    char e[96];
    if((r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) && ++tries < 2) continue;
    mbedtls_strerror(r, e, sizeof(e));
    ESP_LOGW(TAG, "handshake failed after %d ms: -0x%04x %s", (int)((esp_timer_get_time() - t0) / 1000), (unsigned)-r, e);
    /* A network failure (timeout, reset, closed) is not a refusal of the
     * key: the caller counts refusals and, at three, asks for a new
     * exchange. A Terrier restarting must not count (the Karotz client's
     * review, 2026-12-20: every Karotz gave its key up). */
    if(r != MBEDTLS_ERR_NET_RECV_FAILED && r != MBEDTLS_ERR_NET_SEND_FAILED && r != MBEDTLS_ERR_NET_CONN_RESET
       && r != MBEDTLS_ERR_SSL_TIMEOUT && r != MBEDTLS_ERR_SSL_CONN_EOF && r != MBEDTLS_ERR_SSL_WANT_READ
       && r != MBEDTLS_ERR_SSL_WANT_WRITE) *why = PSK_REFUSED;
    goto fail;
  }
  ESP_LOGI(TAG, "%s, %s, identity %s, %d ms, heap low %u B", mbedtls_ssl_get_version(&c->ssl),
           mbedtls_ssl_get_ciphersuite(&c->ssl), identity, (int)((esp_timer_get_time() - t0) / 1000),
           (unsigned)esp_get_minimum_free_heap_size());
  /* From here a read never waits: the PIC asks again (conn.c). */
  fcntl(c->fd, F_SETFL, fcntl(c->fd, F_GETFL, 0) | O_NONBLOCK);
  *why = 0;
  return c;
fail:
  psk_close(c);
  return NULL;
}

int psk_write(struct psk_conn *c, const uint8_t *p, unsigned n)
{
  int tries = 0;
  while(n) {
    int r = mbedtls_ssl_write(&c->ssl, p, n);
    if(r > 0) { p += r; n -= (unsigned)r; continue; }
    if((r == MBEDTLS_ERR_SSL_WANT_WRITE || r == MBEDTLS_ERR_SSL_WANT_READ) && ++tries < 50) { vTaskDelay(1); continue; }
    return -1;
  }
  return 0;
}

/* Bytes read, 0 when the Terrier closed, PSK_AGAIN when there is nothing
 * yet, -1 when the connection broke. */
int psk_read(struct psk_conn *c, uint8_t *p, unsigned max)
{
  int r = mbedtls_ssl_read(&c->ssl, p, max);
  if(r > 0) return r;
  /* The end is the Terrier's close_notify and nothing else: a connection
   * cut short is broken, not finished, or whoever cuts it would end a
   * sound or an image where they please. */
  if(r == 0 || r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return 0;
  /* a record that held no data (a session ticket), or none yet */
  if(r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE
     || r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) return PSK_AGAIN;
  return -1;
}

void psk_close(struct psk_conn *c)
{
  if(!c) return;
  mbedtls_ssl_close_notify(&c->ssl);
  mbedtls_ssl_free(&c->ssl);
  mbedtls_ssl_config_free(&c->conf);
  close(c->fd);
  free(c);
}
