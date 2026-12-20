/**
 * @file nab_https_vm.c
 * @brief What the runtime's https* opcodes call: session 1 of nab_tls.c,
 *        a host with a certificate (NAB_TLS_CERTS).
 *
 * Every entry selects session 1 and gives session 0, the warren's, back
 * before it returns: the tls* opcodes of tls_psk never select, so they act
 * on the warren's session as they always did. The VM runs one opcode at a
 * time, so nothing can see session 1 selected.
 *
 * The roots come from the warren with the order to play (2026-11-12): the
 * one or two that anchor that host's real chain, DER, one after another.
 * They are copied here, out of the VM heap, which the GC moves.
 */
#include <string.h>

#include "net/nab_tls.h"
#include "net/nab_pki.h"
#ifdef NAB_BOOT_ANCHOR
/* boot_https (apply-mods.py): the one root the bootloader trusts for its
   warren, built in -- ISRG Root X2 for Le Terrier. Name and key only. */
#include "net/nab_boot_anchor.h"
#endif

extern void ieee80211_rng_bytes(uint8_t *out, uint32_t len);
extern int ieee80211_rng_key_bytes(uint8_t *out, uint32_t len);

#ifdef __ELF__
#define SECTION_EXTBSS __attribute__((section(".extbss")))
#else
#define SECTION_EXTBSS
#endif

#define ROOTS_MAX  2048
#define ANCHORS_MAX 3
static uint8_t roots[ROOTS_MAX] SECTION_EXTBSS;
static struct nab_tls_anchor anchors[ANCHORS_MAX] SECTION_EXTBSS;
static nab_cert parsed SECTION_EXTBSS;

/** The ClientHello, or 0: no host, no clock, no usable root. */
int nab_https_vm_start(const uint8_t *host, uint32_t hostlen, const uint8_t *now, uint32_t nowlen,
                       const uint8_t *der, uint32_t derlen, uint8_t *out, uint32_t cap)
{
  char h[64], t[14];
  uint8_t rnd[32], secret[32];
  uint32_t p = 0, n = 0;
  int r;
  if (!hostlen || hostlen >= sizeof h || nowlen != 14 || derlen > ROOTS_MAX) return 0;
  memcpy(h, host, hostlen); h[hostlen] = 0;
  memcpy(t, now, 14);
#ifdef NAB_BOOT_ANCHOR
  if (derlen < 4) {                /* no root could be this short: the built-in one */
    anchors[0].subject = nab_boot_anchor_subject; anchors[0].subject_len = sizeof nab_boot_anchor_subject;
    anchors[0].alg = nab_boot_anchor_alg;         anchors[0].alg_len = sizeof nab_boot_anchor_alg;
    anchors[0].param = nab_boot_anchor_param;     anchors[0].param_len = NAB_BOOT_ANCHOR_PARAM_LEN;
    anchors[0].key = nab_boot_anchor_key;         anchors[0].key_len = sizeof nab_boot_anchor_key;
    n = 1;
  }
#endif
  if (derlen >= 4) memcpy(roots, der, derlen);
  while (p + 4 <= derlen && n < ANCHORS_MAX) {      /* SEQUENCE, 2-byte length */
    uint32_t len = roots[p + 1] == 0x82 ? 4u + (((uint32_t)roots[p + 2] << 8) | roots[p + 3])
                 : roots[p + 1] == 0x81 ? 3u + roots[p + 2] : 0;
    if (roots[p] != 0x30 || !len || p + len > derlen) return 0;
    if (nab_x509_parse(&parsed, roots + p, len)) return 0;
    anchors[n].subject = parsed.subject.p; anchors[n].subject_len = parsed.subject.len;
    anchors[n].alg = parsed.key_alg.p;     anchors[n].alg_len = parsed.key_alg.len;
    anchors[n].param = parsed.key_param.p; anchors[n].param_len = parsed.key_param.len;
    anchors[n].key = parsed.key.p;         anchors[n].key_len = parsed.key.len;
    n++;
    p += len;
  }
  if (!n) return 0;
  nab_tls_anchors(anchors, n);
  /* The random is public; the X25519 secret is not. Both came from the
     pool ungated, the comment saying otherwise (review, 2026-12-20): the
     secret is now a key draw once the pool is ready, and ungated only on a
     first boot before it is -- where the server's certificate still holds
     and only a passive listener who could predict the pool gains. */
  ieee80211_rng_bytes(rnd, sizeof rnd);
  if (!ieee80211_rng_key_bytes(secret, sizeof secret))
    ieee80211_rng_bytes(secret, sizeof secret);
  nab_tls_select(1);
  r = nab_tls_start_cert(h, t, rnd, secret, out, cap);
  nab_tls_select(0);
  memset(secret, 0, sizeof secret);
  return r;
}

int nab_https_vm_in(const uint8_t *data, uint32_t len)
{
  int r;
  nab_tls_select(1);
  /* A segment that did not fit ends the session with its own alert, as
     tlsIn does since S-7: the short count was dropped here and the stream
     desynchronised into bad_record_mac (review, 2026-12-20). */
  if (len) {
    int took = nab_tls_in(data, len);
    if (took >= 0 && (uint32_t)took < len) nab_tls_overflow();
  }
  r = nab_tls_next();
  nab_tls_select(0);
  return r;
}

void nab_https_vm_take(uint8_t *dst)
{
  nab_tls_select(1); nab_tls_take(dst); nab_tls_select(0);
}

int nab_https_vm_pending(uint8_t *out, uint32_t cap)
{
  int r;
  nab_tls_select(1); r = nab_tls_pending(out, cap); nab_tls_select(0);
  return r;
}

int nab_https_vm_out(const uint8_t *in, uint32_t len, uint8_t *out, uint32_t cap)
{
  int r;
  nab_tls_select(1); r = nab_tls_out(in, len, out, cap); nab_tls_select(0);
  return r;
}

int nab_https_vm_state(void)
{
  int r;
  nab_tls_select(1); r = nab_tls_state(); nab_tls_select(0);
  return r;
}

int nab_https_vm_close(uint8_t *out, uint32_t cap)
{
  int r;
  nab_tls_select(1); r = nab_tls_close(out, cap); nab_tls_select(0);
  return r;
}
