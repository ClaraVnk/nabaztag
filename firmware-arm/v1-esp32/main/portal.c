/*
 * portal.c -- the bridge's pages, and the answers that bring a phone to
 * them.
 *
 * They are Naboot's set-up pages (../../pages: page_a, page_u, page_done,
 * page_error) for a v1: the same style sheets, taken from those files at
 * build time (tools/mkstyle.py, naboot_style.h), the same sections in the
 * same order (Wi-Fi with the networks heard, then under "Advanced" the
 * server, the network, the proxy), the same words, in English or in French
 * as the browser asks (Accept-Language).
 *
 * Reading (the Wi-Fi's state, the adoption key's, the line's counters, the
 * PIC's log, which the rabbit never had a way to show) is open on both
 * sides. Changing anything (the network, the serial number, the bridge's
 * own firmware) is accepted only from the bridge's own access point,
 * 192.168.4.1: the house's network cannot re-flash the rabbit's Wi-Fi.
 *
 * The server and the proxy ask more, as on Naboot since its review of
 * 2026-12-20 (apply-mods.py, config_presence: "a wrong server is somebody
 * else's rabbit", and a proxy sees every request it carries): they change
 * only when the rabbit's head button asked for this access point (the
 * PIC's 'P'), not when the bridge opened it by itself for want of a
 * network. Whoever is merely near an open access point cannot aim the
 * rabbit elsewhere.
 *
 * The adoption key is told by its state alone. The key never leaves kx.c,
 * and its colours are shown by the rabbit's LEDs and by nothing else
 * (../REBORN.md, 2: this page travels in the clear and proves nothing).
 */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/param.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "lwip/sockets.h"
#include "bridge.h"
#include "kx.h"
#include "naboot_style.h"

#define AP_IP 0x0104A8C0u               /* 192.168.4.1, as the socket holds it */
#ifdef KX_PROOF
/* The proofs' build has no access point (QEMU has no Wi-Fi): a second
 * port stands for it, and a request is "from the access point" when it
 * came in there (../emulator/tools/v1-bridge-portal-proof.sh). The test
 * of the address below is the one thing of this file QEMU does not run. */
#define PROOF_AP_PORT 8080
#endif

/* What the sheets do not have: the log, the status lines, a field's note. */
#define STYLE_OURS \
  "pre{background:var(--in);border:1px solid var(--brd);border-radius:5px;padding:8px;overflow:auto;font:12px/1.4 ui-monospace,SFMono-Regular,monospace;max-height:22em}\n" \
  ".st{margin:0 0 10px;font-size:13px}.st b{font-weight:600}\n" \
  ".note{color:var(--mut);font-size:11px;margin:-4px 0 10px}\n" \
  ".cta[disabled]{opacity:.5}\n"

static char pic_log[4096];
static unsigned log_head, log_len;

void portal_log(uint8_t c)
{
  if(c != '\n' && (c < 0x20 || c > 0x7E)) return;
  pic_log[log_head] = (char)c;
  log_head = (log_head + 1) % sizeof(pic_log);
  if(log_len < sizeof(pic_log)) log_len++;
}

static bool from_ap(httpd_req_t *req)
{
  struct sockaddr_in6 a;
  socklen_t n = sizeof(a);
  if(getsockname(httpd_req_to_sockfd(req), (struct sockaddr *)&a, &n)) return false;
#ifdef KX_PROOF
  return ntohs(a.sin6_family == AF_INET ? ((struct sockaddr_in *)&a)->sin_port : a.sin6_port) == PROOF_AP_PORT;
#else
  if(a.sin6_family == AF_INET) return ((struct sockaddr_in *)&a)->sin_addr.s_addr == AP_IP;
  return a.sin6_addr.un.u32_addr[3] == AP_IP;       /* an IPv4 address in an IPv6 socket */
#endif
}

/* --- the two languages ------------------------------------------------ */

enum {
  T_SETUP_TITLE, T_INTRO, T_INTRO_HOUSE, T_SN, T_SCAN, T_PICK, T_TYPE, T_PASS, T_SHOW, T_ADVANCED,
  T_SERVER, T_SERVER_HOST, T_HTTPS, T_BUTTON_NOTE, T_BUTTON_OK, T_NETWORK, T_DHCP, T_ON, T_OFF, T_IP, T_MASK, T_GW, T_DNS,
  T_PROXY, T_PROXY_HTTP, T_ADDRESS, T_PORT, T_PROXY_NOTE, T_RABBIT, T_SERIAL, T_CONNECT,
  T_STATUS, T_WIFI, T_UP, T_JOINING, T_WAITING, T_KEY, T_KEY_NONE, T_KEY_PENDING, T_KEY_CONFIRMED, T_KEY_REFUSED,
  T_LIVE, T_LIVE_UP, T_LIVE_NO_HOST, T_LIVE_OWNER, T_LIVE_NOT_ASKED, T_LIVE_CONNECTING, T_LINE, T_LINE_FMT,
  T_HOUSE, T_HOUSE_HOW, T_LOG, T_FIRMWARE, T_UPGRADE, T_BY, T_OPEN, T_UNSUPPORTED,
  T_UP_TITLE, T_UP_H1, T_UP_INTRO, T_UP_IMAGE, T_UP_WARN, T_UP_SEND, T_BACK,
  T_DONE_TITLE, T_DONE_H1, T_DONE_TAG, T_DONE_1, T_DONE_2, T_UPDATED_H1, T_UPDATED_TAG, T_UPDATED_1, T_UPDATED_2,
  T_ERR_TITLE, T_ERR_H1, T_ERR_REFUSED, T_ERR_AP, T_ERR_BUTTON, T_ERR_ADDRESS, T_ERR_PROXY, T_ERR_FORM, T_ERR_IMAGE,
  T_COUNT
};

