/* The relay's page (page.h). */
#include "page.h"

#include <stdio.h>

/* ../../pages/page_a.html's sheet, with a light set of the same tokens. */
static const char HEAD[] =
    "<meta charset=utf-8><meta name=viewport content=\"width=device-width,initial-scale=1\">"
    "<style>"
    ":root{color-scheme:dark light;--bg:#0e0e12;--fg:#eaeaef;--mut:#85858f;--acc:#b86bff;--card:#181820;--brd:#2a2a35;--in:#08080b;--err:#ff6b6b;--ok:#5fd38d}"
    "@media(prefers-color-scheme:light){:root{--bg:#f6f5f9;--fg:#1b1b22;--mut:#6b6b76;--acc:#8a3fd6;--card:#fff;--brd:#dcdbe4;--in:#fff;--err:#c62828;--ok:#1f8a4c}}"
    "*{box-sizing:border-box}"
    "body{margin:0;padding:24px 16px;background:var(--bg);color:var(--fg);font:14px/1.5 -apple-system,BlinkMacSystemFont,system-ui,sans-serif;max-width:560px;margin-inline:auto}"
    "h1{font-size:22px;margin:0 0 2px;font-weight:600;letter-spacing:.4px}"
    "h1+p{margin:0 0 20px;color:var(--mut);font-size:13px}"
    "fieldset{border:1px solid var(--brd);border-radius:8px;padding:14px 14px 4px;margin:0 0 10px;background:var(--card);min-width:0}"
    "legend{font-size:11px;color:var(--mut);text-transform:uppercase;letter-spacing:.6px;padding:0 6px}"
    "label{display:block;margin:0 0 10px}"
    "label small{display:block;color:var(--mut);font-size:11px;margin:0 0 3px}"
    "input,select{width:100%;padding:7px 9px;background:var(--in);border:1px solid var(--brd);border-radius:5px;color:var(--fg);font:13px/1.4 ui-monospace,SFMono-Regular,monospace}"
    "input:focus,select:focus{outline:none;border-color:var(--acc)}"
    ".x{display:flex;gap:6px}"
    ".x button{flex:0 0 auto;background:transparent;border:1px solid var(--brd);color:var(--mut);padding:7px 10px;border-radius:5px;cursor:pointer;font-size:12px}"
    ".cta{width:100%;padding:11px;background:var(--acc);color:#fff;border:0;border-radius:6px;font-size:14px;font-weight:600;cursor:pointer;margin:6px 0 10px}"
    "details{margin:14px 0}"
    "summary{cursor:pointer;color:var(--mut);font-size:13px;padding:6px 0}"
    "footer{text-align:center;margin-top:24px;color:var(--mut);font-size:12px}"
    "footer a{color:var(--mut)}"
    "dl{display:grid;grid-template-columns:auto 1fr;gap:4px 14px;margin:0 0 10px}"
    "dt{color:var(--mut);font-size:12px}dd{margin:0;overflow-wrap:anywhere}"
    ".ok{color:var(--ok)}.e{color:var(--err)}"
    "ol{margin:0 0 10px;padding-left:20px}li{margin:0 0 4px}"
    "fieldset p{margin:0 0 10px}"
    "pre{margin:0 0 10px;padding:8px;background:var(--in);border:1px solid var(--brd);border-radius:5px;font:11px/1.45 ui-monospace,SFMono-Regular,monospace;white-space:pre-wrap;overflow-wrap:anywhere;max-height:260px;overflow:auto}"
    "pre:empty{display:none}"
    ".c{padding-top:48px;text-align:center;line-height:1.6;max-width:520px}.c h1{margin-bottom:16px}"
    ".card{background:var(--card);border:1px solid var(--brd);border-radius:8px;padding:24px;text-align:left}"
    ".card p{margin:0 0 12px}.card p:last-child{margin:0}"
    ".tag{display:inline-block;background:var(--acc);color:#fff;padding:3px 10px;border-radius:99px;font-size:11px;font-weight:600;text-transform:uppercase;letter-spacing:.7px;margin-bottom:14px}"
    "a.btn{display:inline-block;background:var(--acc);color:#fff;padding:9px 16px;border-radius:6px;text-decoration:none;font-size:13px;font-weight:600;margin-top:6px}"
    "</style>";

