/**
 * @file sim.h
 * @brief Virtual clock and scenario for the rabbit emulator.
 *
 * Time here is not wall-clock time. The firmware's only clock is
 * `counter_timer`, a 1 ms counter the system timer interrupt increments, read
 * through sysTimems(); the emulator writes it itself. So IEEE80211_RUN_TIMEOUT
 * (600 ticks of 100 ms, ten minutes on the hardware) passes in a few
 * milliseconds of host time, and a run is reproducible: the same scenario
 * yields the same transcript, because nothing depends on how fast the host is.
 */
#ifndef _SIM_H_
#define _SIM_H_

#include <stdint.h>

#define SIM_MAX_APS      8
/* 512: the CCMP probation scenario needs 294 events (review C-9, 2026-11-18). */
#define SIM_MAX_EVENTS   512
#define SIM_SSID_MAXLEN  32

enum {
  SIM_SEC_OPEN,
  SIM_SEC_WEP,
  SIM_SEC_WPA_TKIP,     /* WPA1, vendor IE, TKIP            */
  SIM_SEC_WPA2_TKIP,    /* WPA2, RSN IE, TKIP pairwise      */
  SIM_SEC_WPA2_CCMP,    /* WPA2, RSN IE, CCMP pairwise      */
  SIM_SEC_WPA2_MIXED,   /* RSN IE advertising TKIP AND CCMP */
  SIM_SEC_WPA3_SAE,     /* RSN IE with AKM 8 (SAE) only     */
  SIM_SEC_WPA2_WPA3,    /* transition mode: PSK + SAE       */
};

struct sim_ap {
  uint8_t  bssid[6];
  char     ssid[SIM_SSID_MAXLEN + 1];
  uint8_t  channel;
  int16_t  rssi;
  int      security;
  int      up;              /* 0 = powered off / out of range            */
  int      pmf;             /* 1 = refuse unprotected deauth (802.11w)   */
  int      sae_token;       /* 1 = demand an anti-clogging token first   */
  int      sae_asked;       /* whether this AP has asked yet             */
  int      sae_h2e_only;    /* 1 = H2E commits only (hostapd sae_pwe=1)  */
  int      sae_h2e;         /* 1 = H2E offered, both taken (sae_pwe=2)   */
  int      sae_used_h2e;    /* the last SAE commit was hash-to-element   */
  uint32_t assoc_id;
  int      associated;      /* the rabbit completed assoc with this one  */
  int      authenticated;   /* open-system auth done                     */
  int      mute;            /* 1 = drops data from the station, says nothing */
  int      livebox;         /* 1 = a box's crowded beacon: country, ERP, HT,
                               WMM, WPS, vendor elements (issue #163)        */
  int      n_only;          /* 1 = HT required: the basic rate set carries
                               the HT PHY membership selector                */
  int      mfpc;            /* 1 = WPA2 announcing PMF capable (MFPC), not
                               required, nothing else changed                */
  int      wpa1_too;        /* 1 = also advertises WPA1 (vendor IE) with
                               the RSN IE's CCMP, as a MikroTik set to
                               wpa-psk,wpa2-psk does (issue #163)          */
  uint8_t  sta_wpa1_group;  /* the station's WPA1 request, 0 = none      */
  uint8_t  sta_wpa1_pairwise;
  int      strict_eapol;    /* 1 = drops an EAPOL-Key frame whose declared
                               body is longer than its fields and key data,
                               as a stricter authenticator may (issue #163) */
  int      sae_auth;        /* ...and it was SAE, so the AKM-defined key
                               schedule applies to the handshake         */
  uint8_t  sta_rsn[40];     /* the RSN IE of the association request,    */
  uint8_t  sta_rsn_len;     /* which message 2 must repeat byte for byte */
  uint8_t  sta_akm;         /* its AKM suite type                        */
  uint8_t  sta_rsnxe[8];    /* its RSN Extension element, if any, which  */
  uint8_t  sta_rsnxe_len;   /* message 2 must repeat as well             */
  int      hostapd;         /* 1 = the RSN element, the judgement of the
                               association request's and the four-way
                               handshake are hostapd 2.11's own
                               (vap.c), not this AP's (2026-12-23) */
  int      esp_softap;      /* 1 = an ESP32 soft-AP's 802.11b/g beacon: TIM
                               and ERP, nothing else added                  */
  int      decline_auth;    /* answer open-system authentication with this
                               status (37: declined), as a mesh node steering
                               a client does; 0 = accept (2026-11-24)        */
};