static const char *const text[T_COUNT][2] = {
  [T_SETUP_TITLE]   = { "Nabaztag setup", "Réglage du Nabaztag" },
  [T_INTRO]         = { "Setup mode — pair the rabbit with your network.", "Mode réglage — reliez le lapin à votre réseau." },
  [T_INTRO_HOUSE]   = { "The rabbit's Wi-Fi bridge.", "Le pont Wi-Fi du lapin." },
  [T_SN]            = { "MAC", "MAC" },
  [T_SCAN]          = { "From scan", "Réseaux trouvés" },
  [T_PICK]          = { "— pick a network —", "— choisir un réseau —" },
  [T_TYPE]          = { "or type the SSID", "ou saisir le nom du réseau (SSID)" },
  [T_PASS]          = { "Password (empty: unchanged)", "Mot de passe (vide : inchangé)" },
  [T_SHOW]          = { "show", "afficher" },
  [T_ADVANCED]      = { "Advanced — server, static IP, proxy, serial number", "Avancé — serveur, IP fixe, proxy, numéro de série" },
  [T_SERVER]        = { "Server", "Serveur" },
  [T_SERVER_HOST]   = { "Server host &mdash; e.g. <b>nabaztag.lan</b> (empty: the rabbit's own)",
                        "Hôte du serveur &mdash; p. ex. <b>nabaztag.lan</b> (vide : celui du lapin)" },
  [T_HTTPS]         = { "Encrypt the exchanges with the server (HTTPS)", "Chiffrer les échanges avec le serveur (HTTPS)" },
  [T_BUTTON_NOTE]   = { "The server and the proxy change only when the rabbit's head button opened this access point: "
                        "press it three times in a row.",
                        "Le serveur et le proxy ne changent que si le bouton de la tête du lapin a ouvert ce point d'accès : "
                        "appuyez dessus trois fois de suite." },
  [T_BUTTON_OK]     = { "The head button opened this access point: the server and the proxy can be changed.",
                        "Le bouton de la tête a ouvert ce point d'accès : le serveur et le proxy peuvent être changés." },
  [T_NETWORK]       = { "Network", "Réseau" },
  [T_DHCP]          = { "DHCP", "DHCP" },
  [T_ON]            = { "on", "activé" },
  [T_OFF]           = { "off", "désactivé" },
  [T_IP]            = { "IP", "IP" },
  [T_MASK]          = { "Mask", "Masque" },
  [T_GW]            = { "Gateway", "Passerelle" },
  [T_DNS]           = { "DNS", "DNS" },
  [T_PROXY]         = { "Proxy", "Proxy" },
  [T_PROXY_HTTP]    = { "HTTP proxy", "Proxy HTTP" },
  [T_ADDRESS]       = { "Address", "Adresse" },
  [T_PORT]          = { "Port", "Port" },
  [T_PROXY_NOTE]    = { "Never used for the Terrier: the adoption key and the session on it go straight there.",
                        "Jamais utilisé pour le Terrier : la clé d'adoption et sa session y vont directement." },
  [T_RABBIT]        = { "Rabbit", "Lapin" },
  /* Optional (Clara, 2026-12-22: nobody should have to type a MAC): a new
   * rabbit takes the bridge's own address; the label's number only keeps a
   * v1 already known to the Terrier under it (Lazare). */
  [T_SERIAL]        = { "The label's serial: only to keep a rabbit already adopted under it. Otherwise leave it empty.", "Le numéro de l'étiquette : seulement pour garder un lapin déjà adopté sous ce numéro. Sinon, laisse vide." },
  [T_CONNECT]       = { "Connect rabbit", "Connecter le lapin" },
  [T_STATUS]        = { "Status", "État" },
  [T_WIFI]          = { "Wi-Fi", "Wi-Fi" },
  [T_UP]            = { "connected", "connecté" },
  [T_JOINING]       = { "connecting", "connexion en cours" },
  [T_WAITING]       = { "waiting to be set up", "en attente de réglage" },
  [T_KEY]           = { "Adoption key", "Clé d'adoption" },
  [T_KEY_NONE]      = { "none", "aucune" },
  [T_KEY_PENDING]   = { "waiting: compare the rabbit's lights with its page on the server, and answer there",
                        "en attente : comparez les lumières du lapin avec sa page sur le serveur, et répondez-y" },
  [T_KEY_CONFIRMED] = { "confirmed", "confirmée" },
  [T_KEY_REFUSED]   = { "refused by the server", "refusée par le serveur" },
  [T_LIVE]          = { "Live with the Terrier", "Le Terrier en direct" },
  [T_LIVE_UP]       = { "live", "en direct" },
  [T_LIVE_NO_HOST]  = { "waiting for the rabbit's first contact", "en attente du premier contact du lapin" },
  [T_LIVE_OWNER]    = { "waiting to be accepted on the rabbit's page", "en attente d'accord sur la page du lapin" },
  [T_LIVE_NOT_ASKED] = { "not asked yet", "pas encore demandé" },
  [T_LIVE_CONNECTING] = { "connecting", "connexion en cours" },
  [T_LINE]          = { "Serial line", "Ligne série" },
  [T_LINE_FMT]      = { "%u frames, %u bad CRC, %u repeated, %u dropped", "%u trames, %u CRC faux, %u répétées, %u abandonnées" },
  [T_HOUSE]         = { "Settings", "Réglages" },
  [T_HOUSE_HOW]     = { "To change the network or to update the bridge: press the rabbit's head button three times in a "
                        "row, then join the network « Nabaztag-xxxx ».",
                        "Pour changer de réseau ou mettre le pont à jour : appuyez trois fois de suite sur le bouton de la "
                        "tête du lapin, puis rejoignez le réseau « Nabaztag-xxxx »." },
  [T_LOG]           = { "The rabbit's log", "Journal du lapin" },
  [T_FIRMWARE]      = { "bridge", "pont" },
  [T_UPGRADE]       = { "upgrade", "mise à jour" },
  [T_BY]            = { "by", "par" },
  [T_OPEN]          = { "open", "ouvert" },
  [T_UNSUPPORTED]   = { "not supported", "non pris en charge" },
  [T_UP_TITLE]      = { "Nabaztag bridge upgrade", "Mise à jour du pont Nabaztag" },
  [T_UP_H1]         = { "Firmware upgrade", "Mise à jour du pont" },
  [T_UP_INTRO]      = { "Upload a signed v1-bridge.signed file. Unsigned or tampered images will be rejected.",
                        "Envoyez un fichier v1-bridge.signed signé. Une image non signée ou modifiée sera refusée." },
  [T_UP_IMAGE]      = { "Image", "Image" },
  [T_UP_WARN]       = { "Do not power off the rabbit during the upload. The bridge restarts on the new image once accepted.",
                        "Ne débranchez pas le lapin pendant l'envoi. Le pont redémarre sur la nouvelle image une fois acceptée." },
  [T_UP_SEND]       = { "Upload and flash", "Envoyer et installer" },
  [T_BACK]          = { "back to setup", "retour au réglage" },
  [T_DONE_TITLE]    = { "Nabaztag connecting", "Nabaztag en connexion" },
  [T_DONE_H1]       = { "Settings saved", "Réglages enregistrés" },
  [T_DONE_TAG]      = { "connecting", "connexion" },
  [T_DONE_1]        = { "Your rabbit's bridge is restarting and bringing it online. The bottom light <strong>breathes</strong> "
                        "once the rabbit has reached its server.",
                        "Le pont de votre lapin redémarre et le met en ligne. La lumière du bas <strong>respire</strong> "
                        "quand le lapin a joint son serveur." },
  [T_DONE_2]        = { "You can close this tab and reconnect your laptop / phone to your usual Wi-Fi.",
                        "Vous pouvez fermer cet onglet et reconnecter votre ordinateur ou téléphone à votre Wi-Fi habituel." },
  [T_UPDATED_H1]    = { "Image accepted", "Image acceptée" },
  [T_UPDATED_TAG]   = { "restarting", "redémarrage" },
  [T_UPDATED_1]     = { "Both signatures are good. The bridge restarts on the new image, and returns to the old one by itself "
                        "if the new one does not hold thirty seconds.",
                        "Les deux signatures sont bonnes. Le pont redémarre sur la nouvelle image, et revient seul à l'ancienne "
                        "si la nouvelle ne tient pas trente secondes." },
  [T_UPDATED_2]     = { "The access point comes back with it if the rabbit still knows no network.",
                        "Le point d'accès revient avec lui si le lapin ne connaît encore aucun réseau." },
  [T_ERR_TITLE]     = { "Nabaztag setup error", "Erreur de réglage du Nabaztag" },
  [T_ERR_H1]        = { "Something went wrong", "Quelque chose n'a pas marché" },
  [T_ERR_REFUSED]   = { "The rabbit's bridge refused that request. Nothing was changed.",
                        "Le pont du lapin a refusé cette demande. Rien n'a été changé." },
  [T_ERR_AP]        = { "Settings are taken from the bridge's own network « Nabaztag-xxxx » only: press the rabbit's head "
                        "button three times in a row, then join that network.",
                        "Les réglages ne sont acceptés que depuis le réseau du pont « Nabaztag-xxxx » : appuyez trois fois "
                        "de suite sur le bouton de la tête du lapin, puis rejoignez ce réseau." },
  [T_ERR_BUTTON]    = { "<b>Changing the server or the proxy?</b> Press the rabbit's head button three times in a row, "
                        "then save again.",
                        "<b>Changer le serveur ou le proxy ?</b> Appuyez trois fois de suite sur le bouton de la tête du "
                        "lapin, puis enregistrez de nouveau." },
  [T_ERR_ADDRESS]   = { "With DHCP off, the IP and the mask must be addresses such as 192.0.2.10 and 255.255.255.0; the "
                        "gateway and the DNS too when given.",
                        "Sans DHCP, l'IP et le masque doivent être des adresses comme 192.0.2.10 et 255.255.255.0 ; la "
                        "passerelle et le DNS aussi s'ils sont donnés." },
  [T_ERR_PROXY]     = { "A proxy needs an address and a port between 1 and 65535.",
                        "Un proxy demande une adresse et un port entre 1 et 65535." },
  [T_ERR_FORM]      = { "A form field was malformed.", "Un champ du formulaire était mal formé." },
  [T_ERR_IMAGE]     = { "The image was not taken:", "L'image n'a pas été prise :" },
};

