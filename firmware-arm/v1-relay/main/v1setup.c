/* A Nabaztag v1 set up on its own page, by the relay (v1setup.h). */
#include "v1setup.h"

#include <stdio.h>
#include <string.h>

/* Violet's page is 2 KB on a 1.4b and 4 KB on a 2.0b. */
static char s_page[6144];

static void copy_until(char *out, size_t max, const char *from, char end)
{
    size_t n = 0;
    while (*from && *from != end && *from != '<' && n + 1 < max)
        out[n++] = *from++;
    out[n] = 0;
}

/* Is the choice named `name` on: "name=f checked" on a 1.4b, the option
 * of value 1 selected in "<select name=f" on a 2.0b. */
static bool choice(const char *body, char name, bool selects)
{
    char k[24];
    if (!selects) {
        snprintf(k, sizeof k, "name=%c checked", name);
        return strstr(body, k) != NULL;
    }
    snprintf(k, sizeof k, "<select name=%c", name);
    const char *s = strstr(body, k), *e = s ? strstr(s, "</select>") : NULL;
    const char *on = s ? strstr(s, "value=1 selected") : NULL;
    return on && e && on < e;
}

bool v1setup_page(const char *http, const uint8_t mac[6], v1setup_page_t *pg)
{
    static const char title[] = "<title>Nabaztag Manual Configuration</title>";
    static const char h2[] = "<H2>Nabaztag Manual Configuration ";
    char serial[13];
    memset(pg, 0, sizeof *pg);
    if (strncmp(http, "HTTP/1.", 7) || strncmp(http + 8, " 200", 4))
        return false;
    const char *body = strstr(http, "\r\n\r\n");
    if (!body || !strstr(body, title) || !strstr(body, "action=\"b.htm\""))
        return false;
    snprintf(serial, sizeof serial, "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    if (!strstr(body, serial))
        return false;                               /* another rabbit's page */
    const char *v = strstr(body, h2), *k = strstr(body, "name=k value=\"");
    const char *srv = strstr(body, "Server name : </td><td>");
    if (srv)
        srv += 23;
    else if ((srv = strstr(body, "Plateforme Violet : </td><td>")) != NULL)
        srv += 29;
    if (!v || !k || !srv)
        return false;
    copy_until(pg->fw, sizeof pg->fw, v + sizeof h2 - 1, '<');
    copy_until(pg->ssid, sizeof pg->ssid, k + 14, '"');
    copy_until(pg->server, sizeof pg->server, srv, '<');
    pg->selects = strstr(body, "<select name=f") != NULL;
    pg->dhcp = choice(body, 'f', pg->selects);
    pg->wep = choice(body, 'm', pg->selects);
    return true;
}

static size_t urlencode(char *out, size_t max, const char *in)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t n = 0;
    for (; *in && n + 4 < max; in++) {
        unsigned char c = (unsigned char)*in;
        if ((c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || c == '-' || c == '.' || c == '_') {
            out[n++] = (char)c;
        } else {
            out[n++] = '%';
            out[n++] = hex[c >> 4];
            out[n++] = hex[c & 15];
        }
    }
    out[n] = 0;
    return n;
}

const char *v1setup_end_name(v1setup_end_t e)
{
    static const char *const n[] = {
        "done", "no rabbit in setup mode found", "the rabbit's page did not come",
        "not a Nabaztag's page: nothing written", "the rabbit did not keep the settings",
        "the rabbit did not start", "stopped",
    };
    return n[e];
}

/* GET path up to three times; true once the answer holds `want`. */
static bool get(ibss_t *s, const char *path, const char *want, const char *what)
{
    for (int i = 0; i < 3; i++) {
        size_t got;
        ibss_http_t h = ibss_http_get(s, path, s_page, sizeof s_page, &got);
        if (h == IBSS_HTTP_STOPPED)
            return false;
        if (got && strstr(s_page, want))
            return true;
        ibss_note(s, "%s: try %d, %s, no \"%s\" in %u bytes", what, i + 1, ibss_http_name(h), want, (unsigned)got);
    }
    return false;
}

/* The rabbit's page, asked up to three times: 1 read, 0 nothing came,
 * -1 something came that is not Violet's page for this rabbit. */
static int read_page(ibss_t *s, v1setup_page_t *pg)
{
    int came = 0;
    for (int i = 0; i < 3; i++) {
        size_t got;
        ibss_http_t h = ibss_http_get(s, "/", s_page, sizeof s_page, &got);
        if (h == IBSS_HTTP_STOPPED)
            break;
        if (got && v1setup_page(s_page, s->peer, pg))
            return 1;
        if (got)
            came = -1;
    }
    return came;
}

v1setup_end_t v1setup_run(const ibss_port_t *p, const uint8_t me[6],
                          const v1setup_ask_t *ask, v1setup_report_t *r)
{
    static ibss_t s;
    char path[300], cell[100], host[200], server[80];
    v1setup_page_t pg;
    v1setup_end_t end;

    memset(r, 0, sizeof *r);
    ibss_init(&s, p, me);
    ibss_note(&s, "start: looking for a rabbit in setup mode (belly blinking blue), %lu s",
              (unsigned long)(ask->find_ms / 1000));
    if (!ibss_find(&s, ask->find_ms)) {
        end = p->stopped && p->stopped(p->ctx) ? V1SETUP_STOPPED : V1SETUP_NO_CELL;
        goto out;
    }
    memcpy(r->rabbit, s.peer, 6);
    snprintf(r->rabbit_cell, sizeof r->rabbit_cell, "%s", s.ssid);
    r->channel = s.channel;
    r->rssi = s.rssi;
    ibss_hello(&s);

    /* 1. Read. Until this page has said whose it is, nothing is written.
     * The rabbit does not send a lost segment again: a page cut short is
     * asked again before it is called someone else's. */
    int page = read_page(&s, &pg);
    if (page <= 0) {
        if (page < 0)
            ibss_note(&s, "page: an answer that is not Violet's page for this rabbit: nothing written");
        end = page < 0 ? V1SETUP_NOT_A_RABBIT : V1SETUP_NO_PAGE;
        goto out;
    }
    r->before = pg;
    ibss_note(&s, "page: Nabaztag %s; server %s, network \"%s\"%s%s", pg.fw, pg.server, pg.ssid,
              pg.dhcp ? ", DHCP" : ", fixed addresses", pg.wep ? ", WEP" : "");

    /* 2. Write, without starting: the server (not a field of the form),
     * then the form, the relay's cell open with DHCP. */
    urlencode(cell, sizeof cell, ask->cell);
    urlencode(host, sizeof host, ask->host);
    snprintf(server, sizeof server, "%s:%u", ask->host, ask->port);
    r->wrote = true;
    snprintf(path, sizeof path, "/b.htm?a=%s&b=%u", host, ask->port);
    if (!get(&s, path, "Done", "server")) {
        end = V1SETUP_NOT_TAKEN;
        goto out;
    }
    const char *form = pg.selects ? "l=0&f=1&m=2&c=2" : "l=0&f=on";
    snprintf(path, sizeof path, "/b.htm?r=1&k=%s&%s&y=Update", cell, form);
    if (!get(&s, path, "Done", "network")) {
        end = V1SETUP_NOT_TAKEN;
        goto out;
    }

    /* 3. Read back: it starts only on what it shows. */
    if (read_page(&s, &pg) <= 0) {
        end = V1SETUP_NOT_TAKEN;
        goto out;
    }
    if (strcmp(pg.server, server) || strcmp(pg.ssid, ask->cell) || !pg.dhcp || pg.wep) {
        ibss_note(&s, "read back: server %s, network \"%s\"%s%s: not what was written", pg.server, pg.ssid,
                  pg.dhcp ? ", DHCP" : ", fixed addresses", pg.wep ? ", WEP" : "");
        end = V1SETUP_NOT_TAKEN;
        goto out;
    }
    ibss_note(&s, "read back: server %s, network \"%s\", open, DHCP: as written", pg.server, pg.ssid);

    /* 4. The same form with "Update and start": the rabbit restarts on it. */
    snprintf(path, sizeof path, "/b.htm?r=1&k=%s&%s&z=Update+and+start", cell, form);
    bool said = get(&s, path, "Starting", "start");
    uint32_t t = p->now_ms(p->ctx);
    bool gone = false;
    while (!gone && p->now_ms(p->ctx) - t < 8000)
        gone = !ibss_alive(&s, 1000);
    if (gone)
        ibss_note(&s, "start: the setup cell is gone after %lu ms: the rabbit restarted%s",
                  (unsigned long)(p->now_ms(p->ctx) - t), said ? "" : " (its answer was lost)");
    else
        ibss_note(&s, "start: the setup cell is still there 8 s later");
    end = said || gone ? V1SETUP_DONE : V1SETUP_NO_START;
out:
    if (end != V1SETUP_DONE && p->stopped && p->stopped(p->ctx))
        end = V1SETUP_STOPPED;
    r->end = end;
    r->ms = p->now_ms(p->ctx) - s.t0;
    r->tx_frames = s.tx_frames; r->tx_refused = s.tx_refused; r->rx_frames = s.rx_frames;
    r->rx_retries = s.rx_retries; r->rx_dups = s.rx_dups; r->rx_bad_sum = s.rx_bad_sum;
    r->tcp_resent = s.tcp_resent;
    ibss_note(&s, "end: %s. %lu frames sent (%lu refused by the radio), %lu received (%lu repeats, %lu twice, "
              "%lu bad sums), %lu TCP resends", v1setup_end_name(end), (unsigned long)s.tx_frames,
              (unsigned long)s.tx_refused, (unsigned long)s.rx_frames, (unsigned long)s.rx_retries,
              (unsigned long)s.rx_dups, (unsigned long)s.rx_bad_sum, (unsigned long)s.tcp_resent);
    return end;
}
