/* hostapd's WPA authenticator, alone, for the rabbit emulator's virtual AP.
 *
 * The virtual AP's own four-way handshake (../src/vap.c) derives its keys
 * with the firmware's prf(): a mistake shared by both ends passes there, and
 * one did (WPA3's key schedule, 2026-11-08). This is the other end written
 * by somebody else: hostapd 2.11's src/ap/wpa_auth.c and wpa_auth_ie.c,
 * unmodified, with hostapd's own crypto -- the code ESP-IDF's soft-AP runs
 * its handshake with (components/wpa_supplicant/src/ap/wpa_auth.c is a fork
 * of it), set up as esp_hostap.c sets it up for WIFI_AUTH_WPA2_PSK with
 * CCMP: RSN, AKM PSK, pairwise and group CCMP, EAPOL version 2, management
 * frame protection off or optional. No radio, no kernel: the 802.11 frames
 * around the handshake stay vap.c's.
 *
 * It answers on stdout what it is asked on stdin, one line each, bytes in
 * hex, and "." when it has nothing more to say:
 *
 *   CONF <bssid> <ssid> <passphrase> <mfp>   -> IE <rsn element>
 *   ASSOC <station> <its rsn element>        -> OK | REJECT <n>, then EAPOL...
 *   RX <eapol frame>                         -> EAPOL..., KEY..., AUTHORIZED
 *   TICK <ms>                                the emulator's clock moved: timers
 *   DISASSOC
 *
 *   EAPOL <frame>            to send to the station
 *   KEY <addr> <idx> <key>   a key hostapd installs (addr ff..: the group's)
 *   AUTHORIZED <0|1>         the port opens: the handshake is over
 *   DISCONNECT <reason>      hostapd gives the station up
 *   LOG <text>               what hostapd says of it
 *
 * Time is the emulator's: eloop's timers (the EAPOL-Key retries) fire on
 * TICK, so a run is the same on any machine.
 */
#include "utils/includes.h"

#include "utils/common.h"
#include "utils/eloop.h"
#include "common/defs.h"
#include "common/eapol_common.h"
#include "common/ieee802_11_defs.h"
#include "common/wpa_common.h"
#include "crypto/sha1.h"
#include "ap/wpa_auth.h"

/* --- eloop, on the emulator's clock --------------------------------------- */

struct timer {
	uint64_t at;                    /* microseconds */
	eloop_timeout_handler handler;
	void *eloop_data, *user_data;
	struct timer *next;
};
static struct timer *timers;
static uint64_t now_us;

int eloop_register_timeout(unsigned int secs, unsigned int usecs,
			   eloop_timeout_handler handler, void *eloop_data, void *user_data)
{
	struct timer *t = os_zalloc(sizeof(*t)), **p = &timers;

	if (!t)
		return -1;
	t->at = now_us + (uint64_t) secs * 1000000 + usecs;
	t->handler = handler;
	t->eloop_data = eloop_data;
	t->user_data = user_data;
	while (*p && (*p)->at <= t->at)
		p = &(*p)->next;
	t->next = *p;
	*p = t;
	return 0;
}

int eloop_cancel_timeout(eloop_timeout_handler handler, void *eloop_data, void *user_data)
{
	struct timer **p = &timers;
	int n = 0;

	while (*p) {
		struct timer *t = *p;

		if (t->handler == handler &&
		    (t->eloop_data == eloop_data || eloop_data == ELOOP_ALL_CTX) &&
		    (t->user_data == user_data || user_data == ELOOP_ALL_CTX)) {
			*p = t->next;
			os_free(t);
			n++;
		} else {
			p = &t->next;
		}
	}
	return n;
}

int eloop_is_timeout_registered(eloop_timeout_handler handler, void *eloop_data, void *user_data)
{
	struct timer *t;

	for (t = timers; t; t = t->next)
		if (t->handler == handler && t->eloop_data == eloop_data && t->user_data == user_data)
			return 1;
	return 0;
}

int eloop_deplete_timeout(unsigned int secs, unsigned int usecs,
			  eloop_timeout_handler handler, void *eloop_data, void *user_data)
{
	uint64_t at = now_us + (uint64_t) secs * 1000000 + usecs;
	struct timer *t;

	for (t = timers; t; t = t->next)
		if (t->handler == handler && t->eloop_data == eloop_data && t->user_data == user_data) {
			if (t->at <= at)
				return 0;
			eloop_cancel_timeout(handler, eloop_data, user_data);
			eloop_register_timeout(secs, usecs, handler, eloop_data, user_data);
			return 1;
		}
	return -1;
}

static void run_timers(void)
{
	while (timers && timers->at <= now_us) {
		struct timer *t = timers;

		timers = t->next;
		t->handler(t->eloop_data, t->user_data);
		os_free(t);
	}
}

