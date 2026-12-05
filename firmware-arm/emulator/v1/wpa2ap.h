/**
 * @file wpa2ap.h
 * @brief The WPA2-PSK access point behind the v1's card model (wpa2ap.c).
 */
#ifndef _WPA2AP_H_
#define _WPA2AP_H_

#include <stdint.h>

struct wpa2ap_stats {
  unsigned assocs, assoc_refused, handshakes, group_rekeys, retries, deauths;
  unsigned eapol_to_sta, eapol_from_sta, mic_failures;
  unsigned decrypted, from_sta, undecryptable, sta_replays, plain_dropped;
  unsigned to_sta, held_back, bcast_sent, arp_replies, echo_replies;
};
extern struct wpa2ap_stats wpa2ap_stats;
extern const uint8_t wpa2ap_bssid[6];

/* --wpa2 PASSPHRASE [--pcap FILE]: 0 when the access point is up. */
int  wpa2ap_start(const char *passphrase, const char *pcap_path);
int  wpa2ap_on(void);
void wpa2_pbkdf2(const char *pass, const char *ssid, uint8_t pmk[32]);

enum { WPA2AP_REKEY, WPA2AP_REAUTH, WPA2AP_BCAST, WPA2AP_PROBES, WPA2AP_UNDECR, WPA2AP_LOSE, WPA2AP_FORGE };
void wpa2ap_schedule(int what, double at_seconds);

/* The card's side (prism.c). */
int  wpa2ap_associate(const uint8_t *sta, const uint8_t *rsn, unsigned rsn_len, uint16_t wepflags);
void wpa2ap_gone(void);
void wpa2ap_from_station(const uint8_t *txbuf, unsigned size);
void wpa2ap_tick(void);
void wpa2ap_report(void);

/* The network's side (net.c). */
void wpa2ap_to_station(const uint8_t *src, const uint8_t *llc, unsigned len);
void wpa2ap_to_network(const uint8_t *llc, unsigned len);

#endif /* _WPA2AP_H_ */