enum {
  SIM_EV_NONE,
  SIM_EV_DEAUTH,        /* AP deauthenticates the rabbit        */
  SIM_EV_DEAUTH_PROT,   /* ... with a valid 802.11w MMIE        */
  SIM_EV_DISASSOC,      /* AP disassociates the rabbit          */
  SIM_EV_AP_DOWN,       /* AP stops answering entirely          */
  SIM_EV_AP_UP,
  SIM_EV_AP_SECURITY,   /* AP is reconfigured: new security, restart */
  SIM_EV_AP_RESTART,    /* AP restarts: broadcast deauth, forgets all */
  SIM_EV_AP_FORGET,     /* AP forgets the station and says nothing   */
  SIM_EV_SERVER_VANISH, /* the warren's sockets die with no FIN      */
  SIM_EV_STALL,         /* the link carries nothing for arg ms     */
  SIM_EV_EXPECT_REASSOC,/* assert the rabbit has reached RUN >= n times */
  SIM_EV_EXPECT_XMPP,   /* assert >= n connections opened to port 5222 */
  SIM_EV_DROP_EAPOL,    /* swallow the next N EAPOL frames      */
  SIM_EV_REAUTH,        /* AP re-sends an authentication reply  */
  SIM_EV_REKEY,         /* AP rotates the group key             */
  SIM_EV_PTK_REKEY,     /* AP restarts the four-way handshake   */
  SIM_EV_SERVER_DROP,   /* the warren's sockets close           */
  SIM_EV_SERVER_CLOSE,  /* …after announcing </stream:stream>   */
  SIM_EV_ARP,           /* the gateway answers ARP, or stops    */
  SIM_EV_STOP,          /* end the run                          */
  SIM_EV_EXPECT_STATE,  /* assert ieee80211_state at this tick   */
  SIM_EV_REFUSE_STATE,  /* assert it is NOT that state            */
  SIM_EV_UPLOAD,        /* the phone POSTs --upload to the upgrade page */
  SIM_EV_GET,
  SIM_EV_DNS,           /* the phone GETs a page of the config server */
  SIM_EV_EXPECT_FLASH,  /* assert flashFirmware was reached n times     */
  SIM_EV_EXPECT_NO_RESET, /* assert the firmware never asked for a reset */
  SIM_EV_RFID,          /* a tag is presented to the reader, or taken away */
  SIM_EV_BUTTON,        /* the head button is pressed, or released */
  SIM_EV_EAR_HAND,      /* an ear turned by hand: ear (arg), holes (arg2) */
  SIM_EV_INJECT_PLAIN,  /* an attacker's plaintext data frame     */
  SIM_EV_INJECT_PROBE,  /* a probe request with an oversized SSID (config mode) */
  SIM_EV_DHCP_ROGUE,
  SIM_EV_USB_HOST_STOP, /* the USB host controller stops (usb_watch) */    /* an attacker's unsolicited DHCP ACK */
  SIM_EV_EXPECT_PLAIN_DROPPED, /* assert >= n plaintext frames refused */
  SIM_EV_FORGED_MSG1,   /* a message 1 the AP did not send           */
  SIM_EV_RESEND_MSG3,   /* the AP retransmits message 3              */
  SIM_EV_EAPOL_OVERSIZED, /* a group message declaring a 64 KB body  */
  SIM_EV_EXPECT_PTK_INSTALLS,   /* assert exactly n pairwise key installs */
  SIM_EV_EXPECT_GROUP_INSTALLS, /* assert exactly n group key installs    */
  SIM_EV_EXPECT_PTK_SYNCED,     /* assert the station's PTK is the AP's   */
  SIM_EV_EXPECT_EAPOL_BADLEN,   /* assert >= n EAPOL frames refused for length */
  SIM_EV_EXPECT_TKIP_REFUSED,   /* assert >= n networks refused for pairwise TKIP */
  SIM_EV_EXPECT_TX_RATE,        /* assert >= n frames handed to the radio at RT2501 rate r */
  SIM_EV_EXPECT_SAE_REFUSED,    /* assert >= n PSK attempts refused on a SAE network */
  SIM_EV_EXPECT_SAE,    /* assert which SAE derivation the AP saw */
  SIM_EV_HTTP_BIG,      /* the gateway answers HTTP itself, with a huge body */
  SIM_EV_HTTP_BIGHEAD,  /* the same, as a header block that never ends */
  SIM_EV_AP_DATA,       /* the AP sends one protected data frame          */
  SIM_EV_AP_REPLAY,     /* a protected data frame already received, again */
  SIM_EV_EXPECT_REPLAY, /* assert the firmware's CCMP replay counters     */
  SIM_EV_EXPECT_DATA_UP,/* assert how many data frames the driver handed up */
  SIM_EV_INJECT_BEACON, /* a beacon whose element runs past the frame (arg: which) */
  SIM_EV_INJECT_PROBE_SHORT, /* a probe request whose SSID element runs past the frame */
  SIM_EV_EXPECT_MODE,   /* assert ieee80211_mode: master (arg 1) or managed (0) */
};

