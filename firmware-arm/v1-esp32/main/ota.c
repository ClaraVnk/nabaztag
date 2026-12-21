/*
 * ota.c -- the bridge's own firmware into the slot that is not running,
 * from the page (portal.c) or, in the proof's build, from the line
 * (main.c, ../emulator/tools/v1-bridge-sign-proof.sh): one path, so the
 * proof is the page's.
 *
 * What it takes is a signed image (tools/sign-bridge.py):
 *   "NBS1", the image's length (4, big-endian), Ed25519's signature (64),
 *   ML-DSA-65's (3309), then the image as the build leaves it.
 * The image goes to the slot as it comes, its SHA-256 counted on the way;
 * both signatures are checked (sig.c) before esp_ota_end, which checks
 * the image itself (magic, chip, its own SHA-256), and the slot is chosen
 * only then. Until 2026-12-21 the image alone was taken, unsigned: anyone
 * on the set-up access point could put any firmware in the rabbit's Wi-Fi
 * (found reading the code).
 */
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "mbedtls/sha256.h"
#include "bridge.h"

static const char *TAG = "ota";

/* n bytes exactly, or -1 */
static int rd_all(int (*rd)(void *, char *, size_t), void *ctx, uint8_t *p, size_t n)
{
  while(n) {
    int r = rd(ctx, (char *)p, n);
    if(r < 0) return -1;
    p += r; n -= (size_t)r;
  }
  return 0;
}

const char *ota_take(int (*rd)(void *ctx, char *buf, size_t n), void *ctx, int len)
{
  const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
  esp_ota_handle_t h;
  mbedtls_sha256_context sha;
  uint8_t *head, digest[32];
  char buf[1024];
  uint32_t img;
  int n;
  const char *why = NULL;
  if(len < SIG_HEAD_BYTES) return "ce fichier n'est pas une image signée du pont";
  head = malloc(SIG_HEAD_BYTES);
  if(!head) return "pas de mémoire";
  if(rd_all(rd, ctx, head, SIG_HEAD_BYTES)) { free(head); return "envoi interrompu"; }
  img = (uint32_t)head[4] << 24 | (uint32_t)head[5] << 16 | (uint32_t)head[6] << 8 | head[7];
  if(memcmp(head, "NBS1", 4) || img != (uint32_t)(len - SIG_HEAD_BYTES)) {
    free(head);
    return "ce fichier n'est pas une image signée du pont";
  }
  if(!part || esp_ota_begin(part, OTA_SIZE_UNKNOWN, &h) != ESP_OK) { free(head); return "pas de place pour l'image"; }
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);
  len -= SIG_HEAD_BYTES;
  while(len > 0) {
    n = rd(ctx, buf, MIN((size_t)len, sizeof(buf)));
    if(n == 0) continue;
    if(n < 0 || esp_ota_write(h, buf, (size_t)n) != ESP_OK) { why = "envoi interrompu"; break; }
    mbedtls_sha256_update(&sha, (const unsigned char *)buf, (size_t)n);
    len -= n;
  }
  mbedtls_sha256_finish(&sha, digest);
  mbedtls_sha256_free(&sha);
  if(!why && !sig_check(digest, head + 8, head + 8 + SIG_ED_BYTES)) why = "signature refusée";
  free(head);
  if(why) { esp_ota_abort(h); ESP_LOGW(TAG, "image refused: %s", why); return why; }
  if(esp_ota_end(h) != ESP_OK) return "ce fichier n'est pas une image du pont";
  if(esp_ota_set_boot_partition(part) != ESP_OK) return "slot non choisi";
  ESP_LOGI(TAG, "image taken into %s", part->label);
  return NULL;
}
