/*
 * kx.h -- the adoption key of a v1 whose Wi-Fi is this bridge ("v1 Reborn",
 * ../REBORN.md): the exchange a Karotz runs, done here because the PIC
 * cannot.
 *
 * One X25519 and one ML-KEM-768 exchange against the Terrier's
 * /vl/kx.jsp?m=&p=&hw=v1reborn&e=; HKDF-SHA-256 over both secrets (salt
 * "nabaztag adoption v2", info "nabkx2" || rabbit pub || warren pub ||
 * SHA-256(ek) || SHA-256(ct)) gives 36 bytes: the key, then 15 bits shown
 * as five colours of 0-7, which the owner compares with the Terrier's page.
 * TLS 1.3 then runs on a PSK derived from the key (salt "nabaztag tls v1",
 * info "nabtls psk"), the rabbit's serial number as its identity.
 */
#ifndef KX_H
#define KX_H

#include <stddef.h>
#include <stdint.h>

#define KX_HW           "v1reborn"      /* what kx.jsp is told this rabbit is */
#define KX_MLKEM_EK     1184
#define KX_MLKEM_DK     2400
#define KX_MLKEM_CT     1088
/* The exchange's task. mlkem-native's key pair and decapsulation take
 * 22.7 KB of stack on the C3 (measured in the proof, 2026-12-21: 1,300 B
 * left of 24 KB; the "kx:" line says what is left). */
#define KX_STACK        (32 * 1024)

struct kx_key {
  uint8_t key[32];
  uint8_t colors[5];                    /* 0-7 each, the first LED first */
  uint8_t have;
};

/* The key kept in NVS for this serial number, if any. */
void kx_load(void);
int  kx_have(void);
void kx_colors(uint8_t five[5]);
void kx_mac(char mac[13]);              /* the serial number, 12 hex digits: m= and the PSK identity */
void kx_tls_psk(uint8_t psk[32]);

/* The exchange against host:port (in TLS checked against the bundle, or
 * plain), in a task of its own; the key is saved before it is used.
 * 0: agreed. Otherwise the HTTP status (409: the Terrier holds a key for
 * this rabbit already, 404: no kx.jsp there), or -1. */
int  kx_exchange(const char *host, uint16_t port, int tls);

#endif
