/**
 * @file vap.c
 * @brief A virtual access point, in place of the RT2501 USB radio.
 *
 * This is the whole point of the emulator. Everything above the radio is the
 * rabbit's real code — src/net/ieee80211.c decides when to scan, authenticate,
 * associate and give up, src/net/eapol.c runs the WPA handshake, src/vm
 * interprets the bytecode the warren served. Only the hardware underneath is
 * replaced: instead of src/usb/rt2501usb.c pushing USB URBs at a Ralink chip,
 * the frames the firmware transmits are parsed here, and the answers a real AP
 * would send are handed back to ieee80211_input().
 *
 * So a deauthentication, an AP that stops answering, a second AP on the same
 * SSID, a beacon advertising ciphers the firmware has never met — each is a
 * line in a scenario file instead of a trip to the wall socket.
 *
 * Open, WEP, WPA and WPA2 networks run end to end, four-way handshake
 * included: the AP derives the same PTK the rabbit does, signs message 3 with
 * the KCK and wraps a group key with the KEK, so the group-key path that used
 * to be reachable only by flashing a rabbit is now a scenario file.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"
#include "utils/debug.h"
#include "utils/mem.h"

#include "usb/hcd.h"
#include "usb/hcdmem.h"
#include "usb/usbh.h"
#include "usb/rt2501usb_hw.h"
#include "usb/rt2501usb.h"
#include "net/ieee80211.h"
#include "net/eapol.h"
#include "net/hash.h"

#include "net/sae.h"
#include "vaph2e.h"
#include <ctype.h>
#include <signal.h>
#include <stdarg.h>
#include <unistd.h>
#include "net/cmac.h"

#include "sim.h"
#include "vap.h"
#include "vapcrypto.h"
#include "gw.h"
#include "phone.h"

uint8_t rt2501_mac[IEEE80211_ADDR_LEN] = {0x00,0x19,0xdb,0x00,0xbe,0xef};
PDEVINFO rt2501_dev;

/* The radio's own state, as the USB driver would see it. */
static int vap_radio_up = 1;
/* Whether the rabbit holds a pairwise key, as the RT2573's key table would:
   set and cleared through rt2501_set_key() below. A protected data frame
   is decrypted when it does and dropped (CipherErr) when it does not. */
static int vap_sta_ptk;
/* The temporal key in slot 0, as the radio would hold it. The AP checks it
   against the PTK it transmits under: a station on another key cannot
   decrypt the AP's frames and the AP cannot decrypt the station's, which
   is how a key installed at message 2 instead of message 3 kills a rekey
   on real hardware (eapol_ptk_install). */
static uint8_t vap_sta_tk[16];
/* Per-frame RSSI jitter, off (0) by default so a transcript is
   reproducible; a seed makes every delivered frame wobble by -1..+1 dB,
   deterministically, which is what the thermal noise on a real link does
   and what the entropy pool harvests. */
static uint32_t vap_noise_state;
void vap_set_rssi_noise(uint32_t seed) { vap_noise_state = seed; }
static int16_t vap_noise(void)
{
  uint32_t s = vap_noise_state;
  if(s == 0) return 0;
  s ^= s << 13; s ^= s >> 17; s ^= s << 5;
  vap_noise_state = s;
  return (int16_t)((s >> 7) % 3) - 1;
}
static uint8_t vap_channel = 1;
static uint8_t vap_filter_bssid[IEEE80211_ADDR_LEN];

/* Counters the run summary prints. */
struct vap_stats vap_stats;

/* ccmp_replay_count's view of the receive descriptor (ieee80211.c). Weak:
   a build without the step has none, and delivers frames as before. */
extern uint32_t ieee80211_rxd_iv __attribute__((weak));
extern uint32_t ieee80211_rxd_eiv __attribute__((weak));
extern uint8_t ieee80211_rxd_alg __attribute__((weak));

/* Frames queued from an AP towards the rabbit. Queued rather than delivered
 * inline: ieee80211_input() transmits as it processes, and handing it the
 * reply from inside rt2501_tx() would recurse through the whole handshake in
 * one stack. The radio has a queue too, so this is also the truer model. */
#define VAP_QUEUE_DEPTH 32
/* A full 802.11 frame, as the radio's own RT2501_MAX_FRAME_SIZE has it. It
 * was 512 and that was wrong in a way that took a while to see: an XMPP
 * stream header with its SASL mechanisms is over 400 bytes of XML, so the
 * frame carrying it was silently dropped and the rabbit hung up on a server
 * that had answered perfectly. Anything that talks to a real warren needs the
 * whole MTU. */
#define VAP_FRAME_MAX   2048

struct vap_queued {
  uint8_t  data[VAP_FRAME_MAX];
  uint32_t length;
  int16_t  rssi;
  uint8_t  channel;
  /* What the RT2573 says about the frame in its receive descriptor (RXD,
   * rt2501usb_hw.h): the cipher it decrypted with, and words 2 and 3, "Iv"
   * and "Eiv". For CCMP the chip strips the 8-byte CCMP header from the
   * frame and hands it over in those two words, in the order it was on the
   * air -- PN0 PN1 rsvd KeyID | PN2 PN3 PN4 PN5 -- which is how Linux's
   * rt73usb reads the same chip (rt73usb_fill_rxdone: iv[0] = word 2,
   * iv[1] = word 3, copied back in front of the payload as they are).
   * Nobody has read those words on a rabbit yet: this is the driver's
   * account of the hardware, and ccmp_replay_count exists to check it. */
  uint32_t iv, eiv;
  uint8_t  alg;
};

static struct vap_queued vap_queue[VAP_QUEUE_DEPTH];
static int vap_queue_head, vap_queue_count;

static uint32_t vap_next_beacon_ms;
static int vap_eapol_drops;

/* --- helpers ---------------------------------------------------------- */

static const char *macstr(const uint8_t *m)
{
  static char buf[4][18];
  static int which;
  char *b = buf[which = (which + 1) & 3];
  snprintf(b, 18, "%02x:%02x:%02x:%02x:%02x:%02x", m[0],m[1],m[2],m[3],m[4],m[5]);
  return b;
}

static int ap_index_for_bssid(const uint8_t *bssid)
{
  for(int i=0;i<sim.nb_aps;i++)
    if(memcmp(sim.aps[i].bssid, bssid, IEEE80211_ADDR_LEN) == 0) return i;
  return -1;
}

/**
 * @brief Can the radio hear this AP right now?
 *
 * An AP that is powered off is silent, and one on another channel is
 * inaudible — which is exactly what makes a channel-by-channel scan take the
 * time it does, and worth modelling rather than wishing away.
 */
static int ap_audible(const struct sim_ap *a)
{
  return a->up && (a->channel == vap_channel);
}

static void vap_stamp_pn(struct vap_queued *q);

/* `rxd` is the descriptor to deliver the frame with; NULL for a frame the
 * AP sends now, which gets the next packet number of its key. */
static void queue_frame_rxd(const uint8_t *frame, uint32_t length, int16_t rssi,
                            uint8_t channel, const struct vap_queued *rxd)
{
  struct vap_queued *q;
  if(length > VAP_FRAME_MAX) {
    sim_log("vap: dropping a %u-byte frame, the queue holds %d", length, VAP_FRAME_MAX);
    return;
  }
  if(vap_queue_count >= VAP_QUEUE_DEPTH) {
    vap_stats.rx_overruns++;
    return;
  }
  q = &vap_queue[(vap_queue_head + vap_queue_count) % VAP_QUEUE_DEPTH];
  memcpy(q->data, frame, length);
  q->length  = length;
  q->rssi    = rssi;
  q->channel = channel;
  q->alg = 0;
  q->iv = q->eiv = 0;
  if(rxd != NULL) {
    q->alg = rxd->alg; q->iv = rxd->iv; q->eiv = rxd->eiv;
  } else if(length >= sizeof(struct ieee80211_frame)
            && (frame[0] & IEEE80211_FC0_TYPE_MASK) == IEEE80211_FC0_TYPE_DATA
            && (frame[1] & IEEE80211_FC1_PROTECTED)) {
    vap_stamp_pn(q);
  }
  vap_queue_count++;
}

static void queue_frame(const uint8_t *frame, uint32_t length, int16_t rssi,
                        uint8_t channel)
{
  queue_frame_rxd(frame, length, rssi, channel, NULL);
}

/* --- frame construction ----------------------------------------------- */

static uint8_t *put_ie(uint8_t *p, uint8_t id, const void *data, uint8_t len)
{
  *p++ = id;
  *p++ = len;
  memcpy(p, data, len);
  return p + len;
}

static const uint8_t rsn_oui[3]  = {0x00,0x0f,0xac};
static const uint8_t wpa_oui[3]  = {0x00,0x50,0xf2};
static const uint8_t wpa_vendor[4] = {0x00,0x50,0xf2,0x01};

/* --- hostapd's authenticator in the AP's place (`ap ... hostapd`) --------
 *
 * This AP's own handshake shares the firmware's prf(): what both ends get
 * wrong together passes, and did (WPA3's key schedule, 2026-11-08). An AP
 * declared with `hostapd` hands the RSN element, the association request's
 * and every EAPOL-Key frame to hostapd 2.11's wpa_auth.c instead
 * (hostapd/hostapd_auth.c) -- the authenticator ESP-IDF's soft-AP is a fork
 * of (2026-12-23, the relay's WPA2 cell). The program is $NAB_HOSTAPD_AUTH,
 * or ./hostapd-auth: Containerfile.hostapd builds it. Asked and answered in
 * the same call, on the emulator's clock.
 */
static FILE *to_auth, *from_auth;
static int vap_hostapd_tried;

static int vap_hostapd_start(void)
{
  const char *prog = getenv("NAB_HOSTAPD_AUTH");
  int down[2], up[2];
  pid_t pid;

  if(vap_hostapd_tried) return to_auth != NULL;
  vap_hostapd_tried = 1;
  if(prog == NULL) prog = "./hostapd-auth";
  if(access(prog, X_OK) != 0 || pipe(down) != 0 || pipe(up) != 0) {
    sim_log("hostapd: no authenticator at %s (Containerfile.hostapd builds it)", prog);
    sim_note_failure("an AP declared with `hostapd` and no hostapd-auth to run");
    return 0;
  }
  signal(SIGPIPE, SIG_IGN);
  pid = fork();
  if(pid == 0) {
    dup2(down[0], 0);
    dup2(up[1], 1);
    close(down[0]); close(down[1]); close(up[0]); close(up[1]);
    execl(prog, prog, (char *)NULL);
    _exit(127);
  }
  close(down[0]);
  close(up[1]);
  to_auth = fdopen(down[1], "w");
  from_auth = fdopen(up[0], "r");
  return pid > 0 && to_auth != NULL && from_auth != NULL;
}

__attribute__((format(printf, 1, 2)))
static const char *vap_hostapd_ask(const char *fmt, ...)
{
  static char reply[8192];
  char line[2048];
  size_t n = 0;
  va_list ap;

  if(!vap_hostapd_start()) return NULL;
  va_start(ap, fmt);
  vfprintf(to_auth, fmt, ap);
  va_end(ap);
  fputc('\n', to_auth);
  fflush(to_auth);
  reply[0] = 0;
  while(fgets(line, sizeof(line), from_auth) != NULL) {
    size_t l = strlen(line);
    if(!strcmp(line, ".\n")) return reply;
    if(n + l + 1 < sizeof(reply)) {
      memcpy(reply + n, line, l + 1);
      n += l;
    }
  }
  sim_note_failure("hostapd-auth stopped answering");
  fclose(to_auth);
  to_auth = NULL;
  return NULL;
}


static uint8_t vap_hostapd_ie[64];
static uint32_t vap_hostapd_ie_len;
static uint8_t vap_hostapd_gtk[32];
static uint32_t vap_hostapd_gtk_len;
static int vap_hostapd_open;        /* hostapd authorised the port */
static uint32_t vap_hostapd_ticked;

static uint32_t unhex(const char *s, uint8_t *out, uint32_t max)
{
  uint32_t n = 0;
  unsigned v;
  /* Two digits or nothing: %2x alone steps over the end of the line and
     takes the first letter of the next ("AUTHORIZED") for a seventeenth
     byte of the key. */
  while(n < max && isxdigit((unsigned char)s[2 * n]) && isxdigit((unsigned char)s[2 * n + 1])
        && sscanf(s + 2 * n, "%2x", &v) == 1) out[n++] = (uint8_t)v;
  return n;
}