/* French when the browser's first language is: "fr", "fr-FR,fr;q=0.9"... */
static int lang_of(httpd_req_t *req)
{
  char v[16];
  if(httpd_req_get_hdr_value_str(req, "Accept-Language", v, sizeof(v)) == ESP_ERR_NOT_FOUND) return 0;
  return tolower((unsigned char)v[0]) == 'f' && tolower((unsigned char)v[1]) == 'r';
}

/* --- writing a page ---------------------------------------------------- */

static void put(httpd_req_t *req, const char *s) { if(s[0]) httpd_resp_sendstr_chunk(req, s); }

static void putf(httpd_req_t *req, const char *fmt, ...)
{
  char b[640];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  put(req, b);
}

/* Text of somebody else's (a network's name, the PIC's log, a setting):
 * never markup. */
static void esc(httpd_req_t *req, const char *s, size_t n)
{
  char b[256];
  size_t k = 0;
  for(; n && *s; s++, n--) {
    const char *e = *s == '<' ? "&lt;" : *s == '>' ? "&gt;" : *s == '&' ? "&amp;" : *s == '"' ? "&quot;" : *s == '\'' ? "&#39;" : NULL;
    if(k + 8 > sizeof(b)) { b[k] = 0; put(req, b); k = 0; }
    if(e) { strcpy(b + k, e); k += strlen(e); }
    else b[k++] = *s;
  }
  b[k] = 0;
  put(req, b);
}
#define html(req, s) esc(req, s, (size_t)-1)

