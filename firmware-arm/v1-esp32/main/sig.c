/*
 * sig.c -- the bridge's own images, signed twice: Ed25519 and ML-DSA-65
 * (FIPS 204), both over the same bytes, both must hold (Clara, 2026-12-21:
 * "hybride post-quantique", as the Karotz client's updates since 0.1.27).
 * Either alone forges nothing.
 *
 * The bytes signed are SIG_DOMAIN then the image's SHA-256: the C3 cannot
 * hold a 1 MB image to check it whole, and the domain keeps a signature
 * made for anything else (another key's use, another product) from ever
 * passing here. tools/sign-bridge.py makes them.
 *
 * The keys: BRIDGE_PUBKEY_H (build.sh), the release's by default
 * (../keys/bridge_pubkey.h); the proof builds with keys of its own.
 *
 * The PIC's images (upd.c) have a pair of their own, REBORN_PUBKEY_H
 * (../keys/reborn_pubkey.h), and a domain of their own (Clara, 2026-12-23:
 * "des clés dédiées"; until then the bridge's pair signed both, a domain
 * each). The bridge's keys sign no PIC image and the PIC's no bridge
 * image: one pair leaked signs one kind of firmware, and each is replaced
 * without the other. Built without the PIC's keys, every PIC image is
 * refused.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_random.h"
#include "tweetnacl.h"
#include "mldsa_native.h"
#include "bridge.h"
#include BRIDGE_PUBKEY_H
#ifdef REBORN_PUBKEY_H
#include REBORN_PUBKEY_H
#endif

static const char *TAG = "sig";

/* TweetNaCl's, for its key generation, which nothing here calls. */
void randombytes(unsigned char *p, unsigned long long n) { esp_fill_random(p, (size_t)n); }

struct job {
  const uint8_t *msg; size_t len;
  const uint8_t *ed, *ml;
  const uint8_t *pk_ed, *pk_ml;         /* the pair this kind of image is signed with */
  int ok;
  SemaphoreHandle_t done;
};

static void check_task(void *arg)
{
  struct job *j = arg;
  uint8_t sm[64 + SIG_MSG_MAX], m[64 + SIG_MSG_MAX];
  unsigned long long mlen = 0;
  int ed, ml;
  /* crypto_sign_open: sig || message in, a buffer apart out (m must not
   * alias sm: ../../upstream/tweetnacl/NOTICE, 2026-11-08). */
  memcpy(sm, j->ed, 64);
  memcpy(sm + 64, j->msg, j->len);
  ed = crypto_sign_open(m, &mlen, sm, 64 + j->len, j->pk_ed) == 0 && mlen == j->len;
  ml = mldsa_verify(j->ml, j->msg, j->len, NULL, 0, j->pk_ml) == 0;
  ESP_LOGI(TAG, "Ed25519 %s, ML-DSA-65 %s, stack left %u B", ed ? "good" : "BAD", ml ? "good" : "BAD",
           (unsigned)uxTaskGetStackHighWaterMark(NULL));
  j->ok = ed && ml;
  xSemaphoreGive(j->done);
  vTaskDelete(NULL);
}

/* One kind of image: its domain and its pair of keys, never one without
 * the other. */
static bool check(const char *domain, const uint8_t *pk_ed, const uint8_t *pk_ml,
                  const uint8_t digest[32], const uint8_t ed[SIG_ED_BYTES], const uint8_t ml[SIG_ML_BYTES])
{
  uint8_t msg[SIG_MSG_MAX];
  size_t dl = strlen(domain);
  struct job j = { msg, dl + 32, ed, ml, pk_ed, pk_ml, 0, xSemaphoreCreateBinary() };
  if(dl + 32 > sizeof(msg)) { if(j.done) vSemaphoreDelete(j.done); return false; }
  memcpy(msg, domain, dl);
  memcpy(msg + dl, digest, 32);
  /* ML-DSA-65's check wants tens of KB of stack: a task of its own, not
   * the page server's 4 KB. */
  if(!j.done || xTaskCreate(check_task, "sig", SIG_STACK, &j, 5, NULL) != pdPASS) {
    ESP_LOGW(TAG, "no room to check the signature");
    if(j.done) vSemaphoreDelete(j.done);
    return false;
  }
  xSemaphoreTake(j.done, portMAX_DELAY);
  vSemaphoreDelete(j.done);
  return j.ok;
}

/* The bridge's own image: the bridge's keys. */
bool sig_check(const uint8_t digest[32], const uint8_t ed[SIG_ED_BYTES], const uint8_t ml[SIG_ML_BYTES])
{
  return check(SIG_DOMAIN, bridge_pubkey, bridge_pubkey_mldsa, digest, ed, ml);
}

/* The PIC's image: the PIC's keys, and those only. */
bool sig_check_pic(const uint8_t digest[32], const uint8_t ed[SIG_ED_BYTES], const uint8_t ml[SIG_ML_BYTES])
{
#ifdef REBORN_PUBKEY_H
  return check(SIG_DOMAIN_PIC, reborn_pubkey, reborn_pubkey_mldsa, digest, ed, ml);
#else
  (void)digest; (void)ed; (void)ml;
  ESP_LOGW(TAG, "built without the PIC's keys: no PIC image is taken");
  return false;
#endif
}
