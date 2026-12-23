/*
 * upd.c -- what the Terrier asks of the bridge itself: an update, a
 * restart, each on its owner's click on the rabbit's page; and the PIC's
 * own image, checked here before the PIC is given it (../REBORN.md, 6).
 *
 * Until 2026-12-22 the bridge took its own firmware from its page only
 * (portal.c: a file chosen by somebody on the house's network), nothing
 * restarted a v1 but pulling its plug, and the PIC's images were vouched for
 * by a key per rabbit that somebody typed on the Terrier's host
 * (Clara: "mettre à jour le PIC, le pont, et le redémarrer depuis la page").
 *
 * The bridge asks; the Terrier never pushes. Inside a session on the
 * adoption key (psk.c), to the path the PIC fetches its own image from, so
 * the Terrier's core has nothing new to learn:
 *
 *   GET /vl/v1/fw?sn=<mac>&bo=<our version>[&bf=<version>.<why>]
 *                         [&pb=<the PIC's board>][&ph=<version>][&pf=<version>.<why>]
 *       "none", "restart", "update <version> <bytes>" or "pic <version> <bytes>"
 *   GET /vl/v1/fw?sn=<mac>&bi=<version>
 *       that signed image (tools/sign-bridge.py), into ota.c: the two
 *       signatures decide, not who answered
 *   GET /vl/v1/fw?sn=<mac>&pi=<version>&pb=<board>
 *       the PIC's signed image (below)
 *
 * Asked 20 s after the Wi-Fi is up, when the Terrier's ring says so
 * (push.c: a ring whose payload starts with 'b'), and every ten minutes: a
 * bridge whose ring is down still learns of its owner's click. Only once
 * the adoption key is confirmed: a pending key proves which rabbit talks,
 * not that nobody stood in the middle of its exchange.
 *
 * An update that failed is said in the next question (bf=: 1 the download,
 * 2 a signature, 3 not an image of the bridge, 4 it did not start and the
 * bootloader came back to this one) and not fetched again until the next
 * start; the Terrier withdraws it. An older version is taken as a newer
 * one: nothing here forbids going back (Clara: no anti-rollback).
 *
 * The PIC's own image (Clara, 2026-12-22: "signé comme le pont, deux
 * clés, pas la clé HMAC par lapin"). A PIC18 cannot check either
 * signature: its loader fills its 8 KB boot block (8,144 B of 8,192) with SHA-256
 * and HMAC alone, the whole chip has 3,968 B of RAM where one ML-DSA-65
 * signature is 3,309 B and its public key 1,952 B, and only a PICkit
 * rewrites that loader. So the bridge checks for it:
 *   - the Terrier says "pic <version> <bytes>"; the bridge fetches
 *     pi=<version>&pb=<board>, the release's file: "NBS1", the length, an
 *     Ed25519 and an ML-DSA-65 signature of SIG_DOMAIN_PIC + the image's
 *     SHA-256, by the PIC's own pair of keys (sig.c: not the bridge's,
 *     since 2026-12-23), then the image; checks both, and that the image says this board and that
 *     version; keeps it in RAM, and says so (ph=<version>), or why not
 *     (pf=<version>.<why>, as bf=);
 *   - the PIC's loader takes an image only under the HMAC of the key in
 *     its EEPROM (v1-native/DESIGN.md 7), which nothing outside the rabbit
 *     needs any more: the PIC tells it to the bridge at each start ('K',
 *     link.c; RAM only here), and the bridge makes that HMAC for the image
 *     it checked. From then on the PIC's request for its image
 *     (GET /vl/v1/fw?) is answered here and never forwarded (conn.c): no
 *     server, the Terrier included, can hand this PIC an image.
 * A PIC that told no key is an older build: its request goes out as
 * before, to a Terrier that holds its key or to nothing.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "mbedtls/md.h"
#include "mbedtls/sha256.h"
#include "nvs.h"
#include "bridge.h"
#include "kx.h"
#include "freertos/semphr.h"

#ifdef KX_PROOF
#define ASK_EVERY_S     15              /* the proof does not wait ten minutes */
#define ASK_FIRST_S     5
#else
#define ASK_EVERY_S     600
#define ASK_FIRST_S     20
#endif
#define ANSWER_S        15              /* an answer's bytes stop this long: given up */
#define ORDERS_MAX      3               /* orders taken in one go (the PIC's image, then what follows) */
#define PIC_MAX         (96 * 1024)     /* the larger board's flash; an application is less */
enum { WHY_DOWNLOAD = 1, WHY_SIGNATURE, WHY_IMAGE, WHY_ROLLED_BACK };