static void head(httpd_req_t *req, int fr, const char *title, const char *style)
{
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  httpd_resp_set_hdr(req, "Vary", "Accept-Language");
  putf(req, "<!doctype html><html lang=%s><head>\n<meta charset=utf-8>\n"
       "<meta name=viewport content=\"width=device-width,initial-scale=1\">\n<title>%s</title>\n<style>\n", fr ? "fr" : "en", title);
  put(req, style);
  put(req, "</style></head><body>\n");
}

static void footer_by(httpd_req_t *req, int fr)
{
  putf(req, "<footer style=\"margin-top:20px;color:var(--mut);font-size:12px\">%s <a href=\"https://cyberloutre.fr\" "
       "style=\"color:var(--mut)\">Loutre</a></footer>\n</body></html>\n", text[T_BY][fr]);
}

/* Naboot's page_done: a save, or an image taken. */
static esp_err_t page_done(httpd_req_t *req, int updated)
{
  int fr = lang_of(req);
  head(req, fr, text[T_DONE_TITLE][fr], STYLE_DONE);
  putf(req, "<h1>%s</h1>\n<div class=card>\n<span class=tag>%s</span>\n<p>%s</p>\n<p>%s</p>\n</div>\n",
       text[updated ? T_UPDATED_H1 : T_DONE_H1][fr], text[updated ? T_UPDATED_TAG : T_DONE_TAG][fr],
       text[updated ? T_UPDATED_1 : T_DONE_1][fr], text[updated ? T_UPDATED_2 : T_DONE_2][fr]);
  footer_by(req, fr);
  return httpd_resp_sendstr_chunk(req, NULL);
}

/* Naboot's page_error, with why: one of ours (T_ERR_*), and ota.c's word
 * for an image. */
static esp_err_t page_error(httpd_req_t *req, const char *status, int why, const char *detail)
{
  int fr = lang_of(req);
  httpd_resp_set_status(req, status);
  head(req, fr, text[T_ERR_TITLE][fr], STYLE_ERROR);
  putf(req, "<h1>%s</h1>\n<div class=card>\n<p>%s</p>\n<p>%s", text[T_ERR_H1][fr], text[T_ERR_REFUSED][fr], text[why][fr]);
  if(detail) { put(req, " "); html(req, detail); }
  putf(req, "</p>\n<p><a href=/ class=btn>%s</a></p>\n</div>\n", text[T_BACK][fr]);
  footer_by(req, fr);
  return httpd_resp_sendstr_chunk(req, NULL);
}

