/*
 * kx.h -- the adoption key of a v1 whose Wi-Fi is this bridge ("v1 Reborn",
 * ../REBORN.md): the exchange a Naboot rabbit runs (adoption v3,
 * kx_commit), done here because the PIC cannot.
 *
 * One X25519 and one ML-KEM-768 exchange against the Terrier's kx.jsp
 * (v=3, hw=v1reborn), a nonce from each side, the Terrier's committed
 * before it sees ours. HKDF-SHA-256 over both secrets (salt "nabaztag
 * adoption v3", info "nabkx3" || rabbit pub || warren pub || SHA-256(ek) ||
 * SHA-256(ct) || rabbit nonce || warren nonce) gives 36 bytes: the key,
 * then 15 bits shown as five colours of 0-7, which the owner compares with
 * the Terrier's page. TLS 1.3 then runs on a PSK derived from the key
 * (salt "nabaztag tls v1", info "nabtls psk"), the rabbit's serial number
 * as its identity.
 */
#ifndef KX_H
#define KX_H

#include <stddef.h>
#include <stdint.h>

#define KX_HW           "v1reborn"      /* what kx.jsp is told this rabbit is */
#define KX_MLKEM_EK     1184
#define KX_MLKEM_CT     1088
#define KX_NONCE        32
/* The exchange's task. mlkem-native's encapsulation and the two requests
 * take 18 KB of stack on the C3 (measured in the proof, 2026-12-22: 14,048 B
 * left; the "kx:" line says what is left). With the key pair and the
 * decapsulation of the first cut, where the rabbit sent the ML-KEM key, it
 * was 22.7 KB. */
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
/* What the line tells the PIC (link.h, LINK_KEY_*): none, waiting for its
 * owner (the PIC then shows the colours), confirmed, or refused by the
 * Terrier. `five`: the colours, when there is a key. */
int  kx_state(uint8_t five[5]);
/* What the Terrier said of the key (conn.c): confirmed or still pending,
 * kept in NVS so that a confirmed rabbit does not show its colours at
 * every start; and whether it refuses the key, or to give one. */
void kx_confirmed(int yes);
void kx_refused(int yes);
void kx_mac(char mac[13]);              /* the serial number, 12 hex digits: m= and the PSK identity */
void kx_tls_psk(uint8_t psk[32]);

/* The serial number this bridge had before its owner typed another on the
 * page, while its key there still waited for an owner (../REBORN.md, 6):
 * for the Terrier that is a rabbit of its own, which nobody will ever
 * adopt. 1 while it is still to be told, with that serial number and, in
 * hex, HMAC-SHA-256 under ITS key of "nabv1 moved" || the old serial
 * number || ours: only the bridge that agreed that key can make it, so a
 * serial number alone makes nobody's rabbit vanish. kx_moved_told: the
 * Terrier answered, whatever it said; forgotten. */
int  kx_moved(char was[13], char tag[65]);
void kx_moved_told(void);

/* The exchange against host:port (in TLS checked against the bundle, or
 * plain), in a task of its own; the key is saved before it is used.
 * 0: agreed. Otherwise the HTTP status (409: the Terrier holds a key for
 * this rabbit already, 404: no kx.jsp there), or -1. */
int  kx_exchange(const char *host, uint16_t port, int tls);

#endif