static const char *TAG = "upd";
static volatile bool rung;
static int64_t next_us = -1, hold_us;  /* the next question; none before (after one that got no answer) */
static char failed[16];                 /* the version that failed, "" none */
static int  failed_why;
static volatile bool pic_have;
static uint8_t pic_board, pic_key[32];
/* The PIC's image, checked: under pic_lock (the link's task reads it, the
 * connection's task replaces it). */
static SemaphoreHandle_t pic_lock;
static uint8_t *pic_blob, *pic_img;     /* what malloc gave; the image inside it */
static unsigned pic_len, pic_ver;       /* pic_ver 0: none held */
static uint8_t pic_head[64];            /* the loader's: 12 bytes of header, the HMAC */
static bool pic_served;                 /* the PIC read it to its end */
static unsigned pic_failed;             /* the version that failed, 0 none */
static int pic_failed_why;
static char loc_hdr[96];                /* the answer being read by the PIC */
static unsigned loc_hdr_len, loc_off;
static bool loc_have;

static void pic_drop(void)
{
  free(pic_blob);
  pic_blob = pic_img = NULL;
  pic_len = pic_ver = 0;
  pic_served = false;
  memset(pic_head, 0, sizeof(pic_head));
}

void upd_rung(void) { rung = true; }

void upd_pickey(uint8_t board, const uint8_t key[32])
{
  /* the link's task; read by the connection's after pic_have */
  /* The PIC starts again after it read its image: taken or refused by
   * its loader, the copy here has served. */
  if(pic_lock) {
    xSemaphoreTake(pic_lock, portMAX_DELAY);
    if(pic_served) { pic_drop(); rung = true; }
    xSemaphoreGive(pic_lock);
  }
  if(pic_have && board == pic_board && !memcmp(key, pic_key, 32)) return;
  pic_have = false;
  pic_board = board;
  memcpy(pic_key, key, 32);
  pic_have = true;
  rung = true;                          /* an image may be waiting for this PIC */
  ESP_LOGI(TAG, "the PIC (board %02x) gave its image key", board);
}

/* What was tried last, kept across the restart: the version that runs
 * after it says whether it took. */
static void tried_set(const char *v)
{
  nvs_handle_t h;
  if(nvs_open("upd", NVS_READWRITE, &h) != ESP_OK) return;
  if(v[0]) nvs_set_str(h, "tried", v); else nvs_erase_key(h, "tried");
  nvs_commit(h);
  nvs_close(h);
}

void upd_start(void)
{
  nvs_handle_t h;
  pic_lock = xSemaphoreCreateMutex();
  char v[16] = "";
  size_t n = sizeof(v);
  if(nvs_open("upd", NVS_READONLY, &h) != ESP_OK) return;
  if(nvs_get_str(h, "tried", v, &n) != ESP_OK) v[0] = 0;
  nvs_close(h);
  /* the version tried runs: said once it has run its 30 s (upd_valid) */
  if(!v[0] || !strcmp(v, BRIDGE_VERSION)) return;
  ESP_LOGW(TAG, "the update to %s did not start: back on " BRIDGE_VERSION, v);
  strlcpy(failed, v, sizeof(failed));
  failed_why = WHY_ROLLED_BACK;
  tried_set("");
}

/* main.c, when the image is marked as good: until then a restart gives
 * the bootloader the old one back, and upd_start says so. */
void upd_valid(void)
{
  nvs_handle_t h;
  char v[16] = "";
  size_t n = sizeof(v);
  if(nvs_open("upd", NVS_READONLY, &h) != ESP_OK) return;
  if(nvs_get_str(h, "tried", v, &n) != ESP_OK) v[0] = 0;
  nvs_close(h);
  if(strcmp(v, BRIDGE_VERSION)) return;       /* none tried, or one taken that waits for the restart */
  ESP_LOGI(TAG, "the update to %s took", v);
  tried_set("");
}

/* --- one request inside a session on the key --------------------------- */

struct req { struct psk_conn *c; int64_t t0; unsigned got; };

/* ota.c's reader: bytes as they come, 0 when none yet, -1 when the
 * session broke, ended early or went silent. */