static void field_text(httpd_req_t *req, const char *label, const char *name, const char *value, int max, const char *more)
{
  putf(req, "<label><small>%s</small><input name=%s type=text maxlength=%d %s value=\"", label, name, max, more);
  html(req, value);
  put(req, "\"></label>\n");
}

/* The state of things, open to both sides. */
static void status(httpd_req_t *req, int fr)
{
  static const int wifi[] = { T_UP, T_JOINING, T_WAITING };
  static const int key[] = { T_KEY_NONE, T_KEY_PENDING, T_KEY_CONFIRMED, T_KEY_REFUSED };
  static const int live[] = { T_LIVE_UP, T_LIVE_NO_HOST, T_LIVE_OWNER, T_LIVE_NOT_ASKED, T_LIVE_CONNECTING };
  char addr[16], line[96];
  int w = wifi_state(), k = kx_state(NULL);
  wifi_addr(addr);
  putf(req, "<fieldset><legend>%s</legend>\n<p class=st><b>%s</b> &middot; %s", text[T_STATUS][fr], text[T_WIFI][fr], text[wifi[w]][fr]);
  if(w == WIFI_UP) {
    if(wifi_rssi()) putf(req, ", %d dBm", wifi_rssi());
    if(addr[0]) putf(req, ", %s", addr);
    if(settings.ip[0]) putf(req, " (DHCP %s)", text[T_OFF][fr]);
  }
  putf(req, "</p>\n<p class=st id=key><b>%s</b> &middot; %s</p>\n", text[T_KEY][fr], text[key[k]][fr]);
#ifndef BENCH
  putf(req, "<p class=st><b>%s</b> &middot; %s</p>\n", text[T_LIVE][fr], text[live[push_stage()]][fr]);
#else
  (void)live;
#endif
  snprintf(line, sizeof(line), text[T_LINE_FMT][fr], pic_link.frames, pic_link.bad_crc, pic_link.repeats, pic_link.aborted);
  putf(req, "<p class=st><b>%s</b> &middot; %s</p>\n</fieldset>\n", text[T_LINE][fr], line);
}

static void log_and_footer(httpd_req_t *req, int fr, int ap)
{
  char b[128];
  unsigned i, k = 0, start = (log_head + sizeof(pic_log) - log_len) % sizeof(pic_log);
  putf(req, "<details%s><summary>%s</summary>\n<pre>", ap ? "" : " open", text[T_LOG][fr]);
  for(i = 0; i < log_len; i++) {
    b[k++] = pic_log[(start + i) % sizeof(pic_log)];
    if(k == sizeof(b) - 1 || i + 1 == log_len) { b[k] = 0; html(req, b); k = 0; }
  }
  put(req, "</pre></details>\n");
  putf(req, "<footer>%s " BRIDGE_VERSION, text[T_FIRMWARE][fr]);
  if(ap) putf(req, " &middot; <a href=/u>%s</a>", text[T_UPGRADE][fr]);
  putf(req, " &middot; %s <a href=\"https://cyberloutre.fr\">Loutre</a></footer>\n</body></html>\n", text[T_BY][fr]);
}