/* What the PMKSA cache names of a RADIUS server and of VLANs: a soft-AP has
 * neither, and nothing here is ever called. */
struct radius_class_data;
struct hostapd_data;
struct sta_info;
struct vlan_description;
void radius_free_class(struct radius_class_data *c) { (void) c; }
int radius_copy_class(struct radius_class_data *dst, const struct radius_class_data *src)
{
	(void) dst; (void) src;
	return 0;
}
int ap_sta_set_vlan(struct hostapd_data *hapd, struct sta_info *sta, struct vlan_description *vlan)
{
	(void) hapd; (void) sta; (void) vlan;
	return 0;
}

/* --- what hostapd asks of its driver -------------------------------------- */

static struct wpa_authenticator *auth;
static struct wpa_state_machine *sta_sm;
static u8 sta_addr[ETH_ALEN];
static u8 pmk[PMK_LEN];
static int authorized;

static void hex(const char *what, const u8 *d, size_t n)
{
	size_t i;

	printf("%s ", what);
	for (i = 0; i < n; i++)
		printf("%02x", d[i]);
}

static void cb_logger(void *ctx, const u8 *addr, logger_level level, const char *txt)
{
	(void) ctx; (void) addr; (void) level;
	printf("LOG %s\n", txt);
}

static void cb_disconnect(void *ctx, const u8 *addr, u16 reason)
{
	(void) ctx; (void) addr;
	printf("DISCONNECT %u\n", reason);
}

static void cb_set_eapol(void *ctx, const u8 *addr, wpa_eapol_variable var, int value)
{
	(void) ctx; (void) addr;
	if (var == WPA_EAPOL_authorized) {
		authorized = value;
		printf("AUTHORIZED %d\n", value);
	}
}

static int cb_get_eapol(void *ctx, const u8 *addr, wpa_eapol_variable var)
{
	(void) ctx; (void) addr; (void) var;
	return -1;
}

static const u8 *cb_get_psk(void *ctx, const u8 *addr, const u8 *p2p_dev_addr,
			    const u8 *prev_psk, size_t *psk_len, int *vlan_id)
{
	(void) ctx; (void) addr; (void) p2p_dev_addr;
	if (psk_len)
		*psk_len = PMK_LEN;
	if (vlan_id)
		*vlan_id = 0;
	return prev_psk ? NULL : pmk;       /* one passphrase, as a soft-AP has */
}

static int cb_set_key(void *ctx, int vlan_id, enum wpa_alg alg, const u8 *addr, int idx,
		      u8 *key, size_t key_len, enum key_flag key_flag)
{
	static const u8 group[ETH_ALEN] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

	(void) ctx; (void) vlan_id; (void) key_flag;
	if (alg == WPA_ALG_NONE || !key)
		return 0;
	hex("KEY", addr ? addr : group, ETH_ALEN);
	printf(" %d", idx);
	hex("", key, key_len);
	printf("\n");
	return 0;
}

static int cb_get_seqnum(void *ctx, const u8 *addr, int idx, u8 *seq)
{
	(void) ctx; (void) addr; (void) idx;
	os_memset(seq, 0, 6);               /* no group frame sent yet */
	return 0;
}

static int cb_send_eapol(void *ctx, const u8 *addr, const u8 *data, size_t data_len, int encrypt)
{
	(void) ctx; (void) addr; (void) encrypt;
	hex("EAPOL", data, data_len);
	printf("\n");
	return 0;
}

static int cb_for_each_sta(void *ctx, int (*cb)(struct wpa_state_machine *sm, void *ctx), void *cb_ctx)
{
	(void) ctx;
	return sta_sm ? cb(sta_sm, cb_ctx) : 0;
}

static int cb_for_each_auth(void *ctx, int (*cb)(struct wpa_authenticator *a, void *ctx), void *cb_ctx)
{
	(void) ctx;
	return auth ? cb(auth, cb_ctx) : 0;
}

static const struct wpa_auth_callbacks callbacks = {
	.logger = cb_logger,
	.disconnect = cb_disconnect,
	.set_eapol = cb_set_eapol,
	.get_eapol = cb_get_eapol,
	.get_psk = cb_get_psk,
	.set_key = cb_set_key,
	.get_seqnum = cb_get_seqnum,
	.send_eapol = cb_send_eapol,
	.for_each_sta = cb_for_each_sta,
	.for_each_auth = cb_for_each_auth,
};

/* --- the lines ------------------------------------------------------------ */

static size_t unhex(const char *s, u8 *out, size_t max)
{
	size_t n = os_strlen(s) / 2;

	if (n > max || hexstr2bin(s, out, n) < 0)
		return 0;
	return n;
}

