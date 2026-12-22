#!/bin/sh
# The bridge's set-up pages beside Naboot's, to be looked at: the pages
# v1-bridge-portal-proof.sh kept as QEMU served them (its output
# directory), and Naboot's own (../../pages) with its placeholders filled
# as its firmware fills them, in one picture a pair, at a phone's width
# and at a desktop's. Clara, 2026-12-22: "visuellement ça doit se
# ressembler".
#
#   tools/v1-bridge-portal-shots.sh PROOF_OUT SHOTS_OUT
set -eu
[ -f "${1:-}/ap-en.html" ] && [ -n "${2:-}" ] || { echo "usage: $0 PROOF_OUT SHOTS_OUT (after v1-bridge-portal-proof.sh PROOF_OUT)" >&2; exit 2; }
HERE=$(cd "$(dirname "$0")" && pwd)
IN=$(cd "$1" && pwd); mkdir -p "$2"; OUT=$(cd "$2" && pwd)
PAGES=$(cd "$HERE/../../pages" && pwd)
WORK=$(mktemp -d); chmod 755 "$WORK"
trap 'rm -rf "$WORK"' EXIT
cp "$IN"/*.html "$WORK"/
cp "$PAGES/page_u.html" "$WORK/naboot-u.html"
cp "$PAGES/page_done.html" "$WORK/naboot-done.html"
cp "$PAGES/page_error.html" "$WORK/naboot-error.html"
# Naboot's setup page as a rabbit serves it: the same networks, an empty form.
python3 - "$PAGES/page_a.html" "$WORK/naboot-a.html" <<'PY'
import sys
s = open(sys.argv[1]).read()
opt = "".join(f"<option value='{n}'>{n}</option>" for n in ("Terrier", "Garenne-WPA3", "Clapier", "Vieux-WEP"))
for k, v in (("<MAC>", "0019dbdeadbe"), ("<SCAN>", opt), ('"<SSID>"', '""'), ('"<KEY>"', '""'),
             ("<ENC-NONE>", ""), ("<ENC-WEP>", ""), ("<ENC-WPA>", ""), ("<ENC-WPA2>", "checked"),
             ('"<ENC-VNONE>"', "0"), ('"<ENC-VWEP>"', "1"), ('"<ENC-VWPA>"', "2"), ('"<ENC-VWPA2>"', "3"),
             ('"<SERVER>"', '""'), ("<AUTH>", "<option>open</option><option>shared</option>"),
             ("<DHCP>", "<option>on</option><option>off</option>"), ('"<NETIP>"', '""'), ('"<NETMSK>"', '""'),
             ('"<NETGW>"', '""'), ('"<NETDNS>"', '""'), ("<PROXY>", "<option>off</option><option>on</option>"),
             ('"<PROXYIP>"', '""'), ('"<PROXYPORT>"', '""'), ("<FIRMWARE>", "1.2.1.8")):
    s = s.replace(k, v)
open(sys.argv[2], "w").write(s)
PY
podman build -q -t v1-portal-shots "$HERE/portal-shots" >/dev/null
podman run --rm -v "$HERE/portal-shots":/t:z,ro -v "$WORK":/w:z,ro -v "$OUT":/o:z v1-portal-shots node /t/shot.js /w /o \
  setup-en=naboot-a.html,ap-en.html setup-fr=naboot-a.html,ap-fr.html \
  advanced-en=naboot-a.html,ap-advanced-en.html,open advanced-fr=naboot-a.html,ap-advanced-fr.html,open \
  upgrade-en=naboot-u.html,upgrade-en.html upgrade-fr=naboot-u.html,upgrade-fr.html \
  done-en=naboot-done.html,done-en.html done-fr=naboot-done.html,done-fr.html \
  error-en=naboot-error.html,error-button-en.html error-fr=naboot-error.html,error-button-fr.html \
  house-fr=naboot-a.html,house-pending-fr.html house-en=naboot-a.html,house-confirmed-en.html
ls "$OUT"/*.png