/* Naboot's page_a. */
static esp_err_t page(httpd_req_t *req)
{
  static const char *const sec[] = { NULL, "WEP", "WPA", "WPA2", "WPA2/WPA3", "WPA3", "802.1X" };
  static struct wifi_net nets[16];      /* one request at a time: the server's one task */
  int fr = lang_of(req), ap = from_ap(req), n, i;
  char port[8] = "";
  head(req, fr, text[T_SETUP_TITLE][fr], STYLE_SETUP STYLE_OURS);
  putf(req, "<h1>Nabaztag</h1><p>%s <small style=opacity:.7>%s %02x%02x%02x%02x%02x%02x</small></p>\n",
       text[ap ? T_INTRO : T_INTRO_HOUSE][fr], text[T_SN][fr],
       settings.sn[0], settings.sn[1], settings.sn[2], settings.sn[3], settings.sn[4], settings.sn[5]);
  if(!ap) {
    status(req, fr);
    putf(req, "<fieldset><legend>%s</legend>\n<p class=st>%s</p>\n</fieldset>\n", text[T_HOUSE][fr], text[T_HOUSE_HOW][fr]);
    log_and_footer(req, fr, 0);
    return httpd_resp_sendstr_chunk(req, NULL);
  }
  /* Wi-Fi: the networks heard, each with what protects it */
  putf(req, "<form method=POST action=/wifi>\n<fieldset><legend>Wi-Fi</legend>\n"
       "<label><small>%s</small><select name=w><option value='-'>%s</option>", text[T_SCAN][fr], text[T_PICK][fr]);
  n = wifi_scan(nets, 16);
  for(i = 0; i < n; i++) {
    int s = nets[i].sec;
    put(req, "<option value=\"");
    html(req, nets[i].ssid);
    put(req, "\">");
    html(req, nets[i].ssid);
    putf(req, " &middot; %s", s == SEC_OPEN ? text[T_OPEN][fr] : sec[s]);
    /* what the bridge does not join: WEP, WPA's TKIP, a login per person */
    if(s == SEC_WEP || s == SEC_WPA || s == SEC_OTHER) putf(req, " (%s)", text[T_UNSUPPORTED][fr]);
    putf(req, " &middot; %d dBm</option>", nets[i].rssi);
  }
  put(req, "</select></label>\n");
  field_text(req, text[T_TYPE][fr], "ssid", settings.ssid, 32, "autocapitalize=off autocorrect=off");
  putf(req, "<label><small>%s</small>\n<div class=x><input id=n name=pass type=password maxlength=64 autocomplete=off>\n"
       "<button type=button onclick=\"var e=document.getElementById('n');e.type=e.type=='text'?'password':'text'\">%s</button></div></label>\n"
       "</fieldset>\n<details%s><summary>%s</summary>\n", text[T_PASS][fr], text[T_SHOW][fr],
       strcmp(settings.server, DEFAULT_SERVER) || settings.ip[0] || settings.proxy[0] ? " open" : "", text[T_ADVANCED][fr]);
  /* the server */
  putf(req, "<fieldset><legend>%s</legend>\n", text[T_SERVER][fr]);
  field_text(req, text[T_SERVER_HOST][fr], "server", settings.server, 47, "placeholder=\"nabaztag.lan\" autocapitalize=off autocorrect=off");
  putf(req, "<div class=r style=margin-bottom:10px><label><input type=checkbox name=tls value=1%s>%s</label></div>\n"
       "<p class=note>%s</p>\n</fieldset>\n", settings.tls ? " checked" : "", text[T_HTTPS][fr],
       text[wifi_setup_by_button() ? T_BUTTON_OK : T_BUTTON_NOTE][fr]);
  /* the network */
  putf(req, "<fieldset><legend>%s</legend>\n<label><small>%s</small><select name=dhcp><option value=1%s>%s</option>"
       "<option value=0%s>%s</option></select></label>\n", text[T_NETWORK][fr], text[T_DHCP][fr],
       settings.ip[0] ? "" : " selected", text[T_ON][fr], settings.ip[0] ? " selected" : "", text[T_OFF][fr]);
  field_text(req, text[T_IP][fr], "ip", settings.ip, 15, "inputmode=decimal");
  field_text(req, text[T_MASK][fr], "mask", settings.mask, 15, "inputmode=decimal");
  field_text(req, text[T_GW][fr], "gw", settings.gw, 15, "inputmode=decimal");
  field_text(req, text[T_DNS][fr], "dns", settings.dns, 15, "inputmode=decimal");
  /* the proxy */
  putf(req, "</fieldset>\n<fieldset><legend>%s</legend>\n<label><small>%s</small><select name=px><option value=0%s>%s</option>"
       "<option value=1%s>%s</option></select></label>\n", text[T_PROXY][fr], text[T_PROXY_HTTP][fr],
       settings.proxy[0] ? "" : " selected", text[T_OFF][fr], settings.proxy[0] ? " selected" : "", text[T_ON][fr]);
  if(settings.proxy_port) snprintf(port, sizeof(port), "%u", settings.proxy_port);
  field_text(req, text[T_ADDRESS][fr], "pxip", settings.proxy, 47, "autocapitalize=off autocorrect=off");
  field_text(req, text[T_PORT][fr], "pxport", port, 5, "inputmode=numeric");
  putf(req, "<p class=note>%s</p>\n</fieldset>\n", text[T_PROXY_NOTE][fr]);
  /* the rabbit */
  putf(req, "<fieldset><legend>%s</legend>\n", text[T_RABBIT][fr]);
  field_text(req, text[T_SERIAL][fr], "sn", "", 17, "placeholder=\"0019db123456\" autocapitalize=off autocorrect=off");
  putf(req, "</fieldset></details>\n<button type=submit class=cta>%s</button>\n</form>\n<div style=height:14px></div>\n", text[T_CONNECT][fr]);
  status(req, fr);
  log_and_footer(req, fr, 1);
  return httpd_resp_sendstr_chunk(req, NULL);
}

/* Naboot's page_u: the bridge's own firmware. ota.c takes the image as the
 * request's body, so the file is sent by a script, and the answer (the
 * "done" or the "error" page) replaces this one. */
static esp_err_t page_upgrade(httpd_req_t *req)
{
  int fr = lang_of(req);
  if(!from_ap(req)) return page_error(req, "403 Forbidden", T_ERR_AP, NULL);
  head(req, fr, text[T_UP_TITLE][fr], STYLE_UPGRADE);
  putf(req, "<h1>%s</h1>\n<p>%s</p>\n<fieldset><legend>%s</legend>\n<div class=warn>%s</div>\n"
       "<input type=file id=f>\n<button type=button id=b class=cta>%s</button>\n</fieldset>\n",
       text[T_UP_H1][fr], text[T_UP_INTRO][fr], text[T_UP_IMAGE][fr], text[T_UP_WARN][fr], text[T_UP_SEND][fr]);
  put(req, "<script>b.onclick=function(){if(!f.files[0])return;b.disabled=true;"
      "fetch('/update',{method:'POST',body:f.files[0]}).then(function(r){return r.text()})"
      ".then(function(t){document.open();document.write(t);document.close()},function(){b.disabled=false})}</script>\n");
  putf(req, "<footer><a href=/>%s</a> &middot; %s <a href=\"https://cyberloutre.fr\">Loutre</a></footer>\n</body></html>\n",
       text[T_BACK][fr], text[T_BY][fr]);
  return httpd_resp_sendstr_chunk(req, NULL);
}