struct sim_event {
  uint32_t at_ms;
  int      kind;
  int      ap;          /* index into the AP table, -1 = all     */
  int      arg;         /* reason code, count, expected state... */
  int      arg2, arg3;  /* expect-replay: group, retransmissions */
  int      fired;
  /* Set by the "fetch <ms>" form: at_ms is a delay, counted from the moment
   * the rabbit starts downloading a resource, and the event is not due until
   * sim_note_fetch() has turned it into a time. Guessing a wall-clock moment
   * for "while the sound is still coming" is how a scenario passes because
   * the thing it meant to interrupt had already finished. */
  int      rel_fetch;
  /* `rfid <16 hex>`: the tag's eight bytes; arg says whether one is there. */
  uint8_t  tag[8];
  /* `get <path>`: the page the phone asks for. */
  char     path[512];   /* the whole setup form, as a browser sends it, is ~160 (2026-12-27) */
};

/* The scenario, parsed once from a file. */
struct sim_scenario {
  struct sim_ap    aps[SIM_MAX_APS];
  int              nb_aps;
  struct sim_event events[SIM_MAX_EVENTS];
  int              nb_events;
  char             psk[64];
  char             hostapd_psk[64];  /* `hostapd-psk`: the AP's, when it differs */
  char             conf[512];   /* a config page, as mkconf.py writes one */
  uint32_t         stop_ms;
  uint32_t         tick_ms;      /* how much virtual time one loop costs */
  int              realtime;     /* pace the loop to the wall clock */
  uint32_t         fast_from, fast_to; /* `fast`: unpaced between these */
  int              run_entries;  /* how many times ieee80211_state reached RUN */
  int              config_mode;  /* the head button is held at power-on */
  int              follow_resets; /* `follow-resets`: every reset starts a new boot */
  /* forged-beacons: a stranger's beacon with each of these elements, next
     to every beacon round, on the first AP's channel (review S-1) */
  int              forged[8];
  int              nb_forged;
  uint32_t         decoder_kbps; /* the bit rate the decoder plays at, 0 = bottomless */
  uint32_t         segment;      /* the phone's TCP segment size, 0 = default */
  int              resets;       /* how often the firmware asked for a reset */
  int              last_reset_reason;
  uint32_t         data_up;      /* data frames the driver handed up (./rabbit) */
};

extern struct sim_scenario sim;

int  sim_load(const char *path);
void sim_default(void);
void sim_advance(uint32_t ms);
void sim_pace(void);
uint32_t sim_now(void);
void sim_run_events(void);
void sim_note_fetch(void);
void sim_log(const char *fmt, ...);
int  sim_failures(void);
void sim_note_failure(const char *why);
/* The 2026-11-08 audit's events -- forged message 1, retransmitted message
   3, oversized EAPOL, and the key-install assertions -- are the same for
   ./rabbit and ./rabbit-vm, so one handler serves both. 1 when e was one. */
int sim_audit_event(struct sim_event *e);
/* One summary line of ccmp_replay_count's counters, when the build has them. */
void sim_replay_summary(void);
/* Fill a buffer from an xorshift seeded with `seed`; zeros when seed is 0.
 * Stands in for what external RAM holds at power-up. */
void sim_fill_noise(uint8_t *buf, uint32_t len, uint32_t seed);
const char *sim_security_name(int security);
const char *sim_state_name(int state);

#endif /* _SIM_H_ */