static void esc(page_out_t out, void *ctx, const char *v)
{
    char c[2] = { 0, 0 };
    for (; v && *v; v++) {
        if (*v == '<') out(ctx, "&lt;");
        else if (*v == '>') out(ctx, "&gt;");
        else if (*v == '&') out(ctx, "&amp;");
        else if (*v == '"') out(ctx, "&quot;");
        else { c[0] = *v; out(ctx, c); }
    }
}

#define T(fr_, en_) (fr ? (fr_) : (en_))

/* The set-up's state in a sentence; ends as v1setup_end_t numbers them. */
static const char *rabbit_says(bool fr, const page_view_t *v, bool *good)
{
    *good = false;
    if (v->run == 1)
        return T("Réglage en cours : le relais cherche le lapin, puis lui écrit son réseau. Deux minutes au plus.",
                 "Setting up: the relay looks for the rabbit, then writes it its network. Two minutes at most.");
    if (v->run != 2)
        return "";
    switch (v->end) {
    case 0:
        *good = true;
        return T("Réglé. Le lapin redémarre et rejoint le relais.",
                 "Set. The rabbit restarts and joins the relay.");
    case 1:
        return T("Aucun lapin en mode réglage trouvé. Son ventre doit clignoter en bleu : débranchez-le, rebranchez-le "
                 "en tenant la tête appuyée, posez le relais à côté, et recommencez.",
                 "No rabbit in setup mode found. Its belly must blink blue: unplug it, plug it back in with its head "
                 "held down, put the relay beside it, and try again.");
    case 2:
        return T("Le lapin a été trouvé mais n'a pas répondu. Rapprochez le relais du lapin et recommencez.",
                 "The rabbit was found but did not answer. Bring the relay closer to it and try again.");
    case 3:
        return T("Ce qui a répondu n'est pas un Nabaztag : rien ne lui a été écrit.",
                 "What answered is not a Nabaztag: nothing was written to it.");
    case 4:
        return T("Le lapin n'a pas gardé les réglages. Recommencez.",
                 "The rabbit did not keep the settings. Try again.");
    case 5:
        return T("Réglages enregistrés, mais le lapin n'a pas redémarré : débranchez-le et rebranchez-le, sans tenir la tête.",
                 "Settings saved, but the rabbit did not restart: unplug it and plug it back in, head not held.");
    default:
        return T("Réglage arrêté.", "Set-up stopped.");
    }
}