/* name=value out of a form's body, decoded into out. */
static bool field(const char *body, const char *name, char *out, size_t max)
{
  size_t nl = strlen(name), n = 0;
  const char *p = body;
  while(p && *p) {
    if(!strncmp(p, name, nl) && p[nl] == '=') {
      for(p += nl + 1; *p && *p != '&' && n + 1 < max; p++) {
        if(*p == '+') out[n++] = ' ';
        else if(*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
          char h[3] = { p[1], p[2], 0 };
          out[n++] = (char)strtol(h, NULL, 16); p += 2;
        } else out[n++] = *p;
      }
      out[n] = 0;
      return true;
    }
    p = strchr(p, '&');
    if(p) p++;
  }
  out[0] = 0;
  return false;
}

/* A host's name or address, as a URL would hold it: nothing that could
 * end a request line or an HTML attribute. */
static bool hostish(const char *s)
{
  for(; *s; s++) if(!isalnum((unsigned char)*s) && *s != '.' && *s != '-') return false;
  return true;
}

static void restart_soon(void *arg) { (void)arg; vTaskDelay(pdMS_TO_TICKS(1500)); esp_restart(); }

/* The save. Everything is read and checked first, into a copy: a refused
 * form changes nothing at all. */
static esp_err_t post_wifi(httpd_req_t *req)
{
  static char body[1024];
  struct settings s = settings;
  char v[80];
  int n, got = 0;
  if(!from_ap(req)) return page_error(req, "403 Forbidden", T_ERR_AP, NULL);
  if(req->content_len >= sizeof(body)) return page_error(req, "400 Bad Request", T_ERR_FORM, NULL);
  while(got < (int)req->content_len) {
    n = httpd_req_recv(req, body + got, req->content_len - (size_t)got);
    if(n <= 0) return ESP_FAIL;
    got += n;
  }
  body[got] = 0;
  /* the network: picked in the list, else typed */
  if(field(body, "w", v, sizeof(s.ssid)) && strcmp(v, "-") && v[0]) strlcpy(s.ssid, v, sizeof(s.ssid));
  else if(field(body, "ssid", v, sizeof(s.ssid))) strlcpy(s.ssid, v, sizeof(s.ssid));
  if(field(body, "pass", v, sizeof(s.pass)) && v[0]) strlcpy(s.pass, v, sizeof(s.pass));
  /* As on the label, or as anyone writes a MAC: the separators are left
   * out (Lazare, 2026-12-22: a MAC typed with its colons was refused). */
  if(field(body, "sn", v, 24) && v[0]) {
    int k = 0;
    for(int i = 0; v[i]; i++) if(v[i] != ':' && v[i] != '-' && v[i] != '.' && v[i] != ' ') v[k++] = v[i];
    v[k] = 0;
    if(strlen(v) != 12) return page_error(req, "400 Bad Request", T_ERR_FORM, NULL);
    for(int i = 0; i < 12; i++) if(!isxdigit((unsigned char)v[i])) return page_error(req, "400 Bad Request", T_ERR_FORM, NULL);
    for(int i = 0; i < 6; i++) { char h[3] = { v[2 * i], v[2 * i + 1], 0 }; s.sn[i] = (uint8_t)strtol(h, NULL, 16); }
  }
  s.tls = field(body, "tls", v, sizeof(v));
  /* the server */
  if(field(body, "server", v, sizeof(s.server))) {
    if(v[0] && !hostish(v)) return page_error(req, "400 Bad Request", T_ERR_FORM, NULL);
    strlcpy(s.server, v[0] ? v : DEFAULT_SERVER, sizeof(s.server));     /* emptied: the default, no button */
  }
  /* the address: DHCP, or all of a fixed one */
  if(field(body, "dhcp", v, sizeof(v))) {
    if(v[0] != '0') s.ip[0] = s.mask[0] = s.gw[0] = s.dns[0] = 0;
    else {
      field(body, "ip", s.ip, sizeof(s.ip)); field(body, "mask", s.mask, sizeof(s.mask));
      field(body, "gw", s.gw, sizeof(s.gw)); field(body, "dns", s.dns, sizeof(s.dns));
      if(!settings_ip(s.ip) || !settings_ip(s.mask) || (s.gw[0] && !settings_ip(s.gw)) || (s.dns[0] && !settings_ip(s.dns)))
        return page_error(req, "400 Bad Request", T_ERR_ADDRESS, NULL);
    }
  }
  /* the proxy */
  if(field(body, "px", v, sizeof(v))) {
    if(v[0] != '1') { s.proxy[0] = 0; s.proxy_port = 0; }
    else {
      long port;
      field(body, "pxip", s.proxy, sizeof(s.proxy));
      field(body, "pxport", v, 8);
      port = strtol(v, NULL, 10);
      if(!s.proxy[0] || !hostish(s.proxy) || port < 1 || port > 65535) return page_error(req, "400 Bad Request", T_ERR_PROXY, NULL);
      s.proxy_port = (uint16_t)port;
    }
  }
  /* A new server, or a proxy that is on and not the one already there: the
   * head button must have opened this access point. Switching a proxy off
   * asks nothing. */
  if((strcmp(s.server, settings.server) || (s.proxy[0] && (strcmp(s.proxy, settings.proxy) || s.proxy_port != settings.proxy_port)))
     && !wifi_setup_by_button())
    return page_error(req, "403 Forbidden", T_ERR_BUTTON, NULL);
  settings = s;
  settings_save();
  xTaskCreate(restart_soon, "restart", 2048, NULL, 5, NULL);
  return page_done(req, 0);
}