static int rd(void *ctx, char *buf, size_t n)
{
  struct req *q = ctx;
  int64_t end = esp_timer_get_time() + ANSWER_S * 1000000LL;
  for(;;) {
    int r = psk_read(q->c, (uint8_t *)buf, (unsigned)n);
    if(r > 0) { q->got += (unsigned)r; return r; }
    if(r != PSK_AGAIN || esp_timer_get_time() > end) return -1;
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

/* The request sent and the answer's head read: the HTTP status, its
 * Content-Length in *len (-1: none said); -1 when nothing usable came. */
static int ask(struct req *q, const char *query, int *len)
{
  char host[LINK_PAYLOAD], mac[13], buf[520], *p;
  unsigned n = 0;
  int r;
  *len = -1;
  q->got = 0;
  q->t0 = esp_timer_get_time();
  q->c = conn_terrier(host);
  if(!q->c) return -1;
  kx_mac(mac);
  r = snprintf(buf, sizeof(buf), "GET /vl/v1/fw?sn=%s&%s HTTP/1.0\r\nHost: %s\r\n"
               "User-Agent: nabaztag-v1-bridge/" BRIDGE_VERSION "\r\n\r\n", mac, query, host);
  if(r >= (int)sizeof(buf) || psk_write(q->c, (const uint8_t *)buf, (unsigned)r)) return -1;
  /* the head, a byte at a time: what follows is the body's, for its reader */
  while(n + 1 < sizeof(buf)) {
    if(rd(q, buf + n, 1) != 1) return -1;
    buf[++n] = 0;
    if(n >= 4 && !memcmp(buf + n - 4, "\r\n\r\n", 4)) break;
  }
  if(n < 12 || memcmp(buf, "HTTP/1.", 7)) return -1;
  for(p = buf; *p; p++) if(*p >= 'A' && *p <= 'Z') *p += 32;
  if((p = strstr(buf, "\r\ncontent-length:"))) *len = atoi(p + 17);
  q->got = 0;
  return atoi(buf + 9);
}

/* A short answer's body, as text. */
static int text(struct req *q, int len, char *out, unsigned max)
{
  unsigned n = 0;
  if(len < 0 || len >= (int)max) return -1;
  while(n < (unsigned)len) {
    int r = rd(q, out + n, (size_t)((unsigned)len - n));
    if(r < 0) return -1;
    n += (unsigned)r;
  }
  out[n] = 0;
  return 0;
}

static void done(struct req *q) { if(q->c) { psk_close(q->c); q->c = NULL; } }

/* --- the orders -------------------------------------------------------- */

static void restart(const char *why)
{
  ESP_LOGW(TAG, "restarting: %s", why);
  /* the PIC's poll that rang with this, if any, ends first */
  vTaskDelay(pdMS_TO_TICKS(3000));
#ifdef KX_PROOF
  /* The proof (../emulator/tools/v1-bridge-update-proof.sh) cuts the power
   * and starts QEMU cold: its warm restart crashed a new image in early
   * start-up (main.c, 2026-12-21). */
  printf("proof: restart (%s)\n", why);
  fflush(stdout);
  for(;;) vTaskDelay(pdMS_TO_TICKS(1000));
#else
  esp_restart();
#endif
}

static void update(const char *version, int bytes)
{
  struct req q = { 0 };
  char query[72];
  const char *why;
  int len, st, ms;
  if(!strcmp(version, BRIDGE_VERSION)) return;
  if(!strcmp(version, failed)) { ESP_LOGW(TAG, "%s failed already (%d): not fetched again before a restart", version, failed_why); return; }
  if(strlen(version) >= sizeof(failed) || strspn(version, "0123456789.") != strlen(version)) return;
  ESP_LOGI(TAG, "update to %s offered, %d B: fetching", version, bytes);
  snprintf(query, sizeof(query), "bi=%s", version);
  st = ask(&q, query, &len);
  if(st != 200 || len != bytes) {
    ESP_LOGW(TAG, "the image of %s: HTTP %d, %d B said", version, st, len);
    done(&q);
    if(st > 0) { strlcpy(failed, version, sizeof(failed)); failed_why = WHY_DOWNLOAD; }
    return;                             /* st < 0: the network, asked again later */
  }
  why = ota_take(rd, &q, len);
  ms = (int)((esp_timer_get_time() - q.t0) / 1000);
  done(&q);
  if(why) {
    strlcpy(failed, version, sizeof(failed));
    failed_why = strstr(why, "signature") ? WHY_SIGNATURE : strstr(why, "interrompu") ? WHY_DOWNLOAD : WHY_IMAGE;
    ESP_LOGW(TAG, "update to %s refused after %d B, %d ms: %s (why %d)", version, q.got, ms, why, failed_why);
    return;
  }
  ESP_LOGI(TAG, "update to %s taken: %d B in %d ms, heap low %u B", version, q.got, ms,
           (unsigned)esp_get_minimum_free_heap_size());
  tried_set(version);
  restart("update taken");
}

/* The PIC's image: fetched, checked, kept. */
static void pic_take(unsigned version, int bytes)
{
  struct req q = { 0 };
  char query[40];
  uint8_t digest[32], *blob = NULL, *img;
  int len, st, got = 0, why = 0;
  unsigned n;
  if(!pic_have || version == pic_ver) return;
  if(version == pic_failed) { ESP_LOGW(TAG, "PIC image %u failed already (%d): not fetched again before a restart", version, pic_failed_why); return; }
  ESP_LOGI(TAG, "PIC image %u offered, %d B: fetching", version, bytes);
  snprintf(query, sizeof(query), "pi=%u&pb=%02x", version, pic_board);
  st = ask(&q, query, &len);
  if(st != 200 || len != bytes || len <= SIG_HEAD_BYTES + 0x4C || len > SIG_HEAD_BYTES + PIC_MAX) {
    ESP_LOGW(TAG, "the PIC image %u: HTTP %d, %d B said", version, st, len);
    done(&q);
    if(st < 0) return;                  /* no answer: asked again later */
    why = st == 200 ? WHY_IMAGE : WHY_DOWNLOAD;
  }
  if(!why && !(blob = malloc((size_t)len))) { ESP_LOGW(TAG, "no room for the PIC image (%d B)", len); done(&q); why = WHY_DOWNLOAD; }
  while(!why && got < len) {
    int r = rd(&q, (char *)blob + got, (size_t)(len - got));
    if(r <= 0) why = WHY_DOWNLOAD; else got += r;
  }
  done(&q);
  if(!why) {
    img = blob + SIG_HEAD_BYTES;
    n = (unsigned)(len - SIG_HEAD_BYTES);
    if(memcmp(blob, "NBS1", 4) || (((uint32_t)blob[4] << 24) | ((uint32_t)blob[5] << 16) | ((uint32_t)blob[6] << 8) | blob[7]) != n) why = WHY_IMAGE;
    else {
      mbedtls_sha256(img, n, digest, 0);
      if(!sig_check_pic(digest, blob + 8, blob + 8 + SIG_ED_BYTES)) why = WHY_SIGNATURE;
      /* signed, but for this board and under that number? (mkimage.py's header) */
      else if(memcmp(img + 0x40, "NBV1\x01", 5) || img[0x45] != pic_board || (unsigned)(img[0x46] | img[0x47] << 8) != version
              || ((uint32_t)img[0x48] | (uint32_t)img[0x49] << 8 | (uint32_t)img[0x4A] << 16 | (uint32_t)img[0x4B] << 24) != n) why = WHY_IMAGE;
    }
  }
  if(why) {
    free(blob);
    pic_failed = version; pic_failed_why = why;
    ESP_LOGW(TAG, "PIC image %u refused (%d) after %d B, %d ms", version, why, got, (int)((esp_timer_get_time() - q.t0) / 1000));
    return;
  }
  xSemaphoreTake(pic_lock, portMAX_DELAY);
  pic_drop();
  pic_blob = blob; pic_img = img; pic_len = n; pic_ver = version;
  /* the loader's head (v1-native/mkimage.py `image`): the header's 12
   * bytes, 4 of zero, HMAC-SHA-256 under the PIC's key over those 12 and
   * the image, FF to 64 */
  {
    mbedtls_md_context_t md;
    memset(pic_head, 0xFF, sizeof(pic_head));
    memcpy(pic_head, img + 0x40, 12);
    memset(pic_head + 12, 0, 4);
    mbedtls_md_init(&md);
    mbedtls_md_setup(&md, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
    mbedtls_md_hmac_starts(&md, pic_key, 32);
    mbedtls_md_hmac_update(&md, pic_head, 12);
    mbedtls_md_hmac_update(&md, img, n);
    mbedtls_md_hmac_finish(&md, pic_head + 16);
    mbedtls_md_free(&md);
  }
  xSemaphoreGive(pic_lock);
  ESP_LOGI(TAG, "PIC image %u for board %02x checked and kept: %u B in %d ms, heap low %u B", version, pic_board, n,
           (int)((esp_timer_get_time() - q.t0) / 1000), (unsigned)esp_get_minimum_free_heap_size());
}

/* conn.c, under its lock, at a connection's first write: the PIC asking
 * for its image, once it told its key. */
bool upd_pic_local(const uint8_t *p, unsigned n)
{
  static const char want[] = "GET /vl/v1/fw?";
  if(!pic_have || !pic_lock || n < sizeof(want) - 1 || memcmp(p, want, sizeof(want) - 1)) return false;
  xSemaphoreTake(pic_lock, portMAX_DELAY);
  loc_have = pic_ver != 0;
  loc_off = 0;
  if(loc_have) loc_hdr_len = (unsigned)snprintf(loc_hdr, sizeof(loc_hdr),
      "HTTP/1.0 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %u\r\n\r\n", 64 + pic_len);
  else loc_hdr_len = (unsigned)snprintf(loc_hdr, sizeof(loc_hdr), "HTTP/1.0 404 Not Found\r\nContent-Length: 0\r\n\r\n");
  ESP_LOGI(TAG, "the PIC asks for its image: %s", loc_have ? "the one checked here" : "none checked here, refused");
  xSemaphoreGive(pic_lock);
  return true;
}

int upd_pic_read(uint8_t *p, unsigned max, unsigned *n)
{
  unsigned total, k;
  *n = 0;
  xSemaphoreTake(pic_lock, portMAX_DELAY);
  if(loc_have && !pic_ver) loc_have = false, loc_off = loc_hdr_len;    /* replaced meanwhile: cut */
  total = loc_hdr_len + (loc_have ? 64 + pic_len : 0);
  while(*n < max && loc_off < total) {
    const uint8_t *src; unsigned left;
    if(loc_off < loc_hdr_len) { src = (const uint8_t *)loc_hdr + loc_off; left = loc_hdr_len - loc_off; }
    else if(loc_off < loc_hdr_len + 64) { src = pic_head + (loc_off - loc_hdr_len); left = loc_hdr_len + 64 - loc_off; }
    else { src = pic_img + (loc_off - loc_hdr_len - 64); left = total - loc_off; }
    k = left < max - *n ? left : max - *n;
    memcpy(p + *n, src, k);
    *n += k; loc_off += k;
  }
  if(loc_have && loc_off >= total) pic_served = true;
  xSemaphoreGive(pic_lock);
  return loc_off >= total;
}

/* One question. What it answered: 0 nothing more to do, 1 ask again now
 * (the PIC's image was fetched: said at once), -1 no answer. */
static int order(void)
{
  struct req q = { 0 };
  char query[128], ans[64];
  int n, len, st;
  n = snprintf(query, sizeof(query), "bo=" BRIDGE_VERSION);
  if(failed[0]) n += snprintf(query + n, sizeof(query) - (size_t)n, "&bf=%s.%d", failed, failed_why);
  if(pic_have) n += snprintf(query + n, sizeof(query) - (size_t)n, "&pb=%02x", pic_board);
  if(pic_ver) n += snprintf(query + n, sizeof(query) - (size_t)n, "&ph=%u", pic_ver);
  if(pic_failed) snprintf(query + n, sizeof(query) - (size_t)n, "&pf=%u.%d", pic_failed, pic_failed_why);
  st = ask(&q, query, &len);
  if(st != 200 || text(&q, len, ans, sizeof(ans))) {
    done(&q);
    if(st >= 0) ESP_LOGW(TAG, "asked what the Terrier wants: HTTP %d", st);
    return -1;
  }
  done(&q);
  ESP_LOGI(TAG, "asked what the Terrier wants: %.*s (%d ms)", 20, ans, (int)((esp_timer_get_time() - q.t0) / 1000));
  if(!strcmp(ans, "restart")) restart("asked by the Terrier");
  else if(!strncmp(ans, "update ", 7)) {
    char *sp = strchr(ans + 7, ' ');
    if(sp) { *sp = 0; update(ans + 7, atoi(sp + 1)); }
  } else if(!strncmp(ans, "pic ", 4)) {
    char *sp = strchr(ans + 4, ' ');
    unsigned held = pic_ver;
    if(sp) pic_take((unsigned)atoi(ans + 4), atoi(sp + 1));
    return pic_ver != held;
  }
  return 0;
}

void upd_tick(void)
{
  int64_t now = esp_timer_get_time();
  int i;
  if(next_us < 0) {
    if(wifi_state() != WIFI_UP) return;
    next_us = now + ASK_FIRST_S * 1000000LL;
  }
  if((!rung && now < next_us) || now < hold_us) return;
  if(kx_state(NULL) != LINK_KEY_CONFIRMED) return;
  for(i = 0; i < ORDERS_MAX; i++) {
    int r = order();
    /* the PIC's connection was open, or no network: again in a moment,
     * what rang kept */
    if(r < 0) { hold_us = esp_timer_get_time() + 2 * 1000000LL; return; }
    if(r == 0) break;
  }
  rung = false;
  next_us = esp_timer_get_time() + ASK_EVERY_S * 1000000LL;
}