void page_main(page_out_t out, void *ctx, bool fr, const page_view_t *v)
{
    char b[160];
    bool good;
    const char *says = rabbit_says(fr, v, &good);

    out(ctx, fr ? "<!doctype html><html lang=fr><head>" : "<!doctype html><html lang=en><head>");
    out(ctx, HEAD);
    out(ctx, T("<title>Relais Nabaztag</title></head><body><h1>Nabaztag</h1><p>Relais Wi-Fi du Nabaztag",
               "<title>Nabaztag relay</title></head><body><h1>Nabaztag</h1><p>Wi-Fi relay of the Nabaztag"));
    out(ctx, v->cell_wpa2 ? ":tag (v2) " : " v1 ");
    out(ctx, "<small style=opacity:.7>");
    esc(out, ctx, v->cell);
    out(ctx, "</small></p>");

    /* where things stand */
    out(ctx, T("<fieldset><legend>État</legend><dl><dt>Maison</dt><dd>", "<fieldset><legend>Status</legend><dl><dt>House</dt><dd>"));
    if (!v->ssid[0]) {
        out(ctx, T("<span class=e>pas encore réglée</span>", "<span class=e>not set yet</span>"));
    } else {
        esc(out, ctx, v->ssid);
        out(ctx, v->house_up ? T(" · <span class=ok>connecté</span>", " · <span class=ok>joined</span>")
                             : T(" · <span class=e>pas joint</span>", " · <span class=e>not joined</span>"));
    }
    out(ctx, T("</dd><dt>Serveur</dt><dd>", "</dd><dt>Server</dt><dd>"));
    esc(out, ctx, v->host);
    if (v->house_up)
        out(ctx, v->addrs ? T(" · <span class=ok>trouvé</span>", " · <span class=ok>found</span>")
                          : T(" · <span class=e>pas trouvé</span>", " · <span class=e>not found</span>"));
    out(ctx, T("</dd><dt>Réseau du lapin</dt><dd>", "</dd><dt>Rabbit's network</dt><dd>"));
    esc(out, ctx, v->cell);
    out(ctx, v->cell_wpa2 ? T(" · WPA2, pour un Nabaztag:tag (v2)", " · WPA2, for a Nabaztag:tag (v2)")
                          : T(" · ouvert, pour un Nabaztag v1", " · open, for a Nabaztag v1"));
    out(ctx, T("</dd><dt>Lapin</dt><dd>", "</dd><dt>Rabbit</dt><dd>"));
    if (!v->bound) {
        out(ctx, T("pas encore venu", "not come yet"));
    } else {
        snprintf(b, sizeof b, "…%02x%02x · ", v->rabbit[4], v->rabbit[5]);
        out(ctx, b);
        out(ctx, v->here ? T("<span class=ok>présent</span>", "<span class=ok>here</span>") : T("absent", "away"));
    }
    out(ctx, "</dd></dl></fieldset>");

    /* the house's network */
    out(ctx, "<form method=post action=/wifi><fieldset><legend>");
    out(ctx, T("Réseau de la maison</legend><label><small>Nom du réseau Wi-Fi (2,4 GHz)</small><input name=ssid maxlength=32 value=\"",
               "House network</legend><label><small>Wi-Fi network name (2.4 GHz)</small><input name=ssid maxlength=32 value=\""));
    esc(out, ctx, v->ssid);
    out(ctx, T("\"></label><label><small>Mot de passe (vide : inchangé)</small>",
               "\"></label><label><small>Password (empty: unchanged)</small>"));
    out(ctx, "<div class=x><input id=n name=pass type=password maxlength=64>"
             "<button type=button onclick=\"var e=document.getElementById('n');e.type=e.type=='text'?'password':'text'\">");
    out(ctx, T("voir</button></div></label></fieldset><details><summary>Avancé : serveur, puissance d'émission</summary>"
               "<fieldset><legend>Avancé</legend><label><small>Serveur (vide : inchangé)</small><input name=host maxlength=63 placeholder=\"",
               "show</button></div></label></fieldset><details><summary>Advanced: server, transmit power</summary>"
               "<fieldset><legend>Advanced</legend><label><small>Server (empty: unchanged)</small><input name=host maxlength=63 placeholder=\""));
    esc(out, ctx, v->host);
    snprintf(b, sizeof b, "\"></label><label><small>%s</small><input name=tx type=number min=2 max=20 value=%d></label>"
             "</fieldset></details>", T("Puissance d'émission, 2 à 20 dBm", "Transmit power, 2 to 20 dBm"), v->tx_dbm);
    out(ctx, b);
    /* The option (2026-12-23): a WPA2 cell for a Nabaztag:tag (v2) that the
     * house's mesh drops. Said where it is chosen: a v1 cannot join it. */
    out(ctx, v->cell_wpa2 ? "<details open>" : "<details>");
    out(ctx, T("<summary>Option : un Nabaztag:tag (v2) derrière le relais</summary>"
               "<fieldset><legend>Réseau du lapin</legend>"
               "<p>D'origine, le réseau du relais est ouvert : c'est tout ce qu'un Nabaztag v1 sait rejoindre. "
               "En WPA2, il sert à un <b>Nabaztag:tag (v2)</b> que le Wi-Fi de la maison décroche (mesh). "
               "<b>Un v1 ne peut pas rejoindre un réseau WPA2.</b> Changer ce réglage fait oublier le lapin lié.</p>"
               "<label><small>Sécurité du réseau du lapin</small><select name=cell>",
               "<summary>Option: a Nabaztag:tag (v2) behind the relay</summary>"
               "<fieldset><legend>Rabbit's network</legend>"
               "<p>As shipped, the relay's network is open: all a Nabaztag v1 can join. "
               "On WPA2 it serves a <b>Nabaztag:tag (v2)</b> that the house's Wi-Fi drops (mesh). "
               "<b>A v1 cannot join a WPA2 network.</b> Changing this forgets the rabbit bound.</p>"
               "<label><small>Security of the rabbit's network</small><select name=cell>"));
    out(ctx, v->cell_wpa2 ? "<option value=open>" : "<option value=open selected>");
    out(ctx, T("Ouvert, pour un Nabaztag v1 (d'origine)", "Open, for a Nabaztag v1 (as shipped)"));
    out(ctx, v->cell_wpa2 ? "<option value=wpa2 selected>" : "<option value=wpa2>");
    out(ctx, T("WPA2, pour un Nabaztag:tag (v2) seulement</select></label>"
               "<label><small>Clé WPA2, 8 à 63 caractères sans espace (vide : inchangée)</small>",
               "WPA2, for a Nabaztag:tag (v2) only</select></label>"
               "<label><small>WPA2 key, 8 to 63 characters, no space (empty: unchanged)</small>"));
    out(ctx, "<div class=x><input id=k name=cellkey type=password maxlength=63 autocomplete=off>"
             "<button type=button onclick=\"var e=document.getElementById('k');e.type=e.type=='text'?'password':'text'\">");
    out(ctx, T("voir</button></div></label></fieldset></details>", "show</button></div></label></fieldset></details>"));
    out(ctx, T("<button class=cta>Enregistrer</button></form>", "<button class=cta>Save</button></form>"));

    if (v->cell_wpa2) {
        /* A v2 is set up on its own page, from a phone: the relay has
         * nothing to write in it, and its v1 set-up would find no v1. */
        out(ctx, T("<fieldset><legend>Le lapin</legend><p>Un Nabaztag:tag se règle sur sa propre page :</p><ol>"
                   "<li>Mettez le lapin en mode réglage (ventre bleu) et ouvrez sa page depuis un téléphone.</li>"
                   "<li>Réseau : <b>",
                   "<fieldset><legend>The rabbit</legend><p>A Nabaztag:tag is set up on its own page:</p><ol>"
                   "<li>Put the rabbit in setup mode (blue belly) and open its page from a phone.</li>"
                   "<li>Network: <b>"));
        esc(out, ctx, v->cell);
        out(ctx, T("</b>, chiffrement WPA2, la clé choisie ci-dessus, DHCP.</li>"
                   "<li>Enregistrez : le lapin redémarre et rejoint le relais. Le premier venu est lié.</li></ol>"
                   "<p style=color:var(--mut);font-size:12px>Le relais laisse passer vers le serveur ce dont un v2 a besoin "
                   "(pages, session), rien d'autre de la maison.</p></fieldset>",
                   "</b>, WPA2 encryption, the key chosen above, DHCP.</li>"
                   "<li>Save: the rabbit restarts and joins the relay. The first to come is bound.</li></ol>"
                   "<p style=color:var(--mut);font-size:12px>The relay lets through to the server what a v2 needs "
                   "(pages, session), nothing else of the house.</p></fieldset>"));
        goto foot;
    }

    /* the rabbit */
    out(ctx, T("<fieldset><legend>Le lapin</legend><p>Le relais règle le lapin lui-même :</p><ol>"
               "<li>Débranchez le lapin.</li>"
               "<li>Rebranchez-le en tenant sa tête appuyée : son ventre clignote en bleu.</li>"
               "<li>Posez le relais à côté de lui, puis appuyez ci-dessous.</li></ol>",
               "<fieldset><legend>The rabbit</legend><p>The relay sets the rabbit up itself:</p><ol>"
               "<li>Unplug the rabbit.</li>"
               "<li>Plug it back in with its head held down: its belly blinks blue.</li>"
               "<li>Put the relay beside it, then press below.</li></ol>"));
    out(ctx, "<form method=post action=/rabbit><button class=cta id=go");
    out(ctx, v->run == 1 ? " disabled style=opacity:.5>" : ">");
    out(ctx, T("Régler le lapin</button></form><p id=st", "Set the rabbit up</button></form><p id=st"));
    out(ctx, v->run == 2 ? (good ? " class=ok>" : " class=e>") : ">");
    out(ctx, says);
    out(ctx, T("</p><p style=color:var(--mut);font-size:12px>Pendant le réglage, ce réseau peut se couper un instant : "
               "revenez sur cette page.",
               "</p><p style=color:var(--mut);font-size:12px>During the set-up this network may drop for a moment: "
               "come back to this page."));
    if (v->light)               /* a XIAO has none: the page does not send one looking for it */
        out(ctx, T(" La lumière du relais reste presque fixe tant qu'il travaille.",
                   " The relay's light stays almost steady while it works."));
    out(ctx, "</p><pre id=log>");
    esc(out, ctx, v->log);
    out(ctx, "</pre></fieldset>");

    /* /state: the sentence, its colour, then the log; asked again while it runs */
    out(ctx, "<script>function u(){fetch('/state').then(function(r){return r.text()}).then(function(t){"
             "var i=t.indexOf('\\n'),j=t.indexOf('\\n',i+1),s=document.getElementById('st'),g=document.getElementById('go'),w=t.slice(0,i);"
             "s.textContent=t.slice(i+1,j);s.className=w=='ok'?'ok':w=='bad'?'e':'';"
             "document.getElementById('log').textContent=t.slice(j+1);"
             "g.disabled=w=='run';g.style.opacity=w=='run'?.5:1}).catch(function(){})}"
             "setInterval(u,2000)</script>");
foot:
    out(ctx, T("<footer>relais ", "<footer>relay "));
    esc(out, ctx, v->version);
    out(ctx, T(" · par <a href=\"https://cyberloutre.fr\">Loutre</a></footer></body></html>",
               " · by <a href=\"https://cyberloutre.fr\">Loutre</a></footer></body></html>"));
}