static void conf(char *args)
{
	struct wpa_auth_config c;
	u8 own[ETH_ALEN], ssid[SSID_MAX_LEN], pass[64];
	char a[4][160];
	size_t ssid_len, pass_len, ie_len;
	const u8 *ie;

	os_memset(a, 0, sizeof(a));
	if (sscanf(args, "%159s %159s %159s %159s", a[0], a[1], a[2], a[3]) != 4 ||
	    unhex(a[0], own, sizeof(own)) != ETH_ALEN) {
		printf("LOG bad CONF\n");
		return;
	}
	ssid_len = unhex(a[1], ssid, sizeof(ssid));
	pass_len = unhex(a[2], pass, sizeof(pass) - 1);
	pass[pass_len] = 0;
	/* hostapd_setup_wpa_psk(): the PMK from the passphrase and the SSID. */
	pbkdf2_sha1((char *) pass, ssid, ssid_len, 4096, pmk, PMK_LEN);

	/* esp_hostap.c's hostap_init(), WIFI_AUTH_WPA2_PSK and
	 * WIFI_CIPHER_TYPE_CCMP (ESP-IDF v5.4.1). */
	os_memset(&c, 0, sizeof(c));
	c.wpa = WPA_PROTO_RSN;
	c.wpa_key_mgmt = WPA_KEY_MGMT_PSK;
	c.wpa_group = WPA_CIPHER_CCMP;
	c.wpa_pairwise = WPA_CIPHER_CCMP;
	c.rsn_pairwise = WPA_CIPHER_CCMP;
	c.eapol_version = 2;
	c.group_mgmt_cipher = WPA_CIPHER_AES_128_CMAC;
	c.sae_require_mfp = 1;
	/* 0: esp_wifi_disable_pmf_config(); 1: the soft-AP's default, capable. */
	c.ieee80211w = atoi(a[3]) ? MGMT_FRAME_PROTECTION_OPTIONAL : NO_MGMT_FRAME_PROTECTION;
	c.wpa_group_update_count = 4;
	c.wpa_pairwise_update_count = 4;
	os_memcpy(c.ssid, ssid, ssid_len);
	c.ssid_len = ssid_len;

	auth = wpa_init(own, &c, &callbacks, NULL);
	if (!auth || wpa_init_keys(auth) < 0) {
		printf("LOG wpa_init failed\n");
		return;
	}
	ie = wpa_auth_get_wpa_ie(auth, &ie_len);
	hex("IE", ie, ie_len);
	printf("\n");
}

static void disassoc(void)
{
	if (!sta_sm)
		return;
	wpa_auth_sm_event(sta_sm, WPA_DISASSOC);
	wpa_auth_sta_deinit(sta_sm);
	sta_sm = NULL;
	authorized = 0;
}

static void assoc(char *args)
{
	char a[2][160];
	u8 ie[80];
	size_t ie_len;
	enum wpa_validate_result res;

	os_memset(a, 0, sizeof(a));
	if (!auth || sscanf(args, "%159s %159s", a[0], a[1]) != 2 ||
	    unhex(a[0], sta_addr, ETH_ALEN) != ETH_ALEN) {
		printf("LOG bad ASSOC\n");
		return;
	}
	ie_len = unhex(a[1], ie, sizeof(ie));
	disassoc();
	sta_sm = wpa_auth_sta_init(auth, sta_addr, NULL);
	if (!sta_sm) {
		printf("REJECT 99\n");
		return;
	}
	/* What hostapd's check_wpa_ie() does with an association request. */
	res = wpa_validate_wpa_ie(auth, sta_sm, 2412, ie, ie_len, NULL, 0, NULL, 0, NULL, 0, NULL);
	if (res != WPA_IE_OK) {
		printf("REJECT %d\n", (int) res);
		wpa_auth_sta_deinit(sta_sm);
		sta_sm = NULL;
		return;
	}
	printf("OK\n");
	wpa_auth_sm_event(sta_sm, WPA_ASSOC);
	wpa_auth_sta_associated(auth, sta_sm);
}

static void rx(char *args)
{
	u8 frame[1024];
	size_t n = unhex(args, frame, sizeof(frame));

	if (sta_sm && n)
		wpa_receive(auth, sta_sm, frame, n);
}

int main(void)
{
	char line[4096];

	setvbuf(stdout, NULL, _IOLBF, 0);
	wpa_debug_level = getenv("HOSTAPD_AUTH_DEBUG") ? MSG_EXCESSIVE : MSG_ERROR;
	while (fgets(line, sizeof(line), stdin)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!os_strncmp(line, "CONF ", 5))
			conf(line + 5);
		else if (!os_strncmp(line, "ASSOC ", 6))
			assoc(line + 6);
		else if (!os_strncmp(line, "RX ", 3))
			rx(line + 3);
		else if (!os_strncmp(line, "TICK ", 5))
			now_us += (uint64_t) atoi(line + 5) * 1000;
		else if (!os_strcmp(line, "DISASSOC"))
			disassoc();
		run_timers();
		printf(".\n");
		fflush(stdout);
	}
	return 0;
}
