#!/bin/bash
# Adoption v2 (adoption_pq, Naboot naboot-1.2.1.4-pq): the hybrid X25519 +
# ML-KEM-768 exchange on the whole-rabbit VM, run by the image's own
# bootloader (tools/bootbc.py on its Nab.elf) with the crypto at its cost on
# the rabbit (--crypto-time).
#
#   podman build --build-arg MOD_STEPS=$(python3 firmware-arm/emulator/tools/emu-steps.py naboot-1.2.1.4-pq) \
#     -t emu-pq -f firmware-arm/emulator/Containerfile .           # from the repo root
#   tools/adoption-pq-proof.sh <out> --emulator emu-pq --elf ../bin/naboot-1.2.1.4-pq/Nab.elf \
#     [--terrier <image>] [--addon]
#
# Against tools/kx_warren.py (OpenSSL's X25519, ML-KEM-768 and HKDF), in the
# clear: the image pins terrier.cyberloutre.fr, this rabbit's server is
# warren.test. Each boot is a rabbit out of the box:
#   on      the warren decapsulates; the key in the rabbit's configuration
#           page (bytes 224-256, flag 'K' at 256) is the warren's, and the
#           belly shows the warren's five colours
#   badkey  an ML-KEM key FIPS 203 7.2 refuses: no key kept, &k=4 -- and
#           never the X25519 exchange alone
#   refuse  the warren answers the ciphertext "no": no key kept, &k=6
#   off     a warren before v2 (64 hex digits): the X25519 exchange, kept
# --modes "<list>" picks the warren modes (default: on badkey refuse off);
# kx_warren.py's adoption v3 modes (kx_commit, 2026-12-20) are
#   commit     the warren commits to its nonce before the rabbit's: kept
#   badreveal  it reveals another nonce: no key kept
#   v2only     it answers &v=3 as a v2 warren, the downgrade a party in the
#              middle would answer with
# and --v3 says the image under test has kx_commit: then on, off and v2only
# must keep no key (&k=4), an answer without a commitment is refused.
# With --terrier, one more boot against that Terrier image (plain HTTP): its
# store must hold the key and colours the rabbit kept. Then two boots of a
# rabbit adopted with X25519 alone, against a Terrier on port 5223: the
# first renews its key with ML-KEM-768 (kxRenew) and proves it on its boot
# TLS session as "<mac>.pq"; the second renews nothing and still opens.
# With --addon, the same three boots against the Home Assistant add-on
# (nabaztag-violet/server.py from this checkout, in python:3.13-alpine: the
# server is stdlib only, so no add-on image to build).
#
# Needs python3 with `cryptography` >= 46 (ML-KEM) on the host (or PY=...).
set -u
OUT=${1:?out dir}; shift
EMU= ; ELF= ; TERRIER= ; ADDON= ; MODES="on badkey refuse off" ; V3=
BASE=${BASE:-19900}
PY=${PY:-python3}
CRYPTO=--crypto-time; [ "${CRYPTO_TIME:-1}" = 0 ] && CRYPTO=
while [ $# -gt 0 ]; do
  case "$1" in
    --emulator) EMU=$2; shift 2 ;;
    --elf) ELF=$2; shift 2 ;;
    --terrier) TERRIER=$2; shift 2 ;;
    --addon) ADDON=1; shift ;;
    --modes) MODES=$2; shift 2 ;;
    --v3) V3=1; shift ;;
    *) echo "unknown: $1"; exit 2 ;;
  esac
done
[ -n "$EMU" ] && [ -n "$ELF" ] || { sed -n 2,26p "$0"; exit 2; }
HERE="$(cd "$(dirname "$0")/.." && pwd)"
BYTECODE="$HERE/../../nabaztag-violet/bootcode.hybrid"
HTTP=$((BASE + 1))
mkdir -p "$OUT/host"
cp "$ELF" "$OUT/host/Nab.elf" && cp "${ELF%.elf}.bin" "$OUT/host/Nab.bin"
MAC=00:19:db:00:be:ef        # the emulator's; the Terrier keeps it as 0019db00beef
TMAC=0019db00beef
fails=0
verdict() { echo "$1 $2"; [ "$1" = PASS ] || fails=$((fails + 1)); }