void page_state(page_out_t out, void *ctx, bool fr, const page_view_t *v)
{
    bool good;
    const char *says = rabbit_says(fr, v, &good);
    out(ctx, v->run == 1 ? "run\n" : v->run != 2 ? "idle\n" : good ? "ok\n" : "bad\n");
    out(ctx, says);
    out(ctx, "\n");
    out(ctx, v->log ? v->log : "");
}

void page_note(page_out_t out, void *ctx, bool fr, int what)
{
    static const char *const tag[][2] = {
        { "enregistré", "saved" }, { "connexion", "joining" }, { "redémarrage", "restarting" },
        { "réglage", "setting up" }, { "réglage", "setting up" }, { "clé refusée", "key refused" },
    };
    static const char *const say[][2] = {
        { "Les réglages sont enregistrés.", "The settings are saved." },
        { "Le relais rejoint le réseau de la maison. Quand c'est fait, ce réseau de réglage disparaît : "
          "votre téléphone retourne tout seul sur son Wi-Fi habituel.",
          "The relay is joining the house network. Once it has, this set-up network disappears: "
          "your phone goes back to its usual Wi-Fi by itself." },
        { "Le relais redémarre avec le nouveau serveur.", "The relay restarts with the new server." },
        { "Le relais cherche le lapin. Ce réseau peut se couper un instant : revenez sur la page pour suivre.",
          "The relay is looking for the rabbit. This network may drop for a moment: come back to the page to follow." },
        { "Un réglage est déjà en cours.", "A set-up is already running." },
        { "La clé WPA2 du réseau du lapin doit faire 8 à 63 caractères, sans espace ni accent. Rien n'a été changé.",
          "The WPA2 key of the rabbit's network must be 8 to 63 characters, no space, no accent. Nothing was changed." },
    };
    out(ctx, fr ? "<!doctype html><html lang=fr><head>" : "<!doctype html><html lang=en><head>");
    out(ctx, HEAD);
    out(ctx, what == PAGE_RABBIT_STARTED || what == PAGE_RABBIT_BUSY ? "<meta http-equiv=refresh content=\"3;url=/\">" : "");
    out(ctx, T("<title>Relais Nabaztag</title></head><body class=c><h1>Nabaztag</h1><div class=card><span class=tag>",
               "<title>Nabaztag relay</title></head><body class=c><h1>Nabaztag</h1><div class=card><span class=tag>"));
    out(ctx, tag[what][fr ? 0 : 1]);
    out(ctx, "</span><p>");
    out(ctx, say[what][fr ? 0 : 1]);
    out(ctx, T("</p><p><a class=btn href=/>Retour</a></p></div></body></html>",
               "</p><p><a class=btn href=/>Back</a></p></div></body></html>"));
}