/* The bridge's own firmware, as the raw image in the request's body, into
 * the slot that is not running (ota.c, which checks its signature); the
 * bootloader comes back to this one if the new one does not hold 30 s
 * (main.c). */
static int req_read(void *ctx, char *buf, size_t n)
{
  int r = httpd_req_recv((httpd_req_t *)ctx, buf, n);
  return r == HTTPD_SOCK_ERR_TIMEOUT ? 0 : r;
}

static esp_err_t post_update(httpd_req_t *req)
{
  const char *why;
  if(!from_ap(req)) return page_error(req, "403 Forbidden", T_ERR_AP, NULL);
  why = ota_take(req_read, req, (int)req->content_len);
  if(why) return page_error(req, "400 Bad Request", T_ERR_IMAGE, why);
  xTaskCreate(restart_soon, "restart", 2048, NULL, 5, NULL);
  return page_done(req, 1);
}

/* Anything else a phone asks for when it joins (its "is this the internet"
 * pages): sent to the page, which is what opens the set-up sheet. */
static esp_err_t elsewhere(httpd_req_t *req, httpd_err_code_t err)
{
  (void)err;
  httpd_resp_set_status(req, "302 Found");
  httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
  return httpd_resp_send(req, NULL, 0);
}

/* Every name is the bridge, for whoever asks the access point's DNS. */
static void dns_task(void *arg)
{
  uint8_t q[512];
  struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = htonl(INADDR_ANY) };
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  (void)arg;
  if(s < 0 || bind(s, (struct sockaddr *)&a, sizeof(a))) { vTaskDelete(NULL); return; }
  for(;;) {
    struct sockaddr_in from;
    socklen_t fl = sizeof(from);
    static const uint8_t answer[16] = { 0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 192, 168, 4, 1 };
    int n = recvfrom(s, q, sizeof(q) - sizeof(answer), 0, (struct sockaddr *)&from, &fl), i = 12;
    if(n < 17 || (q[2] & 0x80) || q[5] != 1) continue;          /* a query, one question */
    while(i < n && q[i]) i += q[i] + 1;
    i += 5;                                                     /* the name's end, type, class */
    if(i > n) continue;
    q[2] = 0x81; q[3] = 0x80; q[6] = 0; q[7] = 1; q[8] = q[9] = q[10] = q[11] = 0;
    memcpy(q + i, answer, sizeof(answer));
    sendto(s, q, (size_t)i + sizeof(answer), 0, (struct sockaddr *)&from, fl);
  }
}

static void serve(uint16_t port, uint16_t ctrl)
{
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  httpd_handle_t srv;
  static const httpd_uri_t get = { .uri = "/", .method = HTTP_GET, .handler = page };
  static const httpd_uri_t up = { .uri = "/u", .method = HTTP_GET, .handler = page_upgrade };
  static const httpd_uri_t wifi = { .uri = "/wifi", .method = HTTP_POST, .handler = post_wifi };
  static const httpd_uri_t update = { .uri = "/update", .method = HTTP_POST, .handler = post_update };
  cfg.stack_size = 8192;
  cfg.lru_purge_enable = true;
  cfg.server_port = port;
  cfg.ctrl_port = ctrl;
  if(httpd_start(&srv, &cfg) != ESP_OK) return;
  httpd_register_uri_handler(srv, &get);
  httpd_register_uri_handler(srv, &up);
  httpd_register_uri_handler(srv, &wifi);
  httpd_register_uri_handler(srv, &update);
  httpd_register_err_handler(srv, HTTPD_404_NOT_FOUND, elsewhere);
}

void portal_start(void)
{
  serve(80, 32768);
#ifdef KX_PROOF
  serve(PROOF_AP_PORT, 32769);          /* the access point's side, in QEMU */
#endif
  xTaskCreate(dns_task, "dns", 3072, NULL, 4, NULL);
}