boot() {  # boot <label> [scenario]: a fresh configuration page unless one is there
  [ -n "${KEEP:-}" ] || rm -f "$OUT/host/$1.eeprom"
  SCEN=${2:-adoption-pq}
  podman run --rm --network host -v "$HERE:/r:z" -v "$OUT/host:/host:z" -v "$OUT:/out:z" --entrypoint sh "$EMU" -c "
    cd /build/emulator
    cp /r/scenarios/vm/*.txt scenarios/vm/
    cp /r/src/gw.c /r/src/gw.h /r/src/vm_main.c src/ && cp /r/Makefile Makefile
    test -f /out/rabbit-vm.boot || { mkdir -p obj && python3 tools/bootbc.py /host/Nab.elf -o obj/boot.bc > /out/bootbc.log 2>&1 && make -s NABGCC=/build/nabgcc BYTECODE=obj/boot.bc vm >/out/make-boot.log 2>&1 && cp rabbit-vm /out/rabbit-vm.boot; }
    test -f /host/$1.eeprom || python3 mkconf.py --ssid Terrier --security open --server warren.test/vl --ip 10.0.0.42 --gateway 10.0.0.1 --dns 10.0.0.1 -o /host/$1.eeprom >/dev/null
    /out/rabbit-vm.boot scenarios/vm/$SCEN.txt --eeprom /host/$1.eeprom --warren 127.0.0.1 --port80 $HTTP --realtime $CRYPTO" > "$OUT/vm-$1.log" 2>&1
}

# What the rabbit kept: flag, key and colours from its configuration page.
kept() { "$PY" - "$OUT/host/$1.eeprom" <<'PY'
import sys
p = open(sys.argv[1], "rb").read()
print(chr(p[256]) if p[256] in (67, 75, 81) else "-", p[224:256].hex(), " ".join(str(c) for c in p[257:262]))
PY
}
# The belly at the end of the run, as the warren names colours (#rrggbb).
belly() { grep -ao 'led [a-z]* *#[0-9a-f]*' "$OUT/vm-$1.log" | awk '{print $NF}' | tr '\n' ' '; }

warren() {  # warren <mode>: kx_warren.py on $HTTP
  pkill -f "kx_warren.py --port $HTTP" 2>/dev/null; sleep 1
  "$PY" "$HERE/tools/kx_warren.py" --port $HTTP --bytecode "$BYTECODE" --pq "$1" \
    --state "$OUT/state-$1.json" > "$OUT/warren-$1.log" 2>&1 &
  sleep 2
}

expect_key() {  # expect_key <mode>: 1 when the rabbit should keep a key
  case $1 in
    commit) echo 1 ;;
    on|off|v2only) [ -n "$V3" ] && echo 0 || echo 1 ;;
    *) echo 0 ;;
  esac
}
for mode in $MODES; do
  warren $mode
  boot $mode
  read -r flag key cols <<<"$(kept $mode)"
  want=$("$PY" -c "import json,sys; print(json.load(open(sys.argv[1])).get('$MAC',''))" "$OUT/state-$mode.json" 2>/dev/null)
  k=$(grep -ao 'kx.jsp?[^ ]*' "$OUT/warren-$mode.log" | head -1)
  echo "== $mode: $(grep -a 'kx: ' "$OUT/warren-$mode.log" | tr '\n' ';' | cut -c1-400)"
  echo "   rabbit kept: flag $flag key ${key:0:16}..  colours $(kept $mode | cut -d' ' -f3-)"
  echo "   belly: $(belly $mode)"
  case $(expect_key $mode) in
    1)
      [ "$flag" = K ] && [ -n "$want" ] && [ "$key" = "$want" ] \
        && verdict PASS "$mode: the rabbit's key is the warren's" \
        || verdict FAIL "$mode: rabbit ${key:0:16} warren ${want:0:16}"
      exp=$(grep -a 'expected colours' "$OUT/warren-$mode.log" | tail -1 | grep -o '#[0-9a-f]\{6\}' | tr -d '#' | tr '\n' ' ')
      got=$(belly $mode | tr -d '#')
      # In LED order: the final dump and the warren both go bottom, left,
      # middle, right, top (LED 0 to 4).
      [ -n "$exp" ] && [ "$(echo $got)" = "$(echo $exp)" ] \
        && verdict PASS "$mode: the belly shows the warren's colours ($exp)" \
        || verdict FAIL "$mode: belly '$got' against '$exp'"
      ;;
    0)
      # off under --v3: a warren before v2 keeps its X25519 key on the GET,
      # whatever the rabbit does next; what counts is that the rabbit keeps none.
      if [ $mode = off ] && [ -n "$V3" ]; then
        [ "$flag" = - ] && verdict PASS "$mode: no key kept by the rabbit (the old warren keeps its own)" \
          || verdict FAIL "$mode: the rabbit kept a key (flag $flag)"
      else
        [ "$flag" = - ] && [ -z "$want" ] \
          && verdict PASS "$mode: no key kept" || verdict FAIL "$mode: a key was kept (flag $flag)"
      fi
      ;;
  esac
  [ $mode = commit ] && [ -n "$V3" ] && { grep -q 'adoption v3 (commit-then-reveal)' "$OUT/warren-commit.log" \
    && verdict PASS "commit: the exchange was v3" || verdict FAIL "commit: not v3"; }
  [ $mode = on ] && [ "$(expect_key on)" = 1 ] && { grep -q 'hybrid X25519 + ML-KEM-768' "$OUT/warren-on.log" \
    && verdict PASS "on: the exchange was hybrid" || verdict FAIL "on: not hybrid"; }
  [ $mode = badkey ] && { grep -q 'ciphertext from' "$OUT/warren-badkey.log" \
    && verdict FAIL "badkey: the rabbit sent a ciphertext" || verdict PASS "badkey: no ciphertext, no fallback"; }
done
pkill -f "kx_warren.py --port $HTTP" 2>/dev/null

if [ -n "$TERRIER" ]; then
  NAME=adoption-pq-terrier
  mkdir -p "$OUT/data/bytecode" && cp "$BYTECODE" "$OUT/data/bytecode/baseline-tls.hybrid"
  podman rm -f $NAME >/dev/null 2>&1
  podman run -d --name $NAME --network host -e TERRIER_DOMAIN=warren.test \
    -e TERRIER_SECRET_KEY=emulator-proof-not-a-secret -e TERRIER_HTTP_PORT=$HTTP \
    -e TERRIER_XMPP_PORT=$((BASE + 2)) -e TERRIER_XMPP_TLS_PORT=$((BASE + 3)) -e TERRIER_UI_PORT=$((BASE + 4)) \
    -e TERRIER_DATA=/data -e TERRIER_LOG_LEVEL=INFO -v "$OUT/data:/data:z" "$TERRIER" >/dev/null
  sleep 6
  boot terrier
  podman logs $NAME > "$OUT/terrier.log" 2>&1
  read -r flag key cols <<<"$(kept terrier)"
  row=$(podman exec -i $NAME python3 - <<PY 2>/dev/null
from terrier import tenant
import os, glob
st = tenant.Store(os.environ.get("TERRIER_DATABASE_URL") or "/data/terrier.db")
r = st.kx_get("$TMAC") or {}
print(r.get("key", b"").hex(), " ".join(str(c) for c in r.get("colors", [])), r.get("state"))
PY
)
  echo "== terrier: $(grep -a 'kx: ' "$OUT/terrier.log" | sed 's/.*\(kx: \)/\1/' | tr '\n' ';' | cut -c1-300)"
  echo "   rabbit kept: flag $flag key ${key:0:16}..  colours $(kept terrier | cut -d' ' -f3-)"
  echo "   terrier holds: $row"
  [ "$flag" = K ] && [ "${row%% *}" = "$key" ] && [ "$(echo $row | cut -d' ' -f2-6)" = "$(kept terrier | cut -d' ' -f3-)" ] \
    && verdict PASS "terrier: the same hybrid key and colours on both sides" \
    || verdict FAIL "terrier: rabbit ${key:0:16} terrier ${row:0:16}"
  grep -q 'agreed a hybrid X25519+ML-KEM-768 key' "$OUT/terrier.log" \
    && verdict PASS "terrier: logged as hybrid" || verdict FAIL "terrier: not hybrid"
  [ -n "$V3" ] && { grep -q 'adoption v3' "$OUT/terrier.log" \
    && verdict PASS "terrier: adoption v3, committed" || verdict FAIL "terrier: not v3"; }
  podman rm -f $NAME >/dev/null 2>&1

  # The renewal (kxRenew) of a rabbit adopted with X25519 alone: its page
  # says 'C' with a key the Terrier holds as confirmed. The Terrier's TLS
  # port is 5223 here, the only one the bootloader knows.
  if ss -ltn | grep -q ':5223 '; then
    verdict FAIL "renew: port 5223 is taken on this host"
  else
    rm -rf "$OUT/data" && mkdir -p "$OUT/data/bytecode" && cp "$BYTECODE" "$OUT/data/bytecode/baseline-tls.hybrid"
    podman run -d --name $NAME --network host -e TERRIER_DOMAIN=warren.test \
      -e TERRIER_SECRET_KEY=emulator-proof-not-a-secret -e TERRIER_HTTP_PORT=$HTTP \
      -e TERRIER_XMPP_PORT=$((BASE + 2)) -e TERRIER_XMPP_TLS_PORT=5223 -e TERRIER_UI_PORT=$((BASE + 4)) \
      -e TERRIER_DATA=/data -e TERRIER_LOG_LEVEL=INFO -v "$OUT/data:/data:z" "$TERRIER" >/dev/null
    sleep 6
    OLD=000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f
    store() { podman exec -i $NAME python3 - <<PY 2>/dev/null
from terrier import tenant
import os
st = tenant.Store(os.environ.get("TERRIER_DATABASE_URL") or "/data/terrier.db")
$1
PY
    }
    store "assert st.kx_offer('$TMAC', bytes.fromhex('$OLD'), [1, 2, 3, 4, 5]) and st.kx_decide('$TMAC', True)"
    rm -f "$OUT/host/renew.eeprom"
    podman run --rm -v "$HERE:/r:z" -v "$OUT/host:/host:z" --entrypoint sh "$EMU" -c "
      cd /build/emulator && python3 mkconf.py --ssid Terrier --security open --server warren.test/vl --ip 10.0.0.42 --gateway 10.0.0.1 --dns 10.0.0.1 -o /host/renew.eeprom >/dev/null"
    "$PY" -c "import sys; p=sys.argv[1]; b=bytearray(open(p,'rb').read()); b[224:256]=bytes.fromhex('$OLD'); b[256]=67; b[257:262]=bytes([1,2,3,4,5]); open(p,'wb').write(b)" "$OUT/host/renew.eeprom"
    KEEP=1 boot renew adoption-pq-renew; cp "$OUT/vm-renew.log" "$OUT/vm-renew-1.log"
    podman logs $NAME > "$OUT/terrier-renew-1.log" 2>&1
    read -r flag key cols <<<"$(kept renew)"
    row=$(store "r = st.kx_get('$TMAC'); print(r['key'].hex(), r['next'].hex() if r['next'] else '-')")
    echo "== renew 1: $(grep -a 'kx: \|renewed key' "$OUT/terrier-renew-1.log" | sed 's/.*\(kx: \|rabbit \)/\1/' | tr '\n' ';' | cut -c1-300)"
    echo "   rabbit: flag $flag key ${key:0:16}..   terrier: $row"
    [ "$flag" = Q ] && [ "$key" != "$OLD" ] && [ "$row" = "$key -" ] \
      && verdict PASS "renew: the rabbit and the Terrier hold the same renewed key, the old one is gone" \
      || verdict FAIL "renew: rabbit $flag ${key:0:16}, terrier ${row:0:40}"
    grep -q 'renewed key proved' "$OUT/terrier-renew-1.log" \
      && verdict PASS "renew: the boot session proved it on <mac>.pq" || verdict FAIL "renew: no .pq handshake"
    KEEP=1 boot renew adoption-pq-renew; cp "$OUT/vm-renew.log" "$OUT/vm-renew-2.log"
    podman logs $NAME > "$OUT/terrier-renew-2.log" 2>&1
    asks=$(grep -c 'asked to renew' "$OUT/terrier-renew-2.log")
    # After the promotion the Terrier holds one key: a session that opens
    # is the renewed key's, the old one opens nothing any more.
    tls1=$(grep -c "TLS TLSv1.3 with .*PSK identity $TMAC" "$OUT/terrier-renew-1.log")
    tls2=$(grep -c "TLS TLSv1.3 with .*PSK identity $TMAC" "$OUT/terrier-renew-2.log")
    read -r flag2 key2 _ <<<"$(kept renew)"
    echo "== renew 2: renewal requests $asks, TLS sessions $tls1 then $tls2"
    [ "$asks" = 1 ] && [ "$flag2" = Q ] && [ "$key2" = "$key" ] \
      && verdict PASS "renew: the next boot renews nothing and keeps the key" \
      || verdict FAIL "renew: second boot asked $asks times, flag $flag2"
    [ "$tls2" -gt "$tls1" ] && ! grep -q 'has no key, refused' "$OUT/terrier-renew-2.log" \
      && verdict PASS "renew: the next boot opens its session with the renewed key" \
      || verdict FAIL "renew: no TLS session on the next boot"
    podman rm -f $NAME >/dev/null 2>&1
  fi
fi
if [ -n "$ADDON" ]; then
  NAME=adoption-pq-addon
  VIOLET="$HERE/../../nabaztag-violet"
  addon() {  # addon <tls port>: the add-on's server.py on $HTTP, its keys in $OUT/addon
    podman rm -f $NAME >/dev/null 2>&1
    podman run -d --name $NAME --network host -v "$VIOLET:/app:ro,z" -v "$OUT/addon:/data:z" \
      -e SERVER_ADDRESS=127.0.0.1 -e LOG_LEVEL=INFO -e HTTP_PORT=$HTTP \
      -e XMPP_PORT=$((BASE + 2)) -e XMPP_TLS_PORT=$1 -e API_PORT=$((BASE + 4)) \
      -e MIC_UDP_PORT=$((BASE + 5)) -e ADOPTION_KEYS_FILE=/data/keys.json \
      -e API_TOKEN_FILE=/data/api_token -e STATE_FILE=/data/state.json -e MODELS_DIR=/data/models \
      -e OTA_DIR=/data/ota -e BOOTCODE_FILE=/app/bootcode.hybrid -e BOOTCODE_TLS_FILE=/app/bootcode.tls \
      -e BOOTCODE_HTTPS_FILE=/app/bootcode.https \
      docker.io/library/python:3.13-alpine python3 /app/server.py >/dev/null
    sleep 4
  }
  held() {  # what the add-on holds for the rabbit: key, next or -, colours
    "$PY" -c "import json,sys; r=json.load(open(sys.argv[1])).get('$TMAC') or {}; print(r.get('key','-'), r.get('next') or '-', ' '.join(map(str, r.get('colors', []))))" "$OUT/addon/keys.json" 2>/dev/null
  }

  rm -rf "$OUT/addon" && mkdir -p "$OUT/addon"
  addon $((BASE + 3))
  boot addon
  podman logs $NAME > "$OUT/addon.log" 2>&1
  read -r flag key cols <<<"$(kept addon)"
  read -r hkey _ hcols <<<"$(held)"
  echo "== addon: $(grep -a 'kx: ' "$OUT/addon.log" | sed 's/.*\(kx: \)/\1/' | tr '\n' ';' | cut -c1-300)"
  echo "   rabbit kept: flag $flag key ${key:0:16}..  colours $cols;  add-on holds ${hkey:0:16}.. colours $hcols"
  [ "$flag" = K ] && [ "$hkey" = "$key" ] && [ "$hcols" = "$cols" ] \
    && verdict PASS "addon: the same hybrid key and colours on both sides" \
    || verdict FAIL "addon: rabbit ${key:0:16} add-on ${hkey:0:16}"
  grep -q 'agreed a hybrid X25519+ML-KEM-768 key' "$OUT/addon.log" \
    && verdict PASS "addon: logged as hybrid" || verdict FAIL "addon: not hybrid"
  [ -n "$V3" ] && { grep -q 'adoption v3' "$OUT/addon.log" \
    && verdict PASS "addon: adoption v3, committed" || verdict FAIL "addon: not v3"; }

  if ss -ltn | grep -q ':5223 '; then
    verdict FAIL "addon renew: port 5223 is taken on this host"
  else
    OLD=000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f
    rm -rf "$OUT/addon" && mkdir -p "$OUT/addon"
    printf '{"%s": {"key": "%s", "colors": [1, 2, 3, 4, 5], "state": "confirmed", "created": 0, "decided": 0}}' \
      $TMAC $OLD > "$OUT/addon/keys.json"
    addon 5223
    rm -f "$OUT/host/arenew.eeprom"
    podman run --rm -v "$HERE:/r:z" -v "$OUT/host:/host:z" --entrypoint sh "$EMU" -c "
      cd /build/emulator && python3 mkconf.py --ssid Terrier --security open --server warren.test/vl --ip 10.0.0.42 --gateway 10.0.0.1 --dns 10.0.0.1 -o /host/arenew.eeprom >/dev/null"
    "$PY" -c "import sys; p=sys.argv[1]; b=bytearray(open(p,'rb').read()); b[224:256]=bytes.fromhex('$OLD'); b[256]=67; b[257:262]=bytes([1,2,3,4,5]); open(p,'wb').write(b)" "$OUT/host/arenew.eeprom"
    KEEP=1 boot arenew adoption-pq-renew; cp "$OUT/vm-arenew.log" "$OUT/vm-arenew-1.log"
    podman logs $NAME > "$OUT/addon-renew-1.log" 2>&1
    read -r flag key _ <<<"$(kept arenew)"
    read -r hkey hnext _ <<<"$(held)"
    echo "== addon renew 1: $(grep -a 'kx: \|renewed key' "$OUT/addon-renew-1.log" | sed 's/.*\(kx: \|rabbit \)/\1/' | tr '\n' ';' | cut -c1-300)"
    echo "   rabbit: flag $flag key ${key:0:16}..   add-on: ${hkey:0:16}.. next $hnext"
    [ "$flag" = Q ] && [ "$key" != "$OLD" ] && [ "$hkey" = "$key" ] && [ "$hnext" = - ] \
      && verdict PASS "addon renew: the rabbit and the add-on hold the same renewed key, the old one is gone" \
      || verdict FAIL "addon renew: rabbit $flag ${key:0:16}, add-on ${hkey:0:16} next ${hnext:0:16}"
    grep -q 'renewed key proved' "$OUT/addon-renew-1.log" \
      && verdict PASS "addon renew: the boot session proved it on <mac>.pq" || verdict FAIL "addon renew: no .pq handshake"
    KEEP=1 boot arenew adoption-pq-renew; cp "$OUT/vm-arenew.log" "$OUT/vm-arenew-2.log"
    podman logs $NAME > "$OUT/addon-renew-2.log" 2>&1
    asks=$(grep -c 'asked to renew' "$OUT/addon-renew-2.log")
    tls1=$(grep -c "TLS TLSv1.3 with .*PSK identity $TMAC" "$OUT/addon-renew-1.log")
    tls2=$(grep -c "TLS TLSv1.3 with .*PSK identity $TMAC" "$OUT/addon-renew-2.log")
    read -r flag2 key2 _ <<<"$(kept arenew)"
    echo "== addon renew 2: renewal requests $asks, TLS sessions $tls1 then $tls2"
    [ "$asks" = 1 ] && [ "$flag2" = Q ] && [ "$key2" = "$key" ] \
      && verdict PASS "addon renew: the next boot renews nothing and keeps the key" \
      || verdict FAIL "addon renew: second boot asked $asks times, flag $flag2"
    [ "$tls2" -gt "$tls1" ] && ! grep -q 'no confirmed key, refused' "$OUT/addon-renew-2.log" \
      && verdict PASS "addon renew: the next boot opens its session with the renewed key" \
      || verdict FAIL "addon renew: no TLS session on the next boot"
  fi
  podman rm -f $NAME >/dev/null 2>&1
fi
echo "proof-done: $OUT, $fails failure(s)"
[ $fails = 0 ]