static void hexstr(char *out, const uint8_t *d, uint32_t n)
{
  for(uint32_t i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", d[i]);
  out[2 * n] = 0;
}

static void vap_hostapd_lines(int ap, const char *reply);

/* The authenticator configured as esp_hostap.c configures a soft-AP's:
 * asked once, for the element the beacons then carry. */
static void vap_hostapd_conf(int ap)
{
  const struct sim_ap *a = &sim.aps[ap];
  char bssid[13], ssid[2 * SIM_SSID_MAXLEN + 1], pass[2 * sizeof(sim.psk) + 1];

  hexstr(bssid, a->bssid, 6);
  hexstr(ssid, (const uint8_t *)a->ssid, (uint32_t)strlen(a->ssid));
  const char *key = sim.hostapd_psk[0] ? sim.hostapd_psk : sim.psk;
  hexstr(pass, (const uint8_t *)key, (uint32_t)strlen(key));
  vap_hostapd_lines(ap, vap_hostapd_ask("CONF %s %s %s %d", bssid, ssid, pass, a->mfpc));
  if(vap_hostapd_ie_len == 0)
    sim_note_failure("hostapd gave no RSN element for this AP");
}

#define RSN_CIPHER_TKIP 0x02
#define RSN_CIPHER_CCMP 0x04
#define RSN_AKM_PSK     0x02
#define RSN_AKM_SAE     0x08

/**
 * @brief The RSN information element an AP of this flavour advertises.
 *
 * Laid out as 802.11 specifies: version, group cipher suite, pairwise count
 * and suites, AKM count and suites, RSN capabilities. Worth knowing while
 * reading the firmware's parser: ieee80211_input_mgt() starts reading at the
 * element body and takes the *version* field as the group-suite count. It
 * works only because the version is 1 and there is exactly one group suite.
 * Anything that changes either of those — and WPA3 does not — walks the
 * parser off by four bytes.
 */
static uint8_t *put_rsn_ie(uint8_t *p, const struct sim_ap *a)
{
  int security = a->security;
  uint8_t body[64];
  uint8_t *b = body;
  uint8_t pairwise[2];
  int nb_pairwise = 1, nb_akm = 1;
  uint8_t group;
  uint8_t akm[2];
  uint16_t caps = 0;

  /* `hostapd`: the element hostapd's wpa_auth_ie.c wrote, as it is. */
  if(a->hostapd && vap_hostapd_ie_len) {
    memcpy(p, vap_hostapd_ie, vap_hostapd_ie_len);
    return p + vap_hostapd_ie_len;
  }

  switch(security) {
    case SIM_SEC_WPA2_TKIP:
      group = RSN_CIPHER_TKIP; pairwise[0] = RSN_CIPHER_TKIP; akm[0] = RSN_AKM_PSK;
      break;
    case SIM_SEC_WPA2_CCMP:
      group = RSN_CIPHER_CCMP; pairwise[0] = RSN_CIPHER_CCMP; akm[0] = RSN_AKM_PSK;
      if(a->mfpc) caps = 0x0080;   /* MFPC: capable, optional, as boxes ship */
      break;
    case SIM_SEC_WPA2_MIXED:
      group = RSN_CIPHER_TKIP;
      pairwise[0] = RSN_CIPHER_CCMP; pairwise[1] = RSN_CIPHER_TKIP; nb_pairwise = 2;
      akm[0] = RSN_AKM_PSK;
      break;
    case SIM_SEC_WPA3_SAE:
      group = RSN_CIPHER_CCMP; pairwise[0] = RSN_CIPHER_CCMP; akm[0] = RSN_AKM_SAE;
      caps = 0x00c0;   /* MFPR|MFPC: management frame protection required */
      break;
    case SIM_SEC_WPA2_WPA3:
      group = RSN_CIPHER_CCMP; pairwise[0] = RSN_CIPHER_CCMP;
      akm[0] = RSN_AKM_PSK; akm[1] = RSN_AKM_SAE; nb_akm = 2;
      caps = 0x0080;   /* MFPC: protection capable, not required */
      break;
    default:
      return p;
  }

  *b++ = 0x01; *b++ = 0x00;                       /* version 1 */
  memcpy(b, rsn_oui, 3); b += 3; *b++ = group;    /* group cipher suite */
  *b++ = nb_pairwise; *b++ = 0x00;
  for(int i=0;i<nb_pairwise;i++) { memcpy(b, rsn_oui, 3); b += 3; *b++ = pairwise[i]; }
  *b++ = nb_akm; *b++ = 0x00;
  for(int i=0;i<nb_akm;i++) { memcpy(b, rsn_oui, 3); b += 3; *b++ = akm[i]; }
  *b++ = caps & 0xff; *b++ = (caps >> 8) & 0xff;

  return put_ie(p, IEEE80211_ELEMID_RSN, body, (uint8_t)(b - body));
}

/** @brief The WPA1 vendor element, for an AP that predates RSN, or one
 *  that offers WPA beside WPA2 (wpa1-too: CCMP, as RouterOS's aes-ccm). */
static uint8_t *put_wpa_ie(uint8_t *p, const struct sim_ap *a)
{
  uint8_t body[32];
  uint8_t *b = body;
  uint8_t cipher = RSN_CIPHER_TKIP;

  if(a->wpa1_too && a->security == SIM_SEC_WPA2_CCMP) cipher = RSN_CIPHER_CCMP;
  else if(a->security != SIM_SEC_WPA_TKIP) return p;

  memcpy(b, wpa_vendor, 4); b += 4;
  *b++ = 0x01; *b++ = 0x00;                         /* WPA version 1 */
  memcpy(b, wpa_oui, 3); b += 3; *b++ = cipher;            /* group  */
  *b++ = 0x01; *b++ = 0x00;
  memcpy(b, wpa_oui, 3); b += 3; *b++ = cipher;            /* pairwise */
  *b++ = 0x01; *b++ = 0x00;
  memcpy(b, wpa_oui, 3); b += 3; *b++ = RSN_AKM_PSK;       /* AKM */

  return put_ie(p, IEEE80211_ELEMID_VENDOR, body, (uint8_t)(b - body));
}

/**
 * @brief The RSN Extension element (802.11-2020 9.4.2.241), ID 244.
 *
 * One octet of extended capabilities; bit 5 is "SAE hash-to-element".
 * hostapd puts it in beacons and probe responses whenever sae_pwe is 1 or
 * 2, and a station reads it to decide which password element derivation
 * to use. Absent -- sae_pwe=0 -- means hunting and pecking only.
 */
static uint8_t *put_rsnxe(uint8_t *p, const struct sim_ap *a)
{
  uint8_t caps = SAE_RSNXE_H2E_BIT;
  if(a->security != SIM_SEC_WPA3_SAE && a->security != SIM_SEC_WPA2_WPA3) return p;
  if(!a->sae_h2e && !a->sae_h2e_only) return p;
  return put_ie(p, SAE_RSNXE_ID, &caps, 1);
}

static int ap_privacy(const struct sim_ap *a)
{
  return a->security != SIM_SEC_OPEN;
}

/**
 * @brief Build a beacon or a probe response.
 *
 * The two differ only in the subtype and in who they are addressed to, which
 * is also how ieee80211_input_mgt() treats them: one case falls through to
 * the other.
 */
static uint32_t build_beacon(uint8_t *out, const struct sim_ap *a,
                             int probe_response, const uint8_t *dest)
{
  struct ieee80211_frame *fr = (struct ieee80211_frame *)out;
  uint8_t *p = out + sizeof(*fr);
  uint16_t capinfo = IEEE80211_CAPINFO_ESS | IEEE80211_CAPINFO_SHORT_PREAMBLE;
  static const uint8_t rates[8] = {0x82,0x84,0x8b,0x96,0x24,0x30,0x48,0x6c};
  static const uint8_t xrates[4] = {0x0c,0x12,0x18,0x60};

  if(ap_privacy(a)) capinfo |= IEEE80211_CAPINFO_PRIVACY;
  if(a->security >= SIM_SEC_WPA2_TKIP) capinfo |= IEEE80211_CAPINFO_RSN;

  memset(fr, 0, sizeof(*fr));
  fr->i_fc[0] = IEEE80211_FC0_TYPE_MGT
              | (probe_response ? IEEE80211_FC0_SUBTYPE_PROBE_RESP
                                : IEEE80211_FC0_SUBTYPE_BEACON);
  fr->i_fc[1] = IEEE80211_FC1_DIR_NODS;
  memcpy(fr->i_addr1, probe_response ? dest : ieee80211_broadcast_address,
         IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr2, a->bssid, IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr3, a->bssid, IEEE80211_ADDR_LEN);

  /* Fixed fields: timestamp, beacon interval, capability information. The
   * firmware skips all twelve bytes without reading them, but a real AP sends
   * them and a capture of this transcript should look like a real one. */
  uint64_t tsf = (uint64_t)sim_now() * 1000;
  for(int i=0;i<8;i++) *p++ = (tsf >> (8*i)) & 0xff;
  *p++ = 0x64; *p++ = 0x00;                       /* 100 TU */
  *p++ = capinfo & 0xff; *p++ = (capinfo >> 8) & 0xff;

  p = put_ie(p, IEEE80211_ELEMID_SSID, a->ssid, (uint8_t)strlen(a->ssid));
  if(a->n_only) {
    /* HT required: 802.11-2020 9.4.2.3, the BSS membership selector 127
     * (0xFF with the basic bit) among the basic rates, the OFDM ones only. */
    static const uint8_t nrates[8] = {0x8c,0x12,0x98,0x24,0xb0,0x48,0x60,0xff};
    p = put_ie(p, IEEE80211_ELEMID_RATES, nrates, sizeof(nrates));
  } else {
    p = put_ie(p, IEEE80211_ELEMID_RATES, rates, sizeof(rates));
  }
  p = put_ie(p, IEEE80211_ELEMID_DSPARMS, &a->channel, 1);
  if(a->esp_softap) {
    /* An ESP32's soft-AP set to 802.11b/g: a TIM, and ERP with nothing to
     * protect. No country, no HT (WIFI_PROTOCOL_11N is off). The element
     * list of the closed Wi-Fi library was not captured: this is the least
     * such a cell carries, and the RSN element below is hostapd's. */
    static const uint8_t tim[4] = {0x00,0x01,0x00,0x00};
    static const uint8_t erp = 0x00;
    p = put_ie(p, 5, tim, sizeof(tim));
    p = put_ie(p, 42, &erp, 1);
  }
  if(a->livebox) {
    /* TIM, country FR channels 1-13, ERP: before the extended rates, in
     * element-ID order, as a box sends them. */
    static const uint8_t tim[4] = {0x00,0x01,0x00,0x00};
    static const uint8_t country[6] = {'F','R',0x20, 0x01,0x0d,0x14};
    static const uint8_t erp = 0x00;
    p = put_ie(p, 5, tim, sizeof(tim));
    p = put_ie(p, 7, country, sizeof(country));
    p = put_ie(p, 42, &erp, 1);
  }
  p = put_ie(p, IEEE80211_ELEMID_XRATES, xrates, sizeof(xrates));
  p = put_rsn_ie(p, a);
  p = put_wpa_ie(p, a);
  p = put_rsnxe(p, a);
  if(a->livebox) {
    /* HT Capabilities (26 bytes) and Operation (22), Extended Capabilities,
     * WMM parameters, a WPS element of the usual size, and a Broadcom vendor
     * element: the order and lengths of a Wi-Fi 5 box on its 2.4 GHz radio. */
    static const uint8_t htcap[26] = {0xef,0x19,0x17,0xff,0xff,0,0,0,0,0,0,0,0,0,
                                      0,0,0,0,0,0,0,0,0,0,0,0};
    uint8_t htop[22] = {0};
    static const uint8_t extcap[8] = {0x04,0x00,0x08,0x00,0x00,0x00,0x00,0x40};
    static const uint8_t wmm[24] = {0x00,0x50,0xf2,0x02,0x01,0x01,0x80,0x00,
                                    0x03,0xa4,0x00,0x00,0x27,0xa4,0x00,0x00,
                                    0x42,0x43,0x5e,0x00,0x62,0x32,0x2f,0x00};
    static const uint8_t wps[] = {0x00,0x50,0xf2,0x04,
      0x10,0x4a,0x00,0x01,0x10, 0x10,0x44,0x00,0x01,0x02,
      0x10,0x3b,0x00,0x01,0x03,
      0x10,0x47,0x00,0x10, 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,
      0x10,0x21,0x00,0x07,'S','a','g','e','m','c','o',
      0x10,0x23,0x00,0x09,'L','i','v','e','b','o','x',' ','5',
      0x10,0x24,0x00,0x01,'5',
      0x10,0x42,0x00,0x01,'0',
      0x10,0x54,0x00,0x08,0x00,0x06,0x00,0x50,0xf2,0x04,0x00,0x01,
      0x10,0x11,0x00,0x09,'L','i','v','e','b','o','x',' ','5',
      0x10,0x08,0x00,0x02,0x20,0x08,
      0x10,0x3c,0x00,0x01,0x01,
      0x10,0x49,0x00,0x06,0x00,0x37,0x2a,0x00,0x01,0x20};
    static const uint8_t brcm[7] = {0x00,0x10,0x18,0x02,0x00,0x00,0x1c};
    htop[0] = a->channel;
    p = put_ie(p, 45, htcap, sizeof(htcap));
    p = put_ie(p, 61, htop, sizeof(htop));
    p = put_ie(p, 127, extcap, sizeof(extcap));
    p = put_ie(p, IEEE80211_ELEMID_VENDOR, wmm, sizeof(wmm));
    p = put_ie(p, IEEE80211_ELEMID_VENDOR, wps, sizeof(wps));
    p = put_ie(p, IEEE80211_ELEMID_VENDOR, brcm, sizeof(brcm));
  }

  return (uint32_t)(p - out);
}

/* The integrity group key, for 802.11w. Fixed, like vap_gtk: this is a
 * simulator, and a key nobody can predict is a key nobody can debug. */
static uint8_t vap_igtk[16] = {
  0x40,0x41,0x42,0x43,0x44,0x45,0x46,0x47,
  0x48,0x49,0x4a,0x4b,0x4c,0x4d,0x4e,0x4f
};
static uint8_t vap_ipn[6] = { 1, 0, 0, 0, 0, 0 };

static uint32_t build_auth_resp(uint8_t *out, const struct sim_ap *a,
                                uint16_t status)
{
  struct ieee80211_frame *fr = (struct ieee80211_frame *)out;
  uint8_t *p = out + sizeof(*fr);

  memset(fr, 0, sizeof(*fr));
  fr->i_fc[0] = IEEE80211_FC0_TYPE_MGT | IEEE80211_FC0_SUBTYPE_AUTH;
  fr->i_fc[1] = IEEE80211_FC1_DIR_NODS;
  memcpy(fr->i_addr1, rt2501_mac, IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr2, a->bssid, IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr3, a->bssid, IEEE80211_ADDR_LEN);

  *p++ = 0x00; *p++ = 0x00;                     /* open system */
  *p++ = 0x02; *p++ = 0x00;                     /* sequence 2  */
  *p++ = status & 0xff; *p++ = (status >> 8) & 0xff;

  return (uint32_t)(p - out);
}

/* ------------------------------------------------- SAE, the AP's half ---
 *
 * The rabbit's SAE is in ../crypto/sae.c and so is this; the two halves run
 * the same code with the roles swapped. test_sae.c says at length what that
 * does and does not prove, and the same caveat applies here with one thing
 * added: this exchange goes over the emulated air, through the rabbit's own
 * ieee80211.c, its own state machine and its own four-way handshake. So it
 * proves the *integration* -- frame layout, sequence numbers, the PMK
 * reaching eapol, the association completing -- which is exactly what the
 * host test cannot reach and what a wrong byte offset would break.
 *
 * It still does not prove interoperability with a UniFi.
 */
static sae_ctx vap_sae;
static int vap_sae_live;
/* What the last SAE commit this AP processed used: 1 = hash-to-element,
 * 2 = hunting and pecking, 0 = none yet. The scenario asserts it with
 * `expect-sae`, so a transition-mode run cannot pass on the wrong one. */
int vap_last_sae_mode;

static void vap_sae_rng(uint8_t *out, uint32_t len, void *arg)
{
  /* Deterministic, so a failing scenario replays identically. */
  static uint32_t st = 0x1d92164f;
  uint32_t i;
  (void)arg;
  for(i=0;i<len;i++) {
    st ^= st << 13; st ^= st >> 17; st ^= st << 5;
    out[i] = (uint8_t)(st >> 19);
  }
}

static uint32_t build_auth_sae_status(uint8_t *out, const struct sim_ap *a,
                                     uint16_t seq, uint16_t status,
                                     const uint8_t *body, uint32_t blen);

static uint32_t build_auth_sae(uint8_t *out, const struct sim_ap *a,
                               uint16_t seq, const uint8_t *body,
                               uint32_t blen)
{
  struct ieee80211_frame *fr = (struct ieee80211_frame *)out;
  uint8_t *p = out + sizeof(*fr);

  memset(fr, 0, sizeof(*fr));
  fr->i_fc[0] = IEEE80211_FC0_TYPE_MGT | IEEE80211_FC0_SUBTYPE_AUTH;
  fr->i_fc[1] = IEEE80211_FC1_DIR_NODS;
  memcpy(fr->i_addr1, rt2501_mac, IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr2, a->bssid, IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr3, a->bssid, IEEE80211_ADDR_LEN);

  *p++ = 0x03; *p++ = 0x00;                       /* algorithm 3 = SAE */
  *p++ = seq & 0xff; *p++ = (seq >> 8) & 0xff;
  *p++ = 0x00; *p++ = 0x00;                       /* success */
  memcpy(p, body, blen);
  p += blen;

  return (uint32_t)(p - out);
}

static uint32_t build_auth_sae_status(uint8_t *out, const struct sim_ap *a,
                                      uint16_t seq, uint16_t status,
                                      const uint8_t *body, uint32_t blen)
{
  uint32_t n = build_auth_sae(out, a, seq, body, blen);
  uint8_t *st = out + sizeof(struct ieee80211_frame) + 4;
  st[0] = status & 0xff;
  st[1] = (status >> 8) & 0xff;
  return n;
}

static uint32_t build_assoc_resp(uint8_t *out, const struct sim_ap *a,
                                 uint16_t status, uint16_t aid)
{
  struct ieee80211_frame *fr = (struct ieee80211_frame *)out;
  uint8_t *p = out + sizeof(*fr);
  uint16_t capinfo = IEEE80211_CAPINFO_ESS;
  static const uint8_t rates[8] = {0x82,0x84,0x8b,0x96,0x24,0x30,0x48,0x6c};

  if(ap_privacy(a)) capinfo |= IEEE80211_CAPINFO_PRIVACY;

  memset(fr, 0, sizeof(*fr));
  fr->i_fc[0] = IEEE80211_FC0_TYPE_MGT | IEEE80211_FC0_SUBTYPE_ASSOC_RESP;
  fr->i_fc[1] = IEEE80211_FC1_DIR_NODS;
  memcpy(fr->i_addr1, rt2501_mac, IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr2, a->bssid, IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr3, a->bssid, IEEE80211_ADDR_LEN);

  *p++ = capinfo & 0xff; *p++ = (capinfo >> 8) & 0xff;
  *p++ = status & 0xff;  *p++ = (status >> 8) & 0xff;
  *p++ = aid & 0xff;     *p++ = (aid >> 8) & 0xff;
  p = put_ie(p, IEEE80211_ELEMID_RATES, rates, sizeof(rates));

  return (uint32_t)(p - out);
}

static const uint8_t vap_broadcast[IEEE80211_ADDR_LEN] = {0xff,0xff,0xff,0xff,0xff,0xff};

/* Whether this association carries 802.11w: the AP handed the rabbit an
 * IGTK in message 3 (see vap_send_msg3), so every deauthenticate it sends
 * from now on has to be signed, and an unsigned one is somebody else's. */
static int ap_pmf_negotiated(int ap);

static uint32_t build_deauth_to(uint8_t *out, const struct sim_ap *a,
                                int disassoc, uint16_t reason,
                                const uint8_t *dest)
{
  struct ieee80211_frame *fr = (struct ieee80211_frame *)out;
  uint8_t *p = out + sizeof(*fr);

  memset(fr, 0, sizeof(*fr));
  fr->i_fc[0] = IEEE80211_FC0_TYPE_MGT
              | (disassoc ? IEEE80211_FC0_SUBTYPE_DISASSOC
                          : IEEE80211_FC0_SUBTYPE_DEAUTH);
  fr->i_fc[1] = IEEE80211_FC1_DIR_NODS;
  memcpy(fr->i_addr1, dest, IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr2, a->bssid, IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr3, a->bssid, IEEE80211_ADDR_LEN);

  *p++ = reason & 0xff; *p++ = (reason >> 8) & 0xff;

  return (uint32_t)(p - out);
}

static uint32_t build_deauth(uint8_t *out, const struct sim_ap *a,
                             int disassoc, uint16_t reason)
{
  return build_deauth_to(out, a, disassoc, reason, rt2501_mac);
}

/* The same frame with an 802.11w MMIE: element 76, length 16, then KeyID,
 * the packet number and eight bytes of MIC over the masked header and the
 * body with the MIC field zeroed. */
static uint32_t build_deauth_protected_to(uint8_t *out, struct sim_ap *a,
                                          int disassoc, uint16_t reason,
                                          const uint8_t *dest)
{
  uint32_t n = build_deauth_to(out, a, disassoc, reason, dest);
  uint8_t *body = out + sizeof(struct ieee80211_frame);
  uint32_t blen = n - sizeof(struct ieee80211_frame);
  uint8_t *mmie = body + blen;
  int i;

  /* Bump the packet number: a replay of the previous one must not pass. */
  for(i = 0; i < 6; i++) if(++vap_ipn[i]) break;

  *mmie++ = 76;
  *mmie++ = 16;
  *mmie++ = 0x04; *mmie++ = 0x00;          /* key id 4 */
  memcpy(mmie, vap_ipn, 6);
  mmie += 6;
  memset(mmie, 0, 8);
  blen += 18;

  bip_cmac_128(body + blen - 8, vap_igtk, out, body, blen);
  return sizeof(struct ieee80211_frame) + blen;
}

static uint32_t build_deauth_protected(uint8_t *out, struct sim_ap *a,
                                       int disassoc, uint16_t reason)
{
  return build_deauth_protected_to(out, a, disassoc, reason, rt2501_mac);
}

static const char *cipher_name(uint8_t suite)
{
  switch(suite) {
    case 0x00: return "none(0)";
    case 0x01: return "WEP-40";
    case 0x02: return "TKIP";
    case 0x04: return "CCMP";
    case 0x05: return "WEP-104";
    default:   return "?";
  }
}

/**
 * @brief Report the cipher suites a station asks for.
 *
 * Worth printing on every association and not only the first. The RSN
 * element is built in ieee80211_associate() out of ieee80211_encryption, and
 * that function *modifies* the variable it reads — its own comment calls the
 * arithmetic a hack. If a second association ever advertises something
 * different from the first, this is where it shows, and the difference
 * between a rabbit that rejoins and one that goes amber until it is unplugged
 * is exactly one association too many.
 */
static void vap_report_rsn(struct sim_ap *a, const uint8_t *frame,
                           uint32_t length)
{
  const uint8_t *ie = frame + sizeof(struct ieee80211_frame) + 4;
  const uint8_t *end = frame + length;

  a->sta_rsnxe_len = 0;
  a->sta_wpa1_group = a->sta_wpa1_pairwise = 0;
  vap_stats.assoc_requests++;
  while(ie + 2 <= end && ie + 2 + ie[1] <= end) {
    if(ie[0] == SAE_RSNXE_ID && 2 + ie[1] <= sizeof a->sta_rsnxe) {
      /* The RSN Extension element: kept whole, because hostapd compares
       * it with the one in message 2 as it compares the RSN IE. */
      a->sta_rsnxe_len = (uint8_t)(2 + ie[1]);
      memcpy(a->sta_rsnxe, ie, a->sta_rsnxe_len);
      sim_log("AP %s: the rabbit's association request carries an RSNXE%s",
              macstr(a->bssid),
              (ie[1] >= 1 && (ie[2] & SAE_RSNXE_H2E_BIT)) ? " claiming SAE H2E" : "");
    }
    if(ie[0] == IEEE80211_ELEMID_RSN && ie[1] >= 16) {
      const uint8_t *p = &ie[2];
      uint16_t version = (uint16_t)(p[0] | (p[1] << 8));
      uint8_t group = p[5];
      uint16_t nb_pairwise = (uint16_t)(p[6] | (p[7] << 8));
      uint8_t pairwise = (nb_pairwise > 0) ? p[11] : 0;
      /* After the pairwise list: the AKM count, the AKM suites, and the
       * RSN capabilities, which is where MFPC lives. hostapd keeps this IE
       * and insists that message 2 of the handshake repeats it exactly
       * (wpa_compare_rsn_ie); so does this AP, from 2026-11-08. */
      uint32_t akm_off = 8 + 4 * nb_pairwise;
      uint16_t nb_akm = (ie[1] >= akm_off + 2)
                        ? (uint16_t)(p[akm_off] | (p[akm_off + 1] << 8)) : 0;
      uint8_t akm = (nb_akm > 0 && ie[1] >= akm_off + 6) ? p[akm_off + 5] : 0;
      uint32_t caps_off = akm_off + 2 + 4 * nb_akm;
      uint16_t caps = (ie[1] >= caps_off + 2)
                      ? (uint16_t)(p[caps_off] | (p[caps_off + 1] << 8)) : 0;
      sim_log("AP %s: the rabbit asks for RSN version %u, group %s, "
              "%u pairwise, first %s, AKM %s, capabilities 0x%04x%s",
              macstr(a->bssid), version, cipher_name(group), nb_pairwise,
              cipher_name(pairwise), akm == 8 ? "SAE" : akm == 2 ? "PSK" : "?",
              caps, (caps & 0x0080) ? " (MFPC)" : "");
      a->sta_akm = akm;
      a->sta_rsn_len = (uint8_t)((2 + ie[1] <= sizeof a->sta_rsn) ? 2 + ie[1] : 0);
      if(a->sta_rsn_len) memcpy(a->sta_rsn, ie, a->sta_rsn_len);
      if(group == 0 || pairwise == 0)
        sim_note_failure("an association request advertising cipher suite 0, "
                         "which is not a cipher");
    }
    if(ie[0] == IEEE80211_ELEMID_VENDOR && ie[1] >= 22) {
      sim_log("AP %s: the rabbit asks for WPA1, group %s, first pairwise %s",
              macstr(a->bssid), cipher_name(ie[2 + 7]), cipher_name(ie[2 + 13]));
      a->sta_wpa1_group = ie[2 + 7];
      a->sta_wpa1_pairwise = ie[2 + 13];
    }
    ie += 2 + ie[1];
  }
}

/* --- the four-way handshake, from the access point's side -------------- */

/* The pairwise master key, which both ends must already share: the rabbit
 * gets it through netAuth (eapol_init() copies ieee80211_key straight into
 * pmk, so the rabbit is configured with a PMK and not a passphrase), and the
 * harness derives it from the scenario's passphrase with the firmware's own
 * mypassword_to_pmk(). */
static uint8_t vap_pmk[EAPOL_MASTER_KEY_LENGTH];
static int vap_pmk_set;

enum {
  HS_IDLE,        /* nothing started                       */
  HS_SENT_MSG1,   /* waiting for message 2                 */
  HS_SENT_MSG3,   /* waiting for message 4                 */
  HS_DONE,
};

struct vap_handshake {
  int      stage;
  int      secure;      /* message 4 received: everything to the station
                           is encrypted from here on (Protected bit set) */
  uint8_t  gtk_index;
  int      rekey_pending;
  uint8_t  anonce[EAPOL_NONCE_LENGTH];
  uint8_t  snonce[EAPOL_NONCE_LENGTH];
  /* 64 bytes of PTK, in a buffer of 80, and the twenty extra are not
   * padding. prf() writes whole 20-byte SHA-1 blocks: for a 64-byte output
   * it runs (64+19)/20 = 4 times and writes 80. The firmware knows -- its
   * own ptk_buffer is 80 and it copies 64 out of it -- and this AP did not,
   * so every PTK derivation overran into the field that follows.
   *
   * That field was the replay counter, so each handshake left the AP's
   * counter set to sixteen bytes of HMAC. The counters then ran backwards
   * between frames, the firmware correctly rejected message 3 as a replay,
   * and the rabbit sat in EAPOL with an orange belly. On 2026-11-07 that was
   * read as the Wi-Fi fault we were hunting on real hardware. It was this. */
  uint8_t  ptk[EAPOL_PTK_LENGTH + 20];   /* kck[16] kek[16] tk[16] mic[16] */
  uint64_t replay;
  /* The temporal key the AP transmits and receives under: installed when
     message 4 arrives, so during a rekey it is still the previous one --
     exactly the window in which a station that installed at message 2 is
     on the wrong key. */
  uint8_t  tk_live[16];
  int      tk_live_set;
  /* The packet numbers this AP transmits with: one counter per key, raised
     before each protected frame, so the first frame under a key is PN 1.
     The pairwise one restarts when a new temporal key is installed; the
     group one belongs to the BSS and restarts only with a new group key. */
  uint64_t pn_ptk;
  uint64_t pn_gtk;
};

static struct vap_handshake vap_hs[SIM_MAX_APS];

/* The last protected data frame sent to the station and the last sent to a
   group address, as queued: what `replay` sends again. */
static struct vap_queued vap_last_uc, vap_last_gr;
static int vap_last_uc_set, vap_last_gr_set;

static uint64_t vap_rxd_pn(const struct vap_queued *q)
{
  return ((uint64_t)q->eiv << 16) | (q->iv & 0xffff);
}

/* The receive descriptor of a protected data frame the AP sends now. */
static void vap_stamp_pn(struct vap_queued *q)
{
  int ap = ap_index_for_bssid(q->data + 10);
  int group = q->data[4] & 1;
  struct vap_handshake *hs;
  uint64_t pn;
  uint8_t keyid;
  int tkip;

  if(ap < 0) return;
  hs = &vap_hs[ap];
  switch(sim.aps[ap].security) {
    case SIM_SEC_WPA_TKIP:
    case SIM_SEC_WPA2_TKIP:  tkip = 1; break;
    case SIM_SEC_WPA2_MIXED: tkip = group; break;
    default:                 tkip = 0; break;
  }
  pn = group ? ++hs->pn_gtk : ++hs->pn_ptk;
  keyid = group ? (hs->gtk_index ? hs->gtk_index : 1) : 0;
  if(tkip) {
    /* TKIP's eight bytes are TSC1 WEPSeed TSC0 KeyID | TSC2..TSC5. */
    uint8_t tsc0 = (uint8_t)pn, tsc1 = (uint8_t)(pn >> 8);
    q->alg = RT2501_CIPHER_TKIP;
    q->iv = (uint32_t)tsc1 | ((uint32_t)((tsc1 | 0x20) & 0x7f) << 8)
          | ((uint32_t)tsc0 << 16) | ((uint32_t)(0x20 | (keyid << 6)) << 24);
  } else {
    q->alg = RT2501_CIPHER_AES;
    q->iv = (uint32_t)(pn & 0xffff) | ((uint32_t)(0x20 | (keyid << 6)) << 24);
  }
  q->eiv = (uint32_t)(pn >> 16);
  if(group) { vap_last_gr = *q; vap_last_gr_set = 1; }
  else      { vap_last_uc = *q; vap_last_uc_set = 1; }
}

/* A group key the AP hands out. Fixed rather than random so a transcript can
 * be compared byte for byte between runs. */
/* Whether the group rekey sets the Key Ack bit. The standard says it must
 * not — IEEE 802.11-2016 table 12-8 gives Key Ack 0 for group key message 1 —
 * but eapol_input()'s group branch tests for 1, so an AP that follows the
 * standard has its rekeys dropped. Settable so the emulator can demonstrate
 * both. */
static int vap_rekey_set_ack;

void vap_rekey_ack(int on) { vap_rekey_set_ack = on; }

static const uint8_t vap_gtk[16] = {
  0x47,0x54,0x4b,0x00,0x11,0x22,0x33,0x44,
  0x55,0x66,0x77,0x88,0x99,0xaa,0xbb,0xcc
};

/* The passphrase's PMK, kept apart from SAE's: hostapd keys every PSK
   association with the former whatever SAE did before, and a rabbit that
   falls back from SAE to PSK on the same AP must meet that one. */
static uint8_t vap_psk_pmk[EAPOL_MASTER_KEY_LENGTH];

void vap_set_pmk(const uint8_t *pmk)
{
  memcpy(vap_pmk, pmk, EAPOL_MASTER_KEY_LENGTH);
  memcpy(vap_psk_pmk, pmk, EAPOL_MASTER_KEY_LENGTH);
  vap_pmk_set = 1;
}

/* The EAPOL-Key body is 95 bytes before the key data. The firmware's
 * `struct eapol_key_frame` declares a 24-byte key_data member inside itself,
 * so sizeof() is 24 too many for this purpose. */
#define EAPOL_KEY_BODY_LENGTH (sizeof(struct eapol_key_frame) - EAPOL_RSN_LENGTH)

static int vap_desc_ver(const struct sim_ap *a)
{
  /* 2 when the pairwise cipher is CCMP, so the MIC is HMAC-SHA1; 1 for TKIP,
   * where it is HMAC-MD5. eapol_input_msg1() reads this field to decide which
   * cipher the AP is actually using, so it has to be right.
   *
   * And 0 after SAE. 802.11-2020 12.7.3 reserves versions 1 and 2 for the
   * AKMs that predate it; for 00-0F-AC:8 the field is 0 and Table 12-10
   * gives the schedule: KDF-SHA-256 for the PTK, HMAC-SHA-256 truncated to
   * 128 bits for the MIC (hostapd: wpa_use_akm_defined()). Until 2026-11-08
   * this AP answered a SAE authentication with version 2, so every WPA3
   * scenario proved the handshake on WPA2's schedule -- which a real access
   * point does not run, and which is why the hardware could never have
   * finished what the emulator finished. */
  if(a->sae_auth) return 0;
  switch(a->security) {
    case SIM_SEC_WPA_TKIP:
    case SIM_SEC_WPA2_TKIP:
      return 1;
    default:
      return 2;
  }
}

static int vap_is_wpa2(const struct sim_ap *a)
{
  return a->security >= SIM_SEC_WPA2_TKIP;
}

static void vap_put_replay(uint8_t *dst, uint64_t counter)
{
  for(int i = 0; i < EAPOL_RPC_LENGTH; i++)
    dst[EAPOL_RPC_LENGTH - 1 - i] = (uint8_t)(counter >> (8 * i));
}

/**
 * @brief Sign an EAPOL-Key frame the way the rabbit will check it.
 *
 * Over the EAPOL header and body — everything from the version byte — for
 * body_length + 4 bytes, with the MIC field zeroed. eapol_input_msg3() checks
 * it over exactly that span, so getting the length wrong here looks from the
 * rabbit's side like a wrong password.
 */
static void vap_sign(struct eapol_frame *fr, uint32_t body_length,
                     const uint8_t *kck, int desc_ver)
{
  uint8_t *eapol = (uint8_t *)fr + LLC_LENGTH;

  memset(fr->key_frame.key_mic, 0, EAPOL_KEYMIC_LENGTH);
  if(desc_ver == 0) {
    /* AKM 8 (SAE): AES-128-CMAC, as hostapd's wpa_eapol_key_mic() --
       "EAPOL-Key MIC using AES-CMAC (AKM-defined - SAE)". */
    aes_cmac(fr->key_frame.key_mic, kck, eapol, body_length + 4);
  } else if(desc_ver == 2) {
    uint8_t full[20];
    hmac_sha1(kck, EAPOL_MICK_LENGTH, eapol, body_length + 4, full);
    memcpy(fr->key_frame.key_mic, full, EAPOL_KEYMIC_LENGTH);
  } else {
    hmac_md5(kck, EAPOL_MICK_LENGTH, eapol, body_length + 4,
             fr->key_frame.key_mic);
  }
}

/**
 * @brief Wrap a payload in an 802.11 data frame from the AP to the rabbit.
 *
 * From DS: addr1 is the rabbit, addr2 the BSSID, addr3 whoever originally
 * sent it. ieee80211_input_data() refuses any other combination in managed
 * mode, and takes addr3 as the source MAC it reports upwards, which is how
 * the gateway's own MAC reaches the bytecode's ARP table.
 */
static uint32_t vap_wrap_data(uint8_t *out, const struct sim_ap *a,
                              const uint8_t *source_mac,
                              const uint8_t *body, uint32_t body_length)
{
  struct ieee80211_frame *fr = (struct ieee80211_frame *)out;

  memset(fr, 0, sizeof(*fr));
  fr->i_fc[0] = IEEE80211_FC0_TYPE_DATA | IEEE80211_FC0_SUBTYPE_DATA;
  fr->i_fc[1] = IEEE80211_FC1_DIR_FROMDS;
  /* Encrypted on the air once the AP holds a PTK, and the Protected bit
   * says so. The body stays in clear here, as it is past the RT2573, which
   * decrypts in hardware and strips the IV but leaves the header alone. */
  if(vap_hs[a - sim.aps].secure) fr->i_fc[1] |= IEEE80211_FC1_PROTECTED;
  memcpy(fr->i_addr1, rt2501_mac, IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr2, a->bssid, IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr3, source_mac, IEEE80211_ADDR_LEN);
  memcpy(out + sizeof(*fr), body, body_length);
  return (uint32_t)sizeof(*fr) + body_length;
}

/**
 * @brief Send an Ethernet payload to the rabbit, from the AP it is on.
 *
 * What the gateway in gw.c uses. Silently does nothing when the rabbit is not
 * associated anywhere, which is correct rather than convenient: a packet sent
 * to a station that is not on the air does not arrive.
 */
void vap_to_station(const uint8_t *source_mac, const uint8_t *body,
                    uint32_t body_length)
{
  uint8_t out[VAP_FRAME_MAX];
  uint32_t n;

  for(int i = 0; i < sim.nb_aps; i++) {
    if(!sim.aps[i].associated || !ap_audible(&sim.aps[i])) continue;
    if(sizeof(struct ieee80211_frame) + body_length > sizeof(out)) {
      sim_log("vap: a %u-byte payload will not fit in a frame", body_length);
      return;
    }
    n = vap_wrap_data(out, &sim.aps[i], source_mac, body, body_length);
    queue_frame(out, n, sim.aps[i].rssi, sim.aps[i].channel);
    vap_stats.data_to_sta++;
    return;
  }
}

static void vap_send_msg1(int ap)
{
  struct sim_ap *a = &sim.aps[ap];
  struct vap_handshake *hs = &vap_hs[ap];
  uint8_t body[sizeof(struct eapol_frame) + 64];
  uint8_t out[VAP_FRAME_MAX];
  struct eapol_frame *fr = (struct eapol_frame *)body;
  uint32_t body_length = (uint32_t)EAPOL_KEY_BODY_LENGTH;
  uint32_t n;

  if(!vap_pmk_set) {
    sim_log("AP %s: no PMK, cannot start a handshake", macstr(a->bssid));
    sim_note_failure("the harness never handed the virtual AP a PMK");
    return;
  }

  memset(body, 0, sizeof(body));
  /* A fresh ANonce and the next replay counter -- and the counter has to keep
   * going up across handshakes, not restart. It used to be set to 1 here,
   * which made a pairwise rekey on a live association arrive with a counter
   * the rabbit had already seen: eapol_input() rejects it as a replay long
   * before eapol_input_msg1() looks at the state. Two runs then agreed that
   * the rekey was ignored, and the access point was the one at fault.
   *
   * The nonce is derived from the counter rather than random, so a transcript
   * is comparable between runs and a reply computed from the *previous*
   * handshake's nonce is visible. */
  hs->replay++;
  for(uint32_t i = 0; i < EAPOL_NONCE_LENGTH; i++)
    hs->anonce[i] = (uint8_t)(0xa0 + i + 0x20 * (hs->replay & 3));

  memcpy(fr->llc, eapol_llc, LLC_LENGTH);
  fr->protocol_version = vap_is_wpa2(a) ? EAPOL_VERSION2 : EAPOL_VERSION;
  fr->packet_type = EAPOL_TYPE_KEY;
  fr->body_length[0] = (uint8_t)((body_length >> 8) & 0xff);
  fr->body_length[1] = (uint8_t)(body_length & 0xff);

  fr->key_frame.descriptor_type =
      vap_is_wpa2(a) ? EAPOL_DTYPE_WPA2KEY : EAPOL_DTYPE_WPAKEY;
  fr->key_frame.key_info.key_desc_ver = vap_desc_ver(a);
  fr->key_frame.key_info.key_type = 1;      /* pairwise */
  fr->key_frame.key_info.key_ack  = 1;
  fr->key_frame.key_length[0] = 0;
  fr->key_frame.key_length[1] = 16;
  vap_put_replay(fr->key_frame.replay_counter, hs->replay);
  memcpy(fr->key_frame.key_nonce, hs->anonce, EAPOL_NONCE_LENGTH);
  /* No MIC on message 1: the station has no PTK yet. */

  n = vap_wrap_data(out, a, a->bssid, body, LLC_LENGTH + 4 + body_length);
  sim_log("AP %s: EAPOL 1/4, ANonce %02x..%02x, key_desc_ver %d",
          macstr(a->bssid), hs->anonce[0],
          hs->anonce[EAPOL_NONCE_LENGTH - 1], vap_desc_ver(a));
  queue_frame(out, n, a->rssi, a->channel);
  vap_stats.eapol_to_sta++;
  hs->stage = HS_SENT_MSG1;
}

static void vap_send_msg3(int ap)
{
  struct sim_ap *a = &sim.aps[ap];
  struct vap_handshake *hs = &vap_hs[ap];
  uint8_t body[sizeof(struct eapol_frame) + 128];
  uint8_t out[VAP_FRAME_MAX];
  struct eapol_frame *fr = (struct eapol_frame *)body;
  uint8_t *key_data = (uint8_t *)&fr->key_frame + EAPOL_KEY_BODY_LENGTH;
  uint32_t key_data_length = 0;
  uint32_t body_length;
  uint32_t n;

  memset(body, 0, sizeof(body));
  hs->replay++;

  if(vap_is_wpa2(a)) {
    /* WPA2 delivers the group key in message 3, as a KDE inside the key
     * data, wrapped with the KEK. This is the path crypto/aes128.c and the
     * wpa2_gtk modification exist for, and it was previously only reachable
     * by flashing a rabbit and watching whether broadcast traffic arrived. */
    uint8_t kde[24 + 32];
    uint8_t *p = kde;
    uint32_t klen;
    *p++ = 0xdd;
    *p++ = 0x16;                                  /* 4 OUI + 2 + 16 */
    *p++ = 0x00; *p++ = 0x0f; *p++ = 0xac;        /* RSN OUI */
    *p++ = 0x01;                                  /* data type 1: GTK */
    *p++ = 0x01;                                  /* key id 1 */
    *p++ = 0x00;                                  /* reserved */
    memcpy(p, vap_gtk, sizeof(vap_gtk));
    p += sizeof(vap_gtk);

    /* And the IGTK, when this AP protects management frames: KDE type 9,
     * KeyID(2) + IPN(6) + the 16-byte key. The rabbit needs it to tell a
     * real deauthenticate from a forged one -- without it, 802.11w is just
     * a bit advertised in the RSN IE. */
    if(a->pmf || a->security == SIM_SEC_WPA3_SAE) {
      *p++ = 0xdd;
      *p++ = 0x1c;                                /* 4 OUI + 2 + 6 + 16 */
      *p++ = 0x00; *p++ = 0x0f; *p++ = 0xac;
      *p++ = 0x09;                                /* data type 9: IGTK */
      *p++ = 0x04; *p++ = 0x00;                   /* key id 4 */
      memcpy(p, vap_ipn, 6);                      /* IPN */
      p += 6;
      memcpy(p, vap_igtk, 16);
      p += 16;
    }

    klen = (uint32_t)(p - kde);
    /* RFC 3394 wraps multiples of 8. */
    while(klen % 8) kde[klen++] = 0xdd, kde[klen-1] = 0x00;

    if(!vap_aes_key_wrap(hs->ptk + 16, kde, klen, key_data)) {
      sim_note_failure("the AP could not wrap the group key");
      return;
    }
    key_data_length = klen + 8;
  }

  body_length = (uint32_t)EAPOL_KEY_BODY_LENGTH + key_data_length;

  memcpy(fr->llc, eapol_llc, LLC_LENGTH);
  fr->protocol_version = vap_is_wpa2(a) ? EAPOL_VERSION2 : EAPOL_VERSION;
  fr->packet_type = EAPOL_TYPE_KEY;
  fr->body_length[0] = (uint8_t)((body_length >> 8) & 0xff);
  fr->body_length[1] = (uint8_t)(body_length & 0xff);

  fr->key_frame.descriptor_type =
      vap_is_wpa2(a) ? EAPOL_DTYPE_WPA2KEY : EAPOL_DTYPE_WPAKEY;
  fr->key_frame.key_info.key_desc_ver = vap_desc_ver(a);
  fr->key_frame.key_info.key_type = 1;
  fr->key_frame.key_info.install  = 1;
  fr->key_frame.key_info.key_ack  = 1;
  fr->key_frame.key_info.key_mic  = 1;
  fr->key_frame.key_info.secure   = 1;
  fr->key_frame.key_info.ekd      = vap_is_wpa2(a) ? 1 : 0;
  fr->key_frame.key_length[0] = 0;
  fr->key_frame.key_length[1] = 16;
  vap_put_replay(fr->key_frame.replay_counter, hs->replay);
  memcpy(fr->key_frame.key_nonce, hs->anonce, EAPOL_NONCE_LENGTH);
  key_data[-2] = (uint8_t)((key_data_length >> 8) & 0xff);
  key_data[-1] = (uint8_t)(key_data_length & 0xff);

  vap_sign(fr, body_length, hs->ptk, vap_desc_ver(a));

  n = vap_wrap_data(out, a, a->bssid, body, LLC_LENGTH + 4 + body_length);
  sim_log("AP %s: EAPOL 3/4, %u bytes of key data%s", macstr(a->bssid),
          key_data_length, key_data_length ? " (wrapped GTK)" : "");
  queue_frame(out, n, a->rssi, a->channel);
  vap_stats.eapol_to_sta++;
  hs->stage = HS_SENT_MSG3;
}

/**
 * @brief An EAPOL-Key frame arriving from the rabbit.
 *
 * Message 2 carries the SNonce, which is the last thing the AP needs to
 * derive the PTK; from there the MIC on the rabbit's own frame can be
 * verified, and a mismatch is reported rather than ignored, because that is
 * the difference between "the password is wrong" and "the derivation is".
 */
/**
 * @brief What hostapd answered: frames to send, keys it installed, the port.
 *
 * Its EAPOL-Key frames go out as they are. The pairwise key it installs
 * (wpa_auth.c sets it on message 4) becomes the key this AP transmits and
 * receives under, so a rabbit that derived another one is deaf from then
 * on, as on the air; its group key is kept to compare with the one the
 * rabbit unwraps from message 3.
 */
static void vap_hostapd_lines(int ap, const char *reply)
{
  struct sim_ap *a = &sim.aps[ap];
  struct vap_handshake *hs = &vap_hs[ap];
  const char *l = reply;

  for(; l != NULL && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
    if(!strncmp(l, "IE ", 3)) {
      vap_hostapd_ie_len = unhex(l + 3, vap_hostapd_ie, sizeof(vap_hostapd_ie));
    } else if(!strncmp(l, "EAPOL ", 6)) {
      uint8_t body[LLC_LENGTH + 600], out[VAP_FRAME_MAX];
      uint32_t el, n;
      memcpy(body, eapol_llc, LLC_LENGTH);
      el = unhex(l + 6, body + LLC_LENGTH, 600);
      n = vap_wrap_data(out, a, a->bssid, body, LLC_LENGTH + el);
      /* Key Information, bytes 5 and 6: MIC and Secure tell 1/4 from 3/4. */
      sim_log("AP %s: hostapd sends EAPOL-Key %s, %u bytes, key information 0x%02x%02x",
              macstr(a->bssid),
              el > 6 && (body[LLC_LENGTH + 5] & 0x01) ? ((body[LLC_LENGTH + 6] & 0x08) ? "3/4" : "group 1/2")
                                                      : "1/4",
              el, el > 6 ? body[LLC_LENGTH + 5] : 0, el > 6 ? body[LLC_LENGTH + 6] : 0);
      queue_frame(out, n, a->rssi, a->channel);
      vap_stats.eapol_to_sta++;
      hs->stage = HS_SENT_MSG1;
    } else if(!strncmp(l, "KEY ", 4)) {
      uint8_t addr[6], key[32];
      int idx = 0;
      uint32_t kl;
      unhex(l + 4, addr, 6);
      sscanf(l + 17, "%d", &idx);
      kl = unhex(strchr(l + 17, ' ') ? strchr(l + 17, ' ') + 1 : "", key, sizeof(key));
      if(!memcmp(addr, rt2501_mac, 6) && kl == 16) {
        if(!hs->tk_live_set || memcmp(hs->tk_live, key, 16) != 0) hs->pn_ptk = 0;
        memcpy(hs->tk_live, key, 16);
        hs->tk_live_set = 1;
        hs->secure = 1;
        sim_log("AP %s: hostapd installs the pairwise key (%02x%02x%02x%02x...)",
                macstr(a->bssid), key[0], key[1], key[2], key[3]);
      } else if(addr[0] == 0xff && idx >= 1 && idx <= 3) {   /* 4 and 5 are the IGTK's */
        memcpy(vap_hostapd_gtk, key, kl);
        vap_hostapd_gtk_len = kl;
        hs->gtk_index = (uint8_t)idx;
      }
    } else if(!strncmp(l, "AUTHORIZED 1", 12)) {
      hs->stage = HS_DONE;
      vap_hostapd_open = 1;
      vap_stats.mics_verified++;
      vap_stats.handshakes_completed++;
      sim_log("AP %s: hostapd: the four-way handshake is complete, the port is open",
              macstr(a->bssid));
    } else if(!strncmp(l, "DISCONNECT ", 11)) {
      int reason = atoi(l + 11);
      sim_log("AP %s: hostapd gives the station up, reason %d", macstr(a->bssid), reason);
      sim_note_failure("hostapd disconnected the rabbit during the handshake");
      vap_deauth(ap, 0, (uint16_t)reason);
    } else if(!strncmp(l, "LOG ", 4)) {
      sim_log("AP %s: hostapd: %.*s", macstr(a->bssid), (int)strcspn(l + 4, "\n"), l + 4);
    }
  }
}

static void vap_eapol_from_sta(int ap, const uint8_t *payload, uint32_t length)
{
  struct sim_ap *a = &sim.aps[ap];
  struct vap_handshake *hs = &vap_hs[ap];
  const struct eapol_frame *fr = (const struct eapol_frame *)payload;
  uint32_t body_length;

  if(length < LLC_LENGTH + 4 + EAPOL_KEY_BODY_LENGTH) {
    sim_log("AP %s: a %u-byte EAPOL frame, too short to be a key message",
            macstr(a->bssid), length);
    return;
  }
  body_length = ((uint32_t)fr->body_length[0] << 8) | fr->body_length[1];

  /* strict-eapol: the body is the key frame's fields and its key data,
   * nothing after (IEEE 802.1X Packet Body Length; 802.11 Key Data Length).
   * hostapd only checks that the key data fits; an authenticator that
   * wants the two to agree drops the frame, says nothing, and resends its
   * message 1 -- the station waits for a message 3 that never comes, which
   * is Lapinou's E1 k0 behind a Livebox 4 (issue #163, 2026-11-20). */
  if(a->strict_eapol) {
    uint32_t kdl = ((uint32_t)fr->key_frame.key_data_length[0] << 8)
                   | fr->key_frame.key_data_length[1];
    if(body_length != (uint32_t)EAPOL_KEY_BODY_LENGTH + kdl) {
      sim_log("AP %s: EAPOL from the station declares %u body bytes for %u of "
              "fields and key data -- dropped (strict-eapol)", macstr(a->bssid),
              body_length, (uint32_t)EAPOL_KEY_BODY_LENGTH + kdl);
      vap_stats.strict_drops++;
      return;
    }
  }

  if(hs->stage == HS_SENT_MSG1) {
    uint8_t mine[20];
    uint8_t received[EAPOL_KEYMIC_LENGTH];
    uint8_t copy[512];
    struct eapol_frame *scratch;

    int mic_ok = 0;

    memcpy(hs->snonce, fr->key_frame.key_nonce, EAPOL_NONCE_LENGTH);
    if(vap_desc_ver(a) == 0)
      vap_compute_ptk_akm(vap_pmk, hs->anonce, a->bssid, hs->snonce,
                          rt2501_mac, hs->ptk, EAPOL_PTK_LENGTH);
    else
      vap_compute_ptk(vap_pmk, hs->anonce, a->bssid, hs->snonce, rt2501_mac,
                      hs->ptk, EAPOL_PTK_LENGTH);
    sim_log("AP %s: EAPOL 2/4 received, PTK derived (KCK %02x%02x%02x%02x..., "
            "descriptor version %d)",
            macstr(a->bssid), hs->ptk[0], hs->ptk[1], hs->ptk[2], hs->ptk[3],
            vap_desc_ver(a));

    /* hostapd (wpa_receive, msg 2/4): the RSN IE in the key data must be
     * the one from the association request, byte for byte, or the station
     * is disconnected with reason 17. A rabbit that associates with AKM 8
     * and MFPC and then puts PSK and no capabilities in message 2 is
     * exactly what that check exists for. */
    if(a->sta_rsn_len) {
      uint32_t kdl = ((uint32_t)fr->key_frame.key_data_length[0] << 8)
                     | fr->key_frame.key_data_length[1];
      const uint8_t *kd = (const uint8_t *)fr + LLC_LENGTH + 4
                          + EAPOL_KEY_BODY_LENGTH;
      /* ...and the RSNXE after it, when the association request had one:
       * hostapd checks the two elements separately ("RSNXE from
       * (Re)AssocReq did not match the one in EAPOL-Key msg 2/4") and
       * disconnects either way, so one byte-for-byte comparison of both
       * is the same test. */
      uint8_t want_ies[sizeof a->sta_rsn + sizeof a->sta_rsnxe];
      uint32_t wl = a->sta_rsn_len;
      memcpy(want_ies, a->sta_rsn, a->sta_rsn_len);
      memcpy(want_ies + wl, a->sta_rsnxe, a->sta_rsnxe_len);
      wl += a->sta_rsnxe_len;
      if(LLC_LENGTH + 4 + EAPOL_KEY_BODY_LENGTH + kdl > length) kdl = 0;
      if(kdl != wl || memcmp(kd, want_ies, kdl) != 0) {
        char want[112], got[112];
        uint32_t i, n;
        for(i = 0, n = 0; i < wl && n + 3 < sizeof want; i++)
          n += (uint32_t)snprintf(want + n, sizeof want - n, "%02x", want_ies[i]);
        for(i = 0, n = 0; i < kdl && n + 3 < sizeof got; i++)
          n += (uint32_t)snprintf(got + n, sizeof got - n, "%02x", kd[i]);
        sim_log("AP %s: the RSN IE%s in 2/4 is not the one from the association "
                "request - a real AP disconnects here (reason 17)",
                macstr(a->bssid), a->sta_rsnxe_len ? " and RSNXE" : "");
        sim_log("AP %s:   association: %s", macstr(a->bssid), want);
        sim_log("AP %s:   message 2:   %s", macstr(a->bssid), got);
        sim_note_failure("the RSN IE/RSNXE in message 2 differs from the "
                         "association request's; hostapd deauthenticates");
        vap_deauth(ap, 0, 17);
        return;
      }
    }

    /* Verify the rabbit's MIC over its own frame, with the MIC zeroed. The
     * span is body_length + 4, which the firmware computes from the length
     * IT declared — and that length counts the key_data member twice. Using
     * the rabbit's own arithmetic is the point: we are checking that it
     * agrees with itself, not that it agrees with the standard. */
    if(length > sizeof(copy)) {
      sim_log("AP %s: EAPOL 2/4 is %u bytes, too long to verify", macstr(a->bssid), length);
    } else {
      memcpy(copy, payload, length);
      scratch = (struct eapol_frame *)copy;
      memcpy(received, scratch->key_frame.key_mic, EAPOL_KEYMIC_LENGTH);
      memset(scratch->key_frame.key_mic, 0, EAPOL_KEYMIC_LENGTH);
      if(LLC_LENGTH + body_length + 4 > length) {
        sim_log("AP %s: EAPOL 2/4 declares %u body bytes but carries %u — "
                "not verifying", macstr(a->bssid), body_length,
                length - LLC_LENGTH - 4);
      } else {
        if(vap_desc_ver(a) == 0) {
          /* AES-128-CMAC for AKM 8, as hostapd: see vap_sign(). */
          aes_cmac(mine, hs->ptk, copy + LLC_LENGTH, body_length + 4);
        } else if(vap_desc_ver(a) == 2) {
          hmac_sha1(hs->ptk, EAPOL_MICK_LENGTH, copy + LLC_LENGTH,
                    body_length + 4, mine);
        } else {
          hmac_md5(hs->ptk, EAPOL_MICK_LENGTH, copy + LLC_LENGTH,
                   body_length + 4, mine);
        }
        if(memcmp(mine, received, EAPOL_KEYMIC_LENGTH) == 0) {
          sim_log("AP %s: the rabbit's MIC on 2/4 is correct", macstr(a->bssid));
          vap_stats.mics_verified++;
          mic_ok = 1;
        } else {
          sim_log("AP %s: the rabbit's MIC on 2/4 does not match", macstr(a->bssid));
          vap_stats.mics_failed++;
        }
      }
    }

    /* A message 2 whose MIC does not verify is silently discarded by every
     * real authenticator; the station then sits in EAPOL until its own
     * timer gives up. Sending message 3 anyway, as this AP did until
     * 2026-11-08, turned a wrong key schedule into a green run. */
    if(!mic_ok) {
      sim_log("AP %s: 2/4 discarded, no message 3", macstr(a->bssid));
      return;
    }

    if(vap_stats.ptk_rekeys_sent > vap_stats.ptk_rekeys_answered
       && vap_stats.handshakes_completed > 0)
      vap_stats.ptk_rekeys_answered++;
    vap_send_msg3(ap);
    return;
  }

  if(hs->rekey_pending && fr->key_frame.key_info.key_type == 0) {
    hs->rekey_pending = 0;
    sim_log("AP %s: the rabbit acknowledged the group rekey",
            macstr(a->bssid));
    vap_stats.rekeys_acked++;
    return;
  }

  if(hs->stage == HS_SENT_MSG3) {
    hs->stage = HS_DONE;
    hs->secure = 1;
    /* The AP installs the PTK on message 4, as hostapd does: from here
     * it transmits under this key, and the station had better hold it. */
    /* ...and a new key starts its packet numbers over. Message 4 of a
     * retransmitted message 3 confirms the key already in use: hostapd
     * does not install it again, and the numbers go on. */
    if(!hs->tk_live_set || memcmp(hs->tk_live, hs->ptk + 32, 16) != 0)
      hs->pn_ptk = 0;
    memcpy(hs->tk_live, hs->ptk + 32, 16);
    hs->tk_live_set = 1;
    sim_log("AP %s: EAPOL 4/4 received, the handshake is complete",
            macstr(a->bssid));
    vap_stats.handshakes_completed++;
    return;
  }

  sim_log("AP %s: an EAPOL frame with no handshake in progress",
          macstr(a->bssid));
}

/* --- the station's frames, arriving at the AP -------------------------- */

static void ap_handle_mgt(int ap, const struct ieee80211_frame *fr,
                          const uint8_t *frame, uint32_t length)
{
  struct sim_ap *a = &sim.aps[ap];
  uint8_t out[VAP_FRAME_MAX];
  uint32_t n;
  uint8_t subtype = fr->i_fc[0] & IEEE80211_FC0_SUBTYPE_MASK;

  switch(subtype) {
    case IEEE80211_FC0_SUBTYPE_PROBE_REQ: {
      /* Answer only if the SSID matches or is the wildcard. */
      const uint8_t *ie = frame + sizeof(*fr);
      const uint8_t *end = frame + length;
      int matched = 1;
      while(ie + 2 <= end) {
        if(ie[0] == IEEE80211_ELEMID_SSID && ie[1] > 0) {
          matched = (ie[1] == strlen(a->ssid))
                 && (memcmp(ie + 2, a->ssid, ie[1]) == 0);
        }
        ie += ie[1] + 2;
      }
      if(!matched) return;
      n = build_beacon(out, a, 1, rt2501_mac);
      sim_log("AP %s: probe response, SSID \"%s\", %s",
              macstr(a->bssid), a->ssid, sim_security_name(a->security));
      queue_frame(out, n, a->rssi, a->channel);
      vap_stats.probe_responses++;
      break;
    }

    case IEEE80211_FC0_SUBTYPE_AUTH: {
      const uint8_t *body = frame + sizeof(*fr);
      uint16_t algorithm, seq;
      if(length < sizeof(*fr) + 6) return;
      algorithm = body[0] | (body[1] << 8);
      seq       = body[2] | (body[3] << 8);

      /* SAE: algorithm 3, two messages each way. Handled before the
         open/shared check below, which would refuse it as an unknown
         algorithm -- and that refusal is exactly what scenarios/wpa3-sae.txt
         used to assert. */
      if(algorithm == 0x0003 &&
         (a->security == SIM_SEC_WPA3_SAE || a->security == SIM_SEC_WPA2_WPA3)) {
        const uint8_t *sae_body = body + 6;
        uint32_t sae_len = length - sizeof(*fr) - 6;

        if(seq == 1) {
          uint8_t commit[SAE_COMMIT_LEN];
          uint16_t status = (uint16_t)(body[4] | (body[5] << 8));
          int h2e = (status == SAE_STATUS_H2E);
          /* hostapd's sae_status_success(): sae_pwe=0 (no flag here) takes
           * a status-0 commit only, sae_pwe=1 (`h2e-only`) takes 126 only,
           * sae_pwe=2 (`h2e`) takes either. A commit that does not fit is
           * not refused: handle_auth_sae() goes to remove_sta without a
           * reply, and the station sees an authentication timeout. The
           * first version of this AP answered a hunted-and-pecked commit
           * with status 1 on an H2E-only network; a real one says nothing,
           * which is what Nabazprout saw. */
          int takes_hnp = !a->sae_h2e_only;
          int takes_h2e = a->sae_h2e_only || a->sae_h2e;
          static const uint8_t token[] = {
            0x5a, 0xa5, 0x13, 0x37, 0xc0, 0xff, 0xee, 0x00,
            0xde, 0xad, 0xbe, 0xef, 0x12, 0x34, 0x56, 0x78
          };

          if(!h2e && status != IEEE80211_STATUS_SUCCESS) {
            sim_log("AP %s: SAE commit with status %u, ignored", macstr(a->bssid), status);
            return;
          }
          if((h2e && !takes_h2e) || (!h2e && !takes_hnp)) {
            sim_log("AP %s: SAE commit says %s but this AP's sae_pwe=%s: dropped "
                    "without a reply, as hostapd does",
                    macstr(a->bssid), h2e ? "hash-to-element (126)" : "hunting and pecking (0)",
                    a->sae_h2e_only ? "1 (H2E only)" : a->sae_h2e ? "2 (both)" : "0 (hunting and pecking only)");
            return;
          }

          /* An anti-clogging token, once, if the scenario asked for one.
             The station must come back with the same commit and the token
             echoed; a client that treats status 76 as a refusal stops
             here. With H2E the token travels inside an Anti-Clogging Token
             Container element (255, length, 93) both ways -- hostapd's
             auth_build_token_req() and sae_write_commit(). */
          if(a->sae_token && !a->sae_asked) {
            uint8_t resp[64];
            uint32_t rn, m = 0;
            a->sae_asked = 1;
            if(h2e) {
              resp[m++] = SAE_EID_EXTENSION;
              resp[m++] = 1 + sizeof token;
              resp[m++] = SAE_EID_EXT_TOKEN;
            }
            memcpy(resp + m, token, sizeof token);
            m += sizeof token;
            rn = build_auth_sae_status(out, a, 1, 76, resp, m);
            queue_frame(out, rn, a->rssi, a->channel);
            sim_log("AP %s: SAE wants an anti-clogging token%s", macstr(a->bssid),
                    h2e ? " (in a container element)" : "");
            return;
          }
          /* The echoed token: between group and scalar without H2E (strip
             it so the commit parser sees group || scalar || element); in
             a container after the element with H2E, where the parser
             ignores it but this AP checks it is ours. */
          if(sae_len > SAE_COMMIT_LEN && !h2e) {
            uint32_t extra = sae_len - SAE_COMMIT_LEN;
            sim_log("AP %s: the station echoed a %u-byte token",
                    macstr(a->bssid), extra);
            if(extra != sizeof token || memcmp(sae_body + 2, token, sizeof token) != 0)
              sim_note_failure("the station echoed a token that is not the one it was sent");
            memmove((void *)(sae_body + 2), sae_body + 2 + extra,
                    sae_len - 2 - extra);
            sae_len -= extra;
          } else if(sae_len > SAE_COMMIT_LEN && h2e) {
            const uint8_t *el = sae_body + SAE_COMMIT_LEN, *el_end = sae_body + sae_len;
            int seen = 0;
            while(el + 2 <= el_end && el + 2 + el[1] <= el_end) {
              if(el[0] == SAE_EID_EXTENSION && el[1] >= 1 && el[2] == SAE_EID_EXT_TOKEN) {
                seen = 1;
                sim_log("AP %s: the station echoed a %u-byte token in a container",
                        macstr(a->bssid), el[1] - 1);
                if(el[1] - 1 != sizeof token || memcmp(el + 3, token, sizeof token) != 0)
                  sim_note_failure("the station echoed a token that is not the one it was sent");
              }
              el += 2 + el[1];
            }
            if(!seen)
              sim_log("AP %s: %u bytes of elements after the H2E commit, no token among them",
                      macstr(a->bssid), (unsigned)(sae_len - SAE_COMMIT_LEN));
          } else if(a->sae_token) {
            sim_note_failure("the station resent its commit without the token it was asked for");
          }

          /* Our own commit first: the PWE depends on both MAC addresses, so
             it cannot be built before the station is known. */
          if(h2e) {
            /* PT and PWE from this AP's own reading of 12.4.4.2.3 and
             * 12.4.5.2 (vaph2e.c), handed to the station library only for
             * the scalar arithmetic that follows -- and the library's PWE
             * is compared with ours, so the two implementations have to
             * agree on every exchange, not only on the vectors. */
            uint8_t ptb[64], pweb[64];
            p256_point pt;
            if(!vap_h2e_pt(ptb, a->ssid, sim.psk, NULL)) {
              sim_note_failure("the AP could not derive PT");
              return;
            }
            memcpy(pt.x, ptb, 32);
            memcpy(pt.y, ptb + 32, 32);
            if(!sae_commit_pt(&vap_sae, a->bssid, rt2501_mac, &pt,
                              vap_sae_rng, NULL, NULL)) {
              sim_log("AP %s: SAE could not build an H2E commit", macstr(a->bssid));
              return;
            }
            if(!vap_h2e_pwe(pweb, ptb, a->bssid, rt2501_mac)
               || memcmp(pweb, vap_sae.pwe.x, 32) != 0
               || memcmp(pweb + 32, vap_sae.pwe.y, 32) != 0)
              sim_note_failure("the AP's own hash-to-element derivation and "
                               "the station library disagree on the PWE");
          } else {
            if(!sae_commit(&vap_sae, a->bssid, rt2501_mac, sim.psk,
                           vap_sae_rng, NULL, NULL)) {
              sim_log("AP %s: SAE could not build a commit", macstr(a->bssid));
              return;
            }
          }
          a->sae_used_h2e = h2e;
          vap_last_sae_mode = h2e ? 1 : 2;
          if(!sae_peer_commit(&vap_sae, sae_body, sae_len, NULL)) {
            sim_log("AP %s: SAE refused the station's commit", macstr(a->bssid));
            sae_clear(&vap_sae);
            return;
          }
          vap_sae_live = 1;
          /* The station's scalar, for tools/rng-boots.sh: two boots that
             print the same one drew from the same state. */
          sim_log("AP %s: SAE station scalar %02x%02x%02x%02x%02x%02x%02x%02x...",
                  macstr(a->bssid), vap_sae.peer_scalar[0], vap_sae.peer_scalar[1],
                  vap_sae.peer_scalar[2], vap_sae.peer_scalar[3], vap_sae.peer_scalar[4],
                  vap_sae.peer_scalar[5], vap_sae.peer_scalar[6], vap_sae.peer_scalar[7]);
          sae_commit_bytes(&vap_sae, commit);
          /* The AP's commit answers with the same status the station used:
           * 126 for H2E, 0 otherwise (hostapd auth_sae_send_commit()). */
          n = build_auth_sae_status(out, a, 1, h2e ? SAE_STATUS_H2E : IEEE80211_STATUS_SUCCESS,
                                    commit, sizeof commit);
          queue_frame(out, n, a->rssi, a->channel);
          /* The commit alone. hostapd's sae_sm_step(): in an infrastructure
           * BSS the AP sends its confirm only after the station's confirm
           * has verified; both at once is the mesh behaviour, and it was
           * this AP's until 2026-11-08. The rabbit therefore now has to
           * send its confirm into silence and wait, as it will on a real
           * network. */
          sim_log("AP %s: SAE commit sent (%s), waiting for the station's confirm",
                  macstr(a->bssid), h2e ? "hash-to-element" : "hunting and pecking");
          vap_stats.auth_responses++;
          return;
        }

        if(seq == 2) {
          uint8_t confirm[SAE_CONFIRM_LEN];
          if(!vap_sae_live) return;
          if(!sae_peer_confirm(&vap_sae, sae_body, sae_len)) {
            sim_log("AP %s: SAE confirm did not verify", macstr(a->bssid));
            sae_clear(&vap_sae);
            vap_sae_live = 0;
            return;
          }
          sae_confirm_bytes(&vap_sae, confirm);
          n = build_auth_sae(out, a, 2, confirm, sizeof confirm);
          queue_frame(out, n, a->rssi, a->channel);
          /* The station is authenticated and the four-way handshake will
             run on the PMK SAE just produced, not on the passphrase. */
          memcpy(vap_pmk, vap_sae.pmk, EAPOL_MASTER_KEY_LENGTH);
          vap_pmk_set = 1;
          a->authenticated = 1;
          a->sae_auth = 1;
          sim_log("AP %s: SAE accepted, PMK installed", macstr(a->bssid));
          sae_clear(&vap_sae);
          vap_sae_live = 0;
          return;
        }
        return;
      }

      if(seq != 1) return;             /* only the station's first message */

      /* A WPA3-only AP does not accept open-system authentication. Without
         this the rabbit could fall back to PSK, associate, and the scenario
         would report RUN while SAE had never run -- which is exactly what
         happened the first time this was wired up. */
      if(a->security == SIM_SEC_WPA3_SAE && algorithm == IEEE80211_AUTH_ALG_OPEN) {
        sim_log("AP %s: SAE-only, refusing open-system auth", macstr(a->bssid));
        n = build_auth_resp(out, a, IEEE80211_STATUS_ALG);
        queue_frame(out, n, a->rssi, a->channel);
        return;
      }

      if(algorithm != IEEE80211_AUTH_ALG_OPEN && a->security != SIM_SEC_WEP) {
        sim_log("AP %s: refusing auth algorithm %u", macstr(a->bssid), algorithm);
        n = build_auth_resp(out, a, IEEE80211_STATUS_ALG);
        queue_frame(out, n, a->rssi, a->channel);
        return;
      }
      if(a->decline_auth) {
        /* The AP's own decision, nothing in the frame: what a band-steering
           mesh node answers a client it wants elsewhere (status 37 seen on
           a TP-Link Deco, 2026-11-24). */
        sim_log("AP %s: declining open-system auth, status %d", macstr(a->bssid), a->decline_auth);
        n = build_auth_resp(out, a, (uint16_t)a->decline_auth);
        queue_frame(out, n, a->rssi, a->channel);
        vap_stats.auth_responses++;
        return;
      }
      a->authenticated = 1;
      a->sae_auth = 0;
      a->mute = 0;
      memcpy(vap_pmk, vap_psk_pmk, EAPOL_MASTER_KEY_LENGTH);
      sim_log("AP %s: auth ok (algorithm %u)", macstr(a->bssid), algorithm);
      n = build_auth_resp(out, a, IEEE80211_STATUS_SUCCESS);
      queue_frame(out, n, a->rssi, a->channel);
      vap_stats.auth_responses++;
      break;
    }

    case IEEE80211_FC0_SUBTYPE_ASSOC_REQ:
    case IEEE80211_FC0_SUBTYPE_REASSOC_REQ: {
      vap_report_rsn(a, frame, length);
      if(!a->authenticated) {
        sim_log("AP %s: assoc without auth, refused", macstr(a->bssid));
        n = build_deauth(out, a, 0, IEEE80211_REASON_ASSOC_NOT_AUTHED);
        queue_frame(out, n, a->rssi, a->channel);
        return;
      }
      /* hostapd, wpa_validate_wpa_ie(): a WPA1 request for a cipher the
       * AP does not offer is refused, status 41 (group cipher not valid).
       * Only the refusal is modelled: the rabbit's WPA1 request always
       * asks for TKIP, so a wpa1-too AP never runs a WPA1 handshake. */
      if(a->wpa1_too && a->sta_wpa1_group
         && (a->sta_wpa1_group != RSN_CIPHER_CCMP
             || a->sta_wpa1_pairwise != RSN_CIPHER_CCMP)) {
        sim_log("AP %s: WPA1 with %s refused, status 41, as hostapd does",
                macstr(a->bssid), cipher_name(a->sta_wpa1_group));
        n = build_assoc_resp(out, a, 41, 0);
        queue_frame(out, n, a->rssi, a->channel);
        return;
      }
      /* hostapd, check_assoc_ies(): with sae_pwe=2 a station whose RSNXE
       * claims SAE H2E but whose commit was hunted and pecked is refused,
       * status 1 ("indicates support for SAE H2E, but did not use it").
       * The RSNXE is therefore not a capability a station may advertise
       * freely: it says what it did. */
      if(a->sae_h2e && !a->sae_h2e_only && a->sae_auth && !a->sae_used_h2e
         && a->sta_rsnxe_len >= 3 && (a->sta_rsnxe[2] & SAE_RSNXE_H2E_BIT)) {
        sim_log("AP %s: the rabbit indicates support for SAE H2E, but did not "
                "use it - refused, status 1, as hostapd does", macstr(a->bssid));
        n = build_assoc_resp(out, a, 1, 0);
        queue_frame(out, n, a->rssi, a->channel);
        return;
      }
      if(a->sae_auth && a->sae_used_h2e
         && !(a->sta_rsnxe_len >= 3 && (a->sta_rsnxe[2] & SAE_RSNXE_H2E_BIT)))
        sim_note_failure("the station used SAE H2E but its association "
                         "request carries no RSNXE saying so");
      /* `hostapd`: its check_wpa_ie() decides, before any reply. */
      const char *hostapd_says = NULL;
      if(a->hostapd) {
        char sta[13], rsn[2 * sizeof(a->sta_rsn) + 1];
        int why = 0;
        hexstr(sta, rt2501_mac, 6);
        hexstr(rsn, a->sta_rsn, a->sta_rsn_len);
        vap_hostapd_open = 0;
        hostapd_says = vap_hostapd_ask("ASSOC %s %s", sta, a->sta_rsn_len ? rsn : "00");
        /* The verdict is a line of its own: the leaving of the station that
           was there before, when there was one, is logged ahead of it. */
        const char *verdict = hostapd_says;
        while(verdict && strncmp(verdict, "OK\n", 3) != 0 && strncmp(verdict, "REJECT ", 7) != 0) {
          verdict = strchr(verdict, '\n');
          if(verdict) verdict++;
          if(verdict && *verdict == 0) verdict = NULL;
        }
        if(verdict == NULL || strncmp(verdict, "OK", 2) != 0) {
          /* hostapd's own status for each refusal (ieee802_11.c). */
          static const uint16_t status[] = { 0, 40, 41, 42, 43, 40, 1, 31, 46, 54, 40, 53, 1 };
          if(verdict) sscanf(verdict, "REJECT %d", &why);
          sim_log("AP %s: hostapd refuses the association request's RSN element "
                  "(wpa_validate_wpa_ie: %d)", macstr(a->bssid), why);
          sim_note_failure("hostapd refused the rabbit's RSN element");
          n = build_assoc_resp(out, a, (why > 0 && why < 13) ? status[why] : 40, 0);
          queue_frame(out, n, a->rssi, a->channel);
          return;
        }
        sim_log("AP %s: hostapd accepts the association request's RSN element",
                macstr(a->bssid));
      }
      a->associated = 1;
      a->assoc_id = (uint32_t)ap + 1;
      sim_log("AP %s: associated, aid %u", macstr(a->bssid), a->assoc_id);
      n = build_assoc_resp(out, a, IEEE80211_STATUS_SUCCESS, (uint16_t)a->assoc_id);
      queue_frame(out, n, a->rssi, a->channel);
      vap_stats.assoc_responses++;

      if(a->hostapd) {
        /* hostapd's message 1, after the association response. */
        vap_hs[ap].stage = HS_IDLE;
        vap_hs[ap].secure = 0;
        vap_hostapd_ticked = sim_now();
        vap_hostapd_lines(ap, hostapd_says);
      } else if(a->security >= SIM_SEC_WPA_TKIP) {
        /* An AP sends message 1 as soon as the station is associated. */
        vap_hs[ap].stage = HS_IDLE;
        vap_hs[ap].secure = 0;
        vap_send_msg1(ap);
      }
      break;
    }

    case IEEE80211_FC0_SUBTYPE_DEAUTH:
    case IEEE80211_FC0_SUBTYPE_DISASSOC:
      if(a->hostapd && a->associated) vap_hostapd_ask("DISASSOC");
      a->associated = 0;
      a->authenticated = 0;
      sim_log("AP %s: the rabbit %s", macstr(a->bssid),
              subtype == IEEE80211_FC0_SUBTYPE_DEAUTH ? "deauthenticated"
                                                      : "disassociated");
      break;

    default:
      break;
  }
}

static void ap_handle_data(int ap, const struct ieee80211_frame *fr,
                           const uint8_t *frame, uint32_t length)
{
  struct sim_ap *a = &sim.aps[ap];
  const uint8_t *payload = frame + sizeof(*fr);
  uint32_t payload_length = length - sizeof(*fr);

  if(a->mute) {
    /* An AP that dropped the station and answers its frames with nothing
     * at all -- no deauthenticate, no data. Only a watchdog finds this. */
    vap_stats.muted_from_sta++;
    return;
  }

  if(!a->associated) {
    /* A class 3 frame from a station this AP does not know. hostapd
     * answers with a deauthenticate, reason 7 -- and an UNPROTECTED one
     * whatever the BSS's management frame protection says, because it has
     * no keys for a station it has never heard of. That frame is what a
     * rabbit the AP has forgotten gets back for every packet it sends, and
     * under 802.11w it is indistinguishable from a forgery. */
    sim_log("AP %s: %s frame from an unassociated station, deauthenticating%s",
            macstr(a->bssid),
            (fr->i_fc[0] & IEEE80211_FC0_SUBTYPE_MASK) == IEEE80211_FC0_SUBTYPE_NODATA
              ? "null-data" : "data",
            ap_pmf_negotiated(ap) ? " (unprotected: no keys for a stranger)" : "");
    uint8_t out[VAP_FRAME_MAX];
    uint32_t n = build_deauth(out, a, 0, IEEE80211_REASON_NOT_ASSOCED);
    queue_frame(out, n, a->rssi, a->channel);
    vap_stats.deauths_sent++;
    return;
  }

  /* A protected frame from the station decrypts only under the key the AP
   * holds for it. On the hardware this is the AP's cipher engine saying
   * no; here it is the one place the model has. */
  if((fr->i_fc[1] & IEEE80211_FC1_PROTECTED) && vap_hs[ap].tk_live_set
     && (!vap_sta_ptk || memcmp(vap_hs[ap].tk_live, vap_sta_tk, 16) != 0)) {
    vap_stats.ptk_mismatch++;
    sim_log("AP %s: a protected frame from the station under a key this AP "
            "does not hold -- dropped", macstr(a->bssid));
    return;
  }

  if((fr->i_fc[0] & IEEE80211_FC0_SUBTYPE_MASK) == IEEE80211_FC0_SUBTYPE_NODATA) {
    /* A null-data frame: the station checking that the AP still knows it.
     * Acknowledged by the hardware and nothing more. */
    vap_stats.nulls_from_sta++;
    return;
  }

  if(payload_length >= LLC_LENGTH
     && memcmp(payload, eapol_llc, LLC_LENGTH) == 0) {
    vap_stats.eapol_from_sta++;
    if(vap_eapol_drops > 0) {
      vap_eapol_drops--;
      sim_log("AP %s: swallowing an EAPOL frame (%d more to go)",
              macstr(a->bssid), vap_eapol_drops);
      return;
    }
    if(a->hostapd) {
      /* To hostapd as it left the station, less the LLC header. */
      char hex[2 * 600 + 1];
      uint32_t el = payload_length - LLC_LENGTH;
      if(el > 600) return;
      hexstr(hex, payload + LLC_LENGTH, el);
      vap_hostapd_lines(ap, vap_hostapd_ask("RX %s", hex));
      return;
    }
    vap_eapol_from_sta(ap, payload, payload_length);
    return;
  }

  vap_stats.data_from_sta++;
  gw_from_rabbit(payload, payload_length);
}

/* --- the radio API the firmware calls --------------------------------- */

int32_t rt2501_driver_install(void)
{
  vap_radio_up = 1;
  DBG_WIFI("RT2501 virtual radio installed (testvm)"EOL);
  return OK;
}

int32_t rt2501_state(void)
{
  /* Mirrors src/usb/rt2501usb.c exactly, so a test reads the same state the
   * bytecode reads through netState(). */
  if(!vap_radio_up)
    return RT2501_S_BROKEN;
  if(ieee80211_mode == IEEE80211_M_MASTER)
    return RT2501_S_MASTER;
  switch(ieee80211_state) {
    case IEEE80211_S_IDLE:  return RT2501_S_IDLE;
    case IEEE80211_S_SCAN:  return RT2501_S_SCAN;
    case IEEE80211_S_AUTH:
    case IEEE80211_S_ASSOC:
    case IEEE80211_S_EAPOL: return RT2501_S_CONNECTING;
    case IEEE80211_S_RUN:   return RT2501_S_CONNECTED;
    default:                return RT2501_S_BROKEN;
  }
}

void rt2501_timer(void)
{
  if(!vap_radio_up) return;
  ieee80211_timer();
}

void rt2501_switch_channel(uint8_t channel)
{
  if(channel != vap_channel) {
    vap_channel = channel;
    vap_stats.channel_switches++;
  }
}

uint8_t rt2501_set_bssid(const uint8_t *bssid)
{
  memcpy(vap_filter_bssid, bssid, IEEE80211_ADDR_LEN);
  return 1;
}

void rt2501_make_tx_descriptor(PTXD_STRUC txd, uint8_t CipherAlg,
                               uint8_t KeyTable, uint8_t KeyIdx, uint8_t Ack,
                               uint8_t Fragment, uint8_t InsTimestamp,
                               uint8_t RetryMode, uint8_t Ifs, uint32_t Rate,
                               uint32_t Length, uint8_t QueIdx,
                               uint8_t PacketId)
{
  /* The descriptor only matters here for its length: rt2501_tx() is handed
   * descriptor plus frame and has to know where one ends. */
  memset((void *)txd, 0, sizeof(*txd));
  txd->CipherAlg = CipherAlg;
  txd->KeyTable  = KeyTable;
  txd->KeyIndex  = KeyIdx;
  txd->ACK       = Ack;
  txd->DataByteCnt = Length;
  (void)Fragment; (void)InsTimestamp; (void)RetryMode; (void)Ifs;
  (void)QueIdx; (void)PacketId;
  /* The rate the radio would send at: Violet's mask_to_rt2501rate sent
   * 12 and 18 Mb/s at 1 (rate_12_18, 2026-12-16); expect-tx-rate reads it. */
  if(Rate < 12) vap_stats.tx_at_rate[Rate]++;
}

int8_t rt2501_tx(void *buffer, uint32_t length)
{
  const uint8_t *frame;
  uint32_t frame_length;
  const struct ieee80211_frame *fr;
  int ap;

  if(!vap_radio_up) return 0;
  if(length <= sizeof(TXD_STRUC)) return 0;

  frame = (const uint8_t *)buffer + sizeof(TXD_STRUC);
  frame_length = length - sizeof(TXD_STRUC);
  if(frame_length < sizeof(struct ieee80211_frame)) return 0;
  fr = (const struct ieee80211_frame *)frame;

  vap_stats.tx_frames++;

  /* A rabbit in config mode is not a station but an access point, and what
   * it transmits -- authentication and association replies, data frames To
   * the phone -- is for the phone that joined it, not for any AP here. */
  if(ieee80211_mode == IEEE80211_M_MASTER) {
    phone_from_rabbit(frame, frame_length);
    return 1;
  }

  /* Which AP, if any, is listening? addr1 is the immediate recipient; a
   * broadcast probe request is heard by every audible AP. */
  if(IEEE80211_IS_MULTICAST(fr->i_addr1)) {
    for(ap = 0; ap < sim.nb_aps; ap++)
      if(ap_audible(&sim.aps[ap]))
        ap_handle_mgt(ap, fr, frame, frame_length);
    return 1;
  }

  ap = ap_index_for_bssid(fr->i_addr1);
  if(ap < 0) {
    sim_log("vap: a frame for %s, which is nobody's BSSID", macstr(fr->i_addr1));
    return 1;
  }
  if(!ap_audible(&sim.aps[ap])) {
    /* Transmitted into the void. The hardware would report the missing ACK;
     * the firmware's own retry and timeout logic is what we are watching. */
    vap_stats.tx_unheard++;
    return 1;
  }

  switch(fr->i_fc[0] & IEEE80211_FC0_TYPE_MASK) {
    case IEEE80211_FC0_TYPE_MGT:
      ap_handle_mgt(ap, fr, frame, frame_length);
      break;
    case IEEE80211_FC0_TYPE_DATA:
      ap_handle_data(ap, fr, frame, frame_length);
      break;
    default:
      break;
  }
  return 1;
}

uint8_t rt2501_beacon(void *buffer, uint32_t length)
{
  /* Master mode: the firmware hands the ASIC one beacon and the ASIC repeats
   * it every 100 ms. The phone hears it once, which is all it needs to learn
   * the SSID and the BSSID it is about to join. NULL stops the beacon. */
  if(buffer != NULL && length > sizeof(TXD_STRUC))
    phone_from_rabbit((const uint8_t *)buffer + sizeof(TXD_STRUC),
                      length - (uint32_t)sizeof(TXD_STRUC));
  return 1;
}

/**
 * @brief A frame from the phone, over the air to the rabbit.
 *
 * On the rabbit's own channel, since the phone is on its network. What the
 * receive callback would deliver after the ASIC acknowledged it.
 */
void vap_inject(const uint8_t *frame, uint32_t length)
{
  queue_frame(frame, length, -40, vap_channel);
}

/* A probe request a station in radio range sends to a rabbit that is its own
 * access point (config mode): an SSID information element of ssid_len bytes.
 * ieee80211_input_mgt() copies it into a 33-byte stack buffer with the
 * element's own length -- a length past 32 overruns it (finding #3). */
void vap_inject_probe(uint32_t ssid_len)
{
  uint8_t out[VAP_FRAME_MAX], ssid[256];
  struct ieee80211_frame *fr = (struct ieee80211_frame *)out;
  uint8_t *p = out + sizeof(*fr);
  static const uint8_t attacker[6] = { 0x02, 0xde, 0xad, 0xbe, 0xef, 0x01 };

  if(ssid_len > 255) ssid_len = 255;
  memset(ssid, 'A', ssid_len);
  memset(fr, 0, sizeof(*fr));
  fr->i_fc[0] = IEEE80211_FC0_TYPE_MGT | IEEE80211_FC0_SUBTYPE_PROBE_REQ;
  fr->i_fc[1] = IEEE80211_FC1_DIR_NODS;
  memcpy(fr->i_addr1, ieee80211_broadcast_address, IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr2, attacker, IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr3, ieee80211_broadcast_address, IEEE80211_ADDR_LEN);
  p = put_ie(p, IEEE80211_ELEMID_SSID, ssid, (uint8_t)ssid_len);
  sim_log("attacker: probe request with a %u-byte SSID element", ssid_len);
  vap_inject(out, (uint32_t)(p - out));
}

/* The source side of the same copy (review S-1, 2026-11-18): the element
 * says 32 bytes and the frame ends after 4 of them. probe_ssid_bound caps
 * the destination; without ie_walk_bounds the walk reads the other 28
 * past the frame, which ASan sees because every frame is delivered in a
 * buffer of exactly its length (vap_poll). */
void vap_inject_probe_short(void)
{
  uint8_t out[VAP_FRAME_MAX];
  struct ieee80211_frame *fr = (struct ieee80211_frame *)out;
  uint8_t *p = out + sizeof(*fr);
  static const uint8_t attacker[6] = { 0x02, 0xde, 0xad, 0xbe, 0xef, 0x01 };

  memset(fr, 0, sizeof(*fr));
  fr->i_fc[0] = IEEE80211_FC0_TYPE_MGT | IEEE80211_FC0_SUBTYPE_PROBE_REQ;
  fr->i_fc[1] = IEEE80211_FC1_DIR_NODS;
  memcpy(fr->i_addr1, ieee80211_broadcast_address, IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr2, attacker, IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr3, ieee80211_broadcast_address, IEEE80211_ADDR_LEN);
  *p++ = IEEE80211_ELEMID_SSID; *p++ = 32;
  memcpy(p, "Naba", 4); p += 4;
  sim_log("attacker: probe request whose SSID element says 32 bytes, 4 follow");
  vap_inject(out, (uint32_t)(p - out));
}

int vap_forged_kind(const char *name)
{
  static const char *names[] = { NULL, "rates", "ssid", "ds", "vendor", "rsnxe" };
  for(int i = 1; i < (int)(sizeof names / sizeof names[0]); i++)
    if(!strcmp(name, names[i])) return i;
  return 0;
}

/* A beacon from a stranger with one element the frame does not hold
 * (review S-1, 2026-11-18): the scan parser's SSID, RATES, DSPARMS, vendor
 * and RSNXE cases each read the element's length byte or body, and
 * beacon_ie_bounds bounded only the RSN/WPA suite loops. Delivered while
 * the rabbit scans, on the channel it listens to; the SSID names the
 * forger so the scan list shows whether it was parsed. */
static uint32_t build_forged_beacon(uint8_t *out, int kind, const char **what);

void vap_inject_beacon(int kind)
{
  uint8_t out[VAP_FRAME_MAX];
  const char *what;
  uint32_t n = build_forged_beacon(out, kind, &what);
  sim_log("attacker: beacon with %s", what);
  vap_inject(out, n);
}

static uint32_t build_forged_beacon(uint8_t *out, int kind, const char **what)
{
  struct ieee80211_frame *fr = (struct ieee80211_frame *)out;
  uint8_t *p = out + sizeof(*fr);
  static const uint8_t forger[6] = { 0x02, 0xde, 0xad, 0xbe, 0xef, 0x02 };
  *what = "?";

  memset(fr, 0, sizeof(*fr));
  fr->i_fc[0] = IEEE80211_FC0_TYPE_MGT | IEEE80211_FC0_SUBTYPE_BEACON;
  fr->i_fc[1] = IEEE80211_FC1_DIR_NODS;
  memcpy(fr->i_addr1, ieee80211_broadcast_address, IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr2, forger, IEEE80211_ADDR_LEN);
  memcpy(fr->i_addr3, forger, IEEE80211_ADDR_LEN);
  memset(p, 0, 12); p[8] = 0x64; p[10] = IEEE80211_CAPINFO_ESS; p += 12;   /* timestamp, interval, capinfo */
  if(kind != VAP_FORGED_SSID) p = put_ie(p, IEEE80211_ELEMID_SSID, "Forged", 6);
  switch(kind) {
  case VAP_FORGED_RATES:
    *p++ = IEEE80211_ELEMID_RATES; *p++ = 60; *p++ = 0x82; *p++ = 0x84;
    *what = "RATES says 60 bytes, 2 follow"; break;
  case VAP_FORGED_SSID:
    *p++ = IEEE80211_ELEMID_SSID; *p++ = 30; memcpy(p, "For", 3); p += 3;
    *what = "SSID says 30 bytes, 3 follow"; break;
  case VAP_FORGED_DS:
    *p++ = IEEE80211_ELEMID_DSPARMS;
    *what = "DSPARMS id as the frame's last byte"; break;
  case VAP_FORGED_VENDOR:
    *p++ = IEEE80211_ELEMID_VENDOR; *p++ = 24; *p++ = 0x00; *p++ = 0x50;
    *what = "a vendor element says 24 bytes, 2 follow"; break;
  case VAP_FORGED_RSNXE:
    *p++ = 244; *p++ = 1;
    *what = "RSNXE says 1 byte, none follows"; break;
  }
  return (uint32_t)(p - out);
}

/* What the radio's own header calls these. Key slot 0 is the pairwise key;
 * anything else is a group key. */
#define RT2501_CIPHER_NONE_ 0
#define RT2501_CIPHER_TKIP_ 3
#define RT2501_CIPHER_AES_  4

int32_t rt2501_set_key(uint8_t index, uint8_t *key, uint8_t *txmic,
                       uint8_t *rxmic, uint8_t cipher)
{
  (void)txmic; (void)rxmic;
  if(index == 0) {
    vap_sta_ptk = (cipher != RT2501_CIPHER_NONE_);
    if(vap_sta_ptk && key != NULL) {
      memcpy(vap_sta_tk, key, sizeof vap_sta_tk);
      vap_stats.ptk_installs++;
    } else {
      memset(vap_sta_tk, 0, sizeof vap_sta_tk);
    }
  } else if(cipher != RT2501_CIPHER_NONE_) {
    vap_stats.group_installs++;
  }
  sim_log("radio: key %u installed, cipher %u (%s)", index, cipher,
          index == 0 ? "pairwise" : "group");
  /* `hostapd`: the group key the rabbit unwrapped from message 3 has to be
   * the one hostapd wrapped into it. */
  if(index != 0 && cipher != RT2501_CIPHER_NONE_ && key != NULL && vap_hostapd_gtk_len) {
    if(memcmp(key, vap_hostapd_gtk, vap_hostapd_gtk_len) == 0)
      sim_log("radio: the group key is the one hostapd wrapped into message 3");
    else
      sim_note_failure("the rabbit's group key is not the one hostapd sent");
  }
  vap_stats.keys_installed++;

  /* A group key installed under the wrong algorithm is the quietest failure
   * in this stack: the association succeeds, unicast works, and every
   * broadcast and multicast frame decrypts to rubbish for the life of the
   * link. Nothing in the rabbit's state says so. So the AP checks, because it
   * is the only party that knows which cipher it asked for.
   *
   * Issue #26 finding 3: ieee80211_associate() discarded the group cipher and
   * eapol.c installed the GTK as AES whatever the AP advertised. */
  if(index != 0 && cipher != RT2501_CIPHER_NONE_) {
    for(int i = 0; i < sim.nb_aps; i++) {
      uint8_t want;
      if(!sim.aps[i].associated) continue;
      switch(sim.aps[i].security) {
        case SIM_SEC_WPA_TKIP:
        case SIM_SEC_WPA2_TKIP:
        case SIM_SEC_WPA2_MIXED:  want = RT2501_CIPHER_TKIP_; break;
        case SIM_SEC_WPA2_CCMP:
        case SIM_SEC_WPA3_SAE:
        case SIM_SEC_WPA2_WPA3:   want = RT2501_CIPHER_AES_;  break;
        default:                  want = 0; break;
      }
      if(want && cipher != want) {
        char why[160];
        snprintf(why, sizeof(why),
                 "the group key went in under cipher %u, but this AP's group "
                 "cipher is %s (%u) — the rabbit will be deaf to broadcast",
                 cipher, want == RT2501_CIPHER_TKIP_ ? "TKIP" : "CCMP", want);
        sim_note_failure(why);
      }
      break;
    }
  }
  return OK;
}

uint16_t rt2501_txtime(uint32_t len, uint8_t rate)
{
  /* Microseconds on the air. The firmware only puts this in the duration
   * field, so an honest approximation is enough: DSSS preamble plus payload
   * at the rate given in half-megabit units. */
  if(rate == 0) rate = 2;
  return (uint16_t)(192 + (len * 8 * 2) / rate);
}

/* --- the simulation's own entry points -------------------------------- */

void vap_init(void)
{
  vap_radio_up = 1;
  vap_channel = sim.aps[0].channel;
  vap_queue_head = vap_queue_count = 0;
  vap_next_beacon_ms = 0;
  vap_eapol_drops = 0;
  memset(&vap_stats, 0, sizeof(vap_stats));
  memset(vap_hs, 0, sizeof(vap_hs));

  sim_log("radio: MAC %s, %d AP%s declared", macstr(rt2501_mac), sim.nb_aps,
          sim.nb_aps == 1 ? "" : "s");
  for(int i=0;i<sim.nb_aps;i++)
    sim_log("  AP %s  SSID \"%s\"  channel %u  %s  %d dBm%s",
            macstr(sim.aps[i].bssid), sim.aps[i].ssid, sim.aps[i].channel,
            sim_security_name(sim.aps[i].security), sim.aps[i].rssi,
            sim.aps[i].pmf ? "  (PMF)" : "");
}

static int ap_pmf_negotiated(int ap)
{
  const struct sim_ap *a = &sim.aps[ap];
  return (a->pmf || a->security == SIM_SEC_WPA3_SAE)
         && vap_hs[ap].stage == HS_DONE;
}

/**
 * @brief The access point restarts: hostapd's deinit, a UniFi reprovision.
 *
 * What a real one sends on the way down is ONE broadcast deauthenticate
 * (hostapd_deauth_all_stas: addr1 ff:ff:ff:ff:ff:ff, reason 2) -- signed
 * with the IGTK when the BSS protects management frames, plain otherwise --
 * and then it forgets every station it had. The new hostapd beacons with
 * the same BSSID and SSID a few seconds later, knows nobody, and answers
 * any data frame from a station it does not know with an unprotected
 * deauthenticate, reason 7. Nothing it sends after the restart can be
 * decrypted by a station holding the old keys.
 *
 * Measured on a UniFi on 2026-11-08 (WPA3->WPA2 SSID change): the rabbit
 * stayed in RUN for over ten minutes while the controller showed it
 * offline. The stock firmware only obeys a deauthenticate addressed to its
 * own MAC, so the broadcast one went by, and the beacons that followed
 * kept refreshing IEEE80211_RUN_TIMEOUT.
 */
void vap_restart(int ap)
{
  uint8_t out[VAP_FRAME_MAX];
  uint32_t n;

  for(int i=0;i<sim.nb_aps;i++) {
    struct sim_ap *a = &sim.aps[i];
    if(ap >= 0 && i != ap) continue;
    if(!a->up) continue;
    if(ap_pmf_negotiated(i)) {
      n = build_deauth_protected_to(out, a, 0, IEEE80211_REASON_AUTH_EXPIRE,
                                    vap_broadcast);
      sim_log("AP %s: restarting -- broadcast deauthentication, reason 2, "
              "signed with the IGTK", macstr(a->bssid));
    } else {
      n = build_deauth_to(out, a, 0, IEEE80211_REASON_AUTH_EXPIRE, vap_broadcast);
      sim_log("AP %s: restarting -- broadcast deauthentication, reason 2",
              macstr(a->bssid));
    }
    queue_frame(out, n, a->rssi, a->channel);
    vap_stats.deauths_sent++;
    a->associated = 0;
    a->authenticated = 0;
    a->sae_auth = 0;
    memset(&vap_hs[i], 0, sizeof(vap_hs[i]));
  }
}

/**
 * @brief The access point forgets the station and says nothing.
 *
 * An idle timeout on the AP, a controller that dropped the client entry, a
 * hostapd whose deauthenticate the rabbit was deaf for: the beacons go on,
 * the station's keys are gone from the AP, and the first thing it hears
 * about it is a reason-7 deauthenticate the next time it transmits -- or
 * nothing at all, if it never does.
 */
void vap_forget(int ap)
{
  for(int i=0;i<sim.nb_aps;i++) {
    struct sim_ap *a = &sim.aps[i];
    if(ap >= 0 && i != ap) continue;
    if(!a->up) continue;
    sim_log("AP %s: forgetting the station, silently", macstr(a->bssid));
    a->associated = 0;
    a->authenticated = 0;
    a->sae_auth = 0;
    memset(&vap_hs[i], 0, sizeof(vap_hs[i]));
  }
}

void vap_mute(int ap)
{
  for(int i=0;i<sim.nb_aps;i++) {
    if(ap >= 0 && i != ap) continue;
    sim.aps[i].mute = 1;
    sim_log("AP %s: will answer the station's data frames with nothing", macstr(sim.aps[i].bssid));
  }
}

void vap_deauth(int ap, int disassoc, uint16_t reason)
{
  uint8_t out[VAP_FRAME_MAX];
  uint32_t n;
  struct sim_ap *a;

  for(int i=0;i<sim.nb_aps;i++) {
    if(ap >= 0 && i != ap) continue;
    a = &sim.aps[i];
    if(!a->up) continue;
    if(!a->pmf && ap_pmf_negotiated(i)) {
      /* An unsigned deauthenticate on an association that negotiated
       * 802.11w cannot have come from this AP -- it holds the IGTK and
       * would have signed it. So this models what it is: a forgery, from
       * somebody within radio range. The frame goes out; the AP's own
       * state does not change, because the AP did not send it. (Before
       * 2026-11-08 the AP forgot the station here too, which made a
       * forged deauth look like a real one to any liveness check.) */
      n = build_deauth(out, a, disassoc, reason);
      sim_log("AP %s: an unprotected %s, reason %u, which this AP did not "
              "send -- a forgery; the AP keeps the station", macstr(a->bssid),
              disassoc ? "disassociation" : "deauthentication", reason);
      queue_frame(out, n, a->rssi, a->channel);
      vap_stats.deauths_sent++;
      continue;
    }
    if(a->pmf && !disassoc) {
      /* 802.11w: a station that negotiated management frame protection
       * ignores an unprotected deauthentication. Modelled so a WPA3 scenario
       * does not silently "work" for the wrong reason. */
      sim_log("AP %s: PMF is on, an unprotected deauth would be ignored — "
              "not sending it", macstr(a->bssid));
      continue;
    }
    n = build_deauth(out, a, disassoc, reason);
    sim_log("AP %s: sending %s, reason %u", macstr(a->bssid),
            disassoc ? "disassociation" : "deauthentication", reason);
    queue_frame(out, n, a->rssi, a->channel);
    a->associated = 0;
    a->authenticated = 0;
    memset(&vap_hs[i], 0, sizeof(vap_hs[i]));
    vap_stats.deauths_sent++;
  }
}

/**
 * @brief A deauthentication the station can verify: the control case.
 *
 * The forged-deauth scenario proves the rabbit ignores an unsigned frame.
 * On its own that would also pass if the rabbit ignored every management
 * frame, which would be worse than the bug. This is the other half.
 */
void vap_deauth_protected(int ap, int disassoc, uint16_t reason)
{
  uint8_t out[VAP_FRAME_MAX];
  uint32_t n;
  struct sim_ap *a;

  for(int i=0;i<sim.nb_aps;i++) {
    if(ap >= 0 && i != ap) continue;
    a = &sim.aps[i];
    if(!a->up) continue;
    n = build_deauth_protected(out, a, disassoc, reason);
    sim_log("AP %s: sending a signed %s, reason %u", macstr(a->bssid),
            disassoc ? "disassociation" : "deauthentication", reason);
    queue_frame(out, n, a->rssi, a->channel);
    a->associated = 0;
    a->authenticated = 0;
    memset(&vap_hs[i], 0, sizeof(vap_hs[i]));
    vap_stats.deauths_sent++;
  }
}

/**
 * @brief Rekey the group, as an access point does every hour or so.
 *
 * EAPOL group message 1: key_type 0 rather than 1, a fresh GTK wrapped with
 * the KEK, a MIC under the KCK, and a replay counter past the one the
 * four-way handshake ended on. The station answers with group message 2 and
 * installs the new key.
 *
 * This is the path pacifox reports as broken in issue #26 — "group cipher
 * lost after association" — and the reason it is worth its own entry point is
 * that ieee80211_associate() modifies ieee80211_encryption on its way
 * through. 0x4a goes in; 0x44 comes out, and the bit that said the *group*
 * cipher was CCMP is gone. eapol_input_group_msg1() reads that same variable
 * to decide which cipher to install the new key under.
 */
void vap_rekey(int ap)
{
  uint8_t body[sizeof(struct eapol_frame) + 128];
  uint8_t out[VAP_FRAME_MAX];
  struct eapol_frame *fr = (struct eapol_frame *)body;
  uint8_t *key_data;
  uint32_t key_data_length = 0;
  uint32_t body_length;
  uint32_t n;

  for(int i = 0; i < sim.nb_aps; i++) {
    struct sim_ap *a = &sim.aps[i];
    struct vap_handshake *hs = &vap_hs[i];

    if(ap >= 0 && i != ap) continue;
    if(!a->associated || !ap_audible(a)) continue;
    if(hs->stage != HS_DONE && hs->stage != HS_SENT_MSG3) {
      sim_log("AP %s: no finished handshake to rekey on top of",
              macstr(a->bssid));
      continue;
    }

    memset(body, 0, sizeof(body));
    key_data = (uint8_t *)&fr->key_frame + EAPOL_KEY_BODY_LENGTH;
    hs->replay++;
    hs->gtk_index = (uint8_t)(hs->gtk_index == 1 ? 2 : 1);
    hs->pn_gtk = 0;                           /* a new key, its own numbers */

    if(vap_is_wpa2(a)) {
      uint8_t kde[24];
      uint8_t *p = kde;
      *p++ = 0xdd;
      *p++ = 0x16;
      *p++ = 0x00; *p++ = 0x0f; *p++ = 0xac;
      *p++ = 0x01;                            /* data type 1: GTK */
      *p++ = hs->gtk_index;
      *p++ = 0x00;
      memcpy(p, vap_gtk, sizeof(vap_gtk));
      /* A different key from the one message 3 handed over, so an install
       * that silently keeps the old one is visible. */
      p[0] = (uint8_t)(vap_gtk[0] ^ hs->gtk_index);

      if(!vap_aes_key_wrap(hs->ptk + 16, kde, sizeof(kde), key_data)) {
        sim_note_failure("the AP could not wrap the new group key");
        continue;
      }
      key_data_length = sizeof(kde) + 8;
    } else {
      /* WPA1 encrypts the key data with RC4 under the KEK and an IV; not
       * built here, so a TKIP rekey is reported rather than attempted. */
      sim_log("AP %s: a WPA1 group rekey needs RC4 key data, which this AP "
              "does not build — not sending it", macstr(a->bssid));
      continue;
    }

    body_length = (uint32_t)EAPOL_KEY_BODY_LENGTH + key_data_length;

    memcpy(fr->llc, eapol_llc, LLC_LENGTH);
    fr->protocol_version = EAPOL_VERSION2;
    fr->packet_type = EAPOL_TYPE_KEY;
    fr->body_length[0] = (uint8_t)((body_length >> 8) & 0xff);
    fr->body_length[1] = (uint8_t)(body_length & 0xff);

    fr->key_frame.descriptor_type = EAPOL_DTYPE_WPA2KEY;
    fr->key_frame.key_info.key_desc_ver = vap_desc_ver(a);
    fr->key_frame.key_info.key_type = 0;      /* group, not pairwise */
    fr->key_frame.key_info.key_index = hs->gtk_index & 0x03;
    fr->key_frame.key_info.key_ack = vap_rekey_set_ack;
    fr->key_frame.key_info.key_mic = 1;
    fr->key_frame.key_info.secure = 1;
    fr->key_frame.key_info.ekd = 1;
    fr->key_frame.key_length[0] = 0;
    fr->key_frame.key_length[1] = 16;
    vap_put_replay(fr->key_frame.replay_counter, hs->replay);
    memcpy(fr->key_frame.key_nonce, hs->anonce, EAPOL_NONCE_LENGTH);
    key_data[-2] = (uint8_t)((key_data_length >> 8) & 0xff);
    key_data[-1] = (uint8_t)(key_data_length & 0xff);

    vap_sign(fr, body_length, hs->ptk, vap_desc_ver(a));

    n = vap_wrap_data(out, a, a->bssid, body, LLC_LENGTH + 4 + body_length);
    sim_log("AP %s: group rekey, key id %u, %u bytes of wrapped key data",
            macstr(a->bssid), hs->gtk_index, key_data_length);
    queue_frame(out, n, a->rssi, a->channel);
    vap_stats.eapol_to_sta++;
    vap_stats.rekeys_sent++;
    hs->rekey_pending = 1;
  }
}

/**
 * @brief Start a fresh four-way handshake on a live association.
 *
 * What hostapd's `wpa_ptk_rekey` does periodically. The access point sends
 * message 1 again, with a new ANonce and the next replay counter, and expects
 * message 2 back.
 *
 * Issue #26 finding 1 says the rabbit ignores it: eapol_input_msg1() returns
 * early unless eapol_state is EAPOL_S_MSG1 or EAPOL_S_MSG3, and after a
 * completed handshake it is EAPOL_S_GROUP or EAPOL_S_RUN. The AP then gives
 * up and deauthenticates, and the rabbit reconnects from scratch.
 */
void vap_ptk_rekey(int ap)
{
  for(int i = 0; i < sim.nb_aps; i++) {
    struct vap_handshake *hs = &vap_hs[i];
    if(ap >= 0 && i != ap) continue;
    if(!sim.aps[i].associated || !ap_audible(&sim.aps[i])) continue;
    if(hs->stage != HS_DONE && hs->stage != HS_SENT_MSG3) {
      sim_log("AP %s: no finished handshake to rekey the pairwise key on top of",
              macstr(sim.aps[i].bssid));
      continue;
    }
    sim_log("AP %s: starting a fresh four-way handshake on a live association",
            macstr(sim.aps[i].bssid));
    hs->stage = HS_IDLE;
    vap_stats.ptk_rekeys_sent++;
    vap_send_msg1(i);
  }
}

/**
 * @brief Repeat an authentication reply the station did not ask for.
 *
 * A real access point retransmits. It matters here because
 * ieee80211_input_mgt() calls ieee80211_associate() on every successful
 * authentication reply, and ieee80211_associate() modifies the
 * ieee80211_encryption it reads. A second association therefore builds its
 * RSN element out of an already-chewed value, and nothing in between resets
 * it: only rt2501_auth() does that, and it is not called again.
 */
void vap_reauth(int ap)
{
  uint8_t out[VAP_FRAME_MAX];
  uint32_t n;

  for(int i = 0; i < sim.nb_aps; i++) {
    if(ap >= 0 && i != ap) continue;
    if(!sim.aps[i].up) continue;
    sim_log("AP %s: repeating the authentication reply, unasked",
            macstr(sim.aps[i].bssid));
    sim.aps[i].authenticated = 1;
    n = build_auth_resp(out, &sim.aps[i], IEEE80211_STATUS_SUCCESS);
    queue_frame(out, n, sim.aps[i].rssi, sim.aps[i].channel);
    vap_stats.auth_responses++;
  }
}

void vap_set_up(int ap, int up)
{
  for(int i=0;i<sim.nb_aps;i++) {
    if(ap >= 0 && i != ap) continue;
    sim.aps[i].up = up;
    if(!up) {
      sim.aps[i].associated = 0;
      sim.aps[i].authenticated = 0;
      memset(&vap_hs[i], 0, sizeof(vap_hs[i]));
    }
    sim_log("AP %s: %s", macstr(sim.aps[i].bssid), up ? "powered on" : "powered off");
  }
}

/**
 * @brief An attacker's data frame: the AP's addresses, no encryption.
 *
 * What anyone in radio range can send without the password, and what the
 * stock receive path accepted once associated (FragAttacks CVE-2020-26140
 * class; the 2026-11-08 audit's F1). As `eapol`, the payload is an EAPOL-Key
 * message 1 with a high replay counter -- the frame that made the rabbit
 * replace its PTK and lose the link (F2); otherwise an ARP-shaped payload.
 * rx_protected drops both; ieee80211_plain_dropped counts them.
 */
void vap_inject_plain(int ap, int eapol)
{
  uint8_t body[sizeof(struct eapol_frame) + 64];
  uint8_t out[VAP_FRAME_MAX];
  uint32_t len, n;

  for(int i = 0; i < sim.nb_aps; i++) {
    struct sim_ap *a = &sim.aps[i];
    if(ap >= 0 && i != ap) continue;
    if(!a->associated || !ap_audible(a)) continue;
    memset(body, 0, sizeof body);
    if(eapol) {
      struct eapol_frame *fr = (struct eapol_frame *)body;
      uint32_t body_length = (uint32_t)EAPOL_KEY_BODY_LENGTH;
      memcpy(fr->llc, eapol_llc, LLC_LENGTH);
      fr->protocol_version = EAPOL_VERSION2;
      fr->packet_type = EAPOL_TYPE_KEY;
      fr->body_length[0] = (uint8_t)((body_length >> 8) & 0xff);
      fr->body_length[1] = (uint8_t)(body_length & 0xff);
      fr->key_frame.descriptor_type = EAPOL_DTYPE_WPA2KEY;
      fr->key_frame.key_info.key_desc_ver = vap_desc_ver(a);
      fr->key_frame.key_info.key_type = 1;
      fr->key_frame.key_info.key_ack  = 1;
      fr->key_frame.key_length[1] = 16;
      vap_put_replay(fr->key_frame.replay_counter, vap_hs[i].replay + 1000);
      memset(fr->key_frame.key_nonce, 0x5a, EAPOL_NONCE_LENGTH);
      len = LLC_LENGTH + 4 + body_length;
    } else {
      /* LLC/SNAP, EtherType ARP, and a request for the rabbit's address. */
      static const uint8_t arp[] = {
        0xaa, 0xaa, 0x03, 0x00, 0x00, 0x00, 0x08, 0x06,
        0x00, 0x01, 0x08, 0x00, 0x06, 0x04, 0x00, 0x01 };
      memcpy(body, arp, sizeof arp);
      len = sizeof arp + 20;
    }
    n = vap_wrap_data(out, a, a->bssid, body, len);
    out[1] &= (uint8_t)~IEEE80211_FC1_PROTECTED;   /* the attacker has no key */
    sim_log("AP %s: an attacker's plaintext %s frame, from the AP's address",
            macstr(a->bssid), eapol ? "EAPOL message 1" : "ARP");
    queue_frame(out, n, a->rssi, a->channel);
    vap_stats.plain_injected++;
    return;
  }
  sim_log("vap: no associated AP to inject a plaintext frame from");
}

/**
 * @brief One protected data frame from the AP, with the next packet number.
 *
 * An ARP request for the rabbit's address, to the rabbit or to everybody.
 * ./rabbit has no gateway behind its AP, so this is the traffic the CCMP
 * replay scenarios count.
 */
void vap_send_data(int ap, int group)
{
  static const uint8_t arp[] = {
    0xaa, 0xaa, 0x03, 0x00, 0x00, 0x00, 0x08, 0x06,
    0x00, 0x01, 0x08, 0x00, 0x06, 0x04, 0x00, 0x01 };
  uint8_t body[sizeof arp + 20];
  uint8_t out[VAP_FRAME_MAX];
  uint32_t n;

  for(int i = 0; i < sim.nb_aps; i++) {
    struct sim_ap *a = &sim.aps[i];
    const struct vap_queued *sent;
    if(ap >= 0 && i != ap) continue;
    if(!a->associated || !ap_audible(a)) continue;
    if(!vap_hs[i].secure) {
      sim_log("AP %s: no keys yet, no protected data frame", macstr(a->bssid));
      return;
    }
    memset(body, 0, sizeof body);
    memcpy(body, arp, sizeof arp);
    n = vap_wrap_data(out, a, a->bssid, body, sizeof body);
    if(group) memset(out + 4, 0xff, IEEE80211_ADDR_LEN);
    queue_frame(out, n, a->rssi, a->channel);
    sent = group ? &vap_last_gr : &vap_last_uc;
    sim_log("AP %s: a data frame to %s, key id %u, PN %llu",
            macstr(a->bssid), group ? "everybody" : "the station",
            (unsigned)(sent->iv >> 30), (unsigned long long)vap_rxd_pn(sent));
    vap_stats.data_sent++;
    return;
  }
  sim_log("vap: no associated AP to send a data frame from");
}

/**
 * @brief A protected data frame the station already received, again.
 *
 * Byte for byte, with the packet number it had, so the radio decrypts it
 * exactly as it did the first time -- CCMP's integrity check has nothing to
 * say about a frame that is genuine. Only the receiver's own record of the
 * last number it took can tell, and the stock driver keeps none. With
 * `retry` the Retry bit is set, which is not an attack: an AP that missed
 * the acknowledgement sends the same frame, same number, once more.
 */
void vap_replay(int ap, int group, int retry)
{
  struct vap_queued *last = group ? &vap_last_gr : &vap_last_uc;
  int from;

  if(!(group ? vap_last_gr_set : vap_last_uc_set)) {
    sim_log("vap: no protected %s frame has been sent yet, nothing to replay",
            group ? "group" : "unicast");
    return;
  }
  from = ap_index_for_bssid(last->data + 10);
  if(from < 0 || (ap >= 0 && from != ap) || !ap_audible(&sim.aps[from])) {
    sim_log("vap: the AP of the last protected frame is not on the air");
    return;
  }
  if(retry) last->data[1] |= IEEE80211_FC1_RETRY;
  else      last->data[1] &= (uint8_t)~IEEE80211_FC1_RETRY;
  sim_log("%s %s: the last %s data frame again, key id %u, PN %llu%s",
          retry ? "AP" : "attacker, as AP", macstr(last->data + 10),
          group ? "group" : "unicast", (unsigned)(last->iv >> 30),
          (unsigned long long)vap_rxd_pn(last),
          retry ? " (Retry bit set: a retransmission)" : " (a replay)");
  queue_frame_rxd(last->data, last->length, last->rssi, last->channel, last);
  vap_stats.replays_sent++;
}

/**
 * @brief A message 1 the AP never sent.
 *
 * The 2026-11-08 audit's F2: once eapol_ptk_rekey let message 1 through on a
 * live link, a forged one -- no MIC to forge -- made the stock supplicant
 * derive and install a new PTK at message 2 and commit the attacker's
 * replay counter. rx_protected keeps a plaintext one out; this delivers one
 * as if the attacker were past that gate (or the build predated it), with
 * the Protected bit the AP's frames carry, so what is measured is the
 * handshake's own behaviour: the station must keep its live key, answer
 * the AP's real rekeys, and not let the counter it echoed lock them out.
 * The AP's own state is untouched -- it never started a handshake, so the
 * message 2 it receives is "no handshake in progress".
 */
void vap_forged_msg1(int ap)
{
  uint8_t body[sizeof(struct eapol_frame) + 64];
  uint8_t out[VAP_FRAME_MAX];
  struct eapol_frame *fr = (struct eapol_frame *)body;
  uint32_t body_length = (uint32_t)EAPOL_KEY_BODY_LENGTH;
  uint32_t n;

  for(int i = 0; i < sim.nb_aps; i++) {
    struct sim_ap *a = &sim.aps[i];
    if(ap >= 0 && i != ap) continue;
    if(!a->associated || !ap_audible(a)) continue;
    if(vap_hs[i].stage != HS_DONE) {
      sim_log("AP %s: no finished handshake to forge a message 1 against",
              macstr(a->bssid));
      continue;
    }
    memset(body, 0, sizeof body);
    memcpy(fr->llc, eapol_llc, LLC_LENGTH);
    fr->protocol_version = vap_is_wpa2(a) ? EAPOL_VERSION2 : EAPOL_VERSION;
    fr->packet_type = EAPOL_TYPE_KEY;
    fr->body_length[0] = (uint8_t)((body_length >> 8) & 0xff);
    fr->body_length[1] = (uint8_t)(body_length & 0xff);
    fr->key_frame.descriptor_type =
        vap_is_wpa2(a) ? EAPOL_DTYPE_WPA2KEY : EAPOL_DTYPE_WPAKEY;
    fr->key_frame.key_info.key_desc_ver = vap_desc_ver(a);
    fr->key_frame.key_info.key_type = 1;
    fr->key_frame.key_info.key_ack  = 1;
    fr->key_frame.key_length[1] = 16;
    vap_put_replay(fr->key_frame.replay_counter, vap_hs[i].replay + 1000);
    memset(fr->key_frame.key_nonce, 0x5a, EAPOL_NONCE_LENGTH);
    n = vap_wrap_data(out, a, a->bssid, body, LLC_LENGTH + 4 + body_length);
    sim_log("AP %s: a forged EAPOL message 1 (ANonce 5a..5a, replay counter +1000) "
            "the AP did not send; no message 3 will follow", macstr(a->bssid));
    queue_frame(out, n, a->rssi, a->channel);
    vap_stats.forged_msg1++;
    return;
  }
  sim_log("vap: no associated AP to forge a message 1 from");
}

/**
 * @brief Message 3 again, as an AP retransmits it when message 4 was lost.
 *
 * Same ANonce, same GTK and IGTK, the next replay counter, a fresh MIC. The
 * station answers with message 4 again and must not hand the radio the
 * keys it already holds: reinstalling a key resets its replay counter,
 * which is KRACK (CVE-2017-13077 pairwise, -13080 group; gtk_no_reinstall,
 * eapol_ptk_install).
 */
void vap_resend_msg3(int ap)
{
  for(int i = 0; i < sim.nb_aps; i++) {
    struct vap_handshake *hs = &vap_hs[i];
    if(ap >= 0 && i != ap) continue;
    if(!sim.aps[i].associated || !ap_audible(&sim.aps[i])) continue;
    if(hs->stage != HS_DONE && hs->stage != HS_SENT_MSG3) {
      sim_log("AP %s: no message 3 to retransmit", macstr(sim.aps[i].bssid));
      continue;
    }
    sim_log("AP %s: retransmitting message 3, as if message 4 had been lost",
            macstr(sim.aps[i].bssid));
    vap_stats.msg3_resent++;
    vap_send_msg3(i);
  }
}

/**
 * @brief A group key message whose declared body is longer than the frame.
 *
 * The 2026-11-08 audit's F3: eapol_input_msg3() and the group handler
 * computed the MIC over body_length + 4 bytes with body_length read from
 * the frame -- 65 539 bytes from a receive buffer of a few hundred. The
 * frame is a plausible group message otherwise (Secure, MIC, the next
 * replay counter, Protected on the air). The MIC is garbage: an attacker
 * cannot sign. The driver copies the frame into its static receive queue
 * before eapol_input() runs, so the over-read is not a sanitizer report
 * here; the scenario reads the firmware's own counter instead.
 */
void vap_eapol_oversized(int ap)
{
  uint8_t body[sizeof(struct eapol_frame) + 64];
  uint8_t out[VAP_FRAME_MAX];
  struct eapol_frame *fr = (struct eapol_frame *)body;
  uint32_t carried = (uint32_t)EAPOL_KEY_BODY_LENGTH + 24;   /* what is really there */
  uint32_t n;

  for(int i = 0; i < sim.nb_aps; i++) {
    struct sim_ap *a = &sim.aps[i];
    struct vap_handshake *hs = &vap_hs[i];
    if(ap >= 0 && i != ap) continue;
    if(!a->associated || !ap_audible(a)) continue;
    if(hs->stage != HS_DONE) {
      sim_log("AP %s: no finished handshake to follow with a group message",
              macstr(a->bssid));
      continue;
    }
    memset(body, 0, sizeof body);
    memcpy(fr->llc, eapol_llc, LLC_LENGTH);
    fr->protocol_version = vap_is_wpa2(a) ? EAPOL_VERSION2 : EAPOL_VERSION;
    fr->packet_type = EAPOL_TYPE_KEY;
    fr->body_length[0] = 0xff;      /* 65535 bytes, says the frame */
    fr->body_length[1] = 0xff;
    fr->key_frame.descriptor_type =
        vap_is_wpa2(a) ? EAPOL_DTYPE_WPA2KEY : EAPOL_DTYPE_WPAKEY;
    fr->key_frame.key_info.key_desc_ver = vap_desc_ver(a);
    fr->key_frame.key_info.key_type = 0;
    fr->key_frame.key_info.key_index = 1;
    fr->key_frame.key_info.key_mic  = 1;
    fr->key_frame.key_info.secure   = 1;
    fr->key_frame.key_length[1] = 16;
    vap_put_replay(fr->key_frame.replay_counter, hs->replay + 1);
    memset(fr->key_frame.key_mic, 0xa5, EAPOL_KEYMIC_LENGTH);
    fr->key_frame.key_data_length[1] = 24;
    n = vap_wrap_data(out, a, a->bssid, body, LLC_LENGTH + 4 + carried);
    sim_log("AP %s: a group key message declaring a 65535-byte body in a "
            "%u-byte frame", macstr(a->bssid), n);
    queue_frame(out, n, a->rssi, a->channel);
    vap_stats.eapol_oversized++;
    return;
  }
  sim_log("vap: no associated AP to send an oversized EAPOL frame from");
}

int vap_sta_ptk_synced(void)
{
  for(int i = 0; i < sim.nb_aps; i++)
    if(sim.aps[i].associated && vap_hs[i].tk_live_set)
      return vap_sta_ptk && memcmp(vap_hs[i].tk_live, vap_sta_tk, 16) == 0;
  return 0;
}

void vap_drop_eapol(int count)
{
  vap_eapol_drops = count;
  sim_log("radio: the next %d EAPOL frame%s will be swallowed", count,
          count == 1 ? "" : "s");
}

/**
 * @brief One pass of the radio: beacons out, queued frames in.
 *
 * Called from the main loop, once per virtual tick.
 */
void vap_poll(void)
{
  if(!vap_radio_up) return;

  /* `hostapd`: its element before the first beacon, and its clock while a
   * handshake runs (the EAPOL-Key retries are its own timers). */
  for(int i=0;i<sim.nb_aps;i++) {
    if(!sim.aps[i].hostapd) continue;
    if(vap_hostapd_ie_len == 0 && vap_next_beacon_ms == 0) vap_hostapd_conf(i);
    if(sim.aps[i].associated && !vap_hostapd_open && sim_now() > vap_hostapd_ticked) {
      uint32_t d = sim_now() - vap_hostapd_ticked;
      vap_hostapd_ticked = sim_now();
      vap_hostapd_lines(i, vap_hostapd_ask("TICK %u", d));
    }
  }

  /* Beacons, every 100 ms of virtual time, from every audible AP. This is
   * what keeps a connected rabbit from deciding the AP has gone: see
   * IEEE80211_RUN_TIMEOUT in ieee80211_timer(). */
  if(sim_now() >= vap_next_beacon_ms) {
    uint8_t out[VAP_FRAME_MAX];
    vap_next_beacon_ms = sim_now() + 100;
    for(int i=0;i<sim.nb_aps;i++) {
      if(!ap_audible(&sim.aps[i])) continue;
      uint32_t n = build_beacon(out, &sim.aps[i], 0, NULL);
      queue_frame(out, n, sim.aps[i].rssi, sim.aps[i].channel);
      vap_stats.beacons_sent++;
    }
    /* forged-beacons: the stranger, on the first AP's channel, so the
       scan hears it where it hears the AP (review S-1). Logged once. */
    for(int k=0;k<sim.nb_forged && sim.nb_aps > 0;k++) {
      const char *what;
      uint32_t n = build_forged_beacon(out, sim.forged[k], &what);
      if(vap_stats.beacons_sent <= (uint32_t)sim.nb_aps)
        sim_log("attacker: beacon with %s, beside every beacon round", what);
      queue_frame(out, n, -40, sim.aps[0].channel);
    }
  }

  /* Deliver what is queued, as the USB receive callback would. */
  while(vap_queue_count > 0) {
    struct vap_queued *q = &vap_queue[vap_queue_head];
    vap_queue_head = (vap_queue_head + 1) % VAP_QUEUE_DEPTH;
    vap_queue_count--;
    if(q->channel != vap_channel) continue;   /* the radio moved on */
    vap_stats.rx_frames++;
    /* The radio's cipher engine: a protected data frame is decrypted when
     * a pairwise key is installed and reported CipherErr -- dropped before
     * the driver sees it -- when none is. rt2501usb.c's filter does the
     * latter on the hardware; here it is the one place the model has. */
    if((q->data[0] & IEEE80211_FC0_TYPE_MASK) == IEEE80211_FC0_TYPE_DATA
       && (q->data[1] & IEEE80211_FC1_PROTECTED) && !vap_sta_ptk) {
      vap_stats.rx_cipher_err++;
      continue;
    }
    /* ...and decrypted with the key the station holds, which has to be the
     * one the AP encrypted with. addr2 says which AP. */
    if((q->data[0] & IEEE80211_FC0_TYPE_MASK) == IEEE80211_FC0_TYPE_DATA
       && (q->data[1] & IEEE80211_FC1_PROTECTED) && q->length >= 16) {
      int from = ap_index_for_bssid(q->data + 10);
      if(from >= 0 && vap_hs[from].tk_live_set
         && memcmp(vap_hs[from].tk_live, vap_sta_tk, 16) != 0) {
        vap_stats.rx_cipher_err++;
        vap_stats.ptk_mismatch++;
        sim_log("radio: a protected frame from AP %s under a key the station "
                "does not hold -- cipher error, dropped", macstr(q->data + 10));
        continue;
      }
    }
    /* Delivered in a buffer of exactly its own length, as the radio's
     * receive buffer bounds it: under ASan a parser that reads past the
     * frame -- a MIC computed over a length the frame declared rather
     * than the one it has (eapol_mic_len) -- is caught here and not on a
     * rabbit. */
    {
      uint8_t *exact = malloc(q->length);
      if(exact == NULL) { sim_note_failure("out of memory"); return; }
      memcpy(exact, q->data, q->length);
      /* What rt2501_rx_callback() copies out of the receive descriptor
       * before it calls ieee80211_input(), in a build with
       * ccmp_replay_count; a build without has no such variables. */
      if(&ieee80211_rxd_iv != NULL) {
        ieee80211_rxd_alg = q->alg;
        ieee80211_rxd_iv  = q->iv;
        ieee80211_rxd_eiv = q->eiv;
      }
      ieee80211_input(exact, q->length, (int16_t)(q->rssi + vap_noise()));
      free(exact);
    }
  }
}
