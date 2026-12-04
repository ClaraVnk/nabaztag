#!/bin/bash
# Adoption v2 (adoption_pq, Naboot naboot-1.2.1.4-pq): the hybrid X25519 +
# ML-KEM-768 exchange on the whole-rabbit VM, run by the image's own
# bootloader (tools/bootbc.py on its Nab.elf) with the crypto at its cost on
# the rabbit (--crypto-time).
#
#   podman build --build-arg MOD_STEPS=$(python3 firmware-arm/emulator/tools/emu-steps.py naboot-1.2.1.4-pq) \
#     -t emu-pq -f firmware-arm/emulator/Containerfile .           # from the repo root
#   tools/adoption-pq-proof.sh <out> --emulator emu-pq --elf ../bin/naboot-1.2.1.4-pq/Nab.elf \
#     [--terrier <image>]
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
# With --terrier, one more boot against that Terrier image (plain HTTP): its
# store must hold the key and colours the rabbit kept.
#
# Needs python3 with `cryptography` >= 46 (ML-KEM) on the host (or PY=...).
set -u
OUT=${1:?out dir}; shift
EMU= ; ELF= ; TERRIER=
BASE=${BASE:-19900}
PY=${PY:-python3}
CRYPTO=--crypto-time; [ "${CRYPTO_TIME:-1}" = 0 ] && CRYPTO=
while [ $# -gt 0 ]; do
  case "$1" in
    --emulator) EMU=$2; shift 2 ;;
    --elf) ELF=$2; shift 2 ;;
    --terrier) TERRIER=$2; shift 2 ;;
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

boot() {  # boot <label>: a fresh configuration page, the adoption scenario
  rm -f "$OUT/host/$1.eeprom"
  podman run --rm --network host -v "$HERE:/r:z" -v "$OUT/host:/host:z" -v "$OUT:/out:z" --entrypoint sh "$EMU" -c "
    cd /build/emulator
    cp /r/scenarios/vm/*.txt scenarios/vm/
    cp /r/src/gw.c /r/src/gw.h /r/src/vm_main.c src/ && cp /r/Makefile Makefile
    test -f /out/rabbit-vm.boot || { mkdir -p obj && python3 tools/bootbc.py /host/Nab.elf -o obj/boot.bc > /out/bootbc.log 2>&1 && make -s NABGCC=/build/nabgcc BYTECODE=obj/boot.bc vm >/out/make-boot.log 2>&1 && cp rabbit-vm /out/rabbit-vm.boot; }
    python3 mkconf.py --ssid Terrier --security open --server warren.test/vl --ip 10.0.0.42 --gateway 10.0.0.1 --dns 10.0.0.1 -o /host/$1.eeprom >/dev/null
    /out/rabbit-vm.boot scenarios/vm/adoption-pq.txt --eeprom /host/$1.eeprom --warren 127.0.0.1 --port80 $HTTP --realtime $CRYPTO" > "$OUT/vm-$1.log" 2>&1
}

# What the rabbit kept: flag, key and colours from its configuration page.
kept() { "$PY" - "$OUT/host/$1.eeprom" <<'PY'
import sys
p = open(sys.argv[1], "rb").read()
print(chr(p[256]) if p[256] in (67, 75) else "-", p[224:256].hex(), " ".join(str(c) for c in p[257:262]))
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

for mode in on badkey refuse off; do
  warren $mode
  boot $mode
  read -r flag key cols <<<"$(kept $mode)"
  want=$("$PY" -c "import json,sys; print(json.load(open(sys.argv[1])).get('$MAC',''))" "$OUT/state-$mode.json" 2>/dev/null)
  k=$(grep -ao 'kx.jsp?[^ ]*' "$OUT/warren-$mode.log" | head -1)
  echo "== $mode: $(grep -a 'kx: ' "$OUT/warren-$mode.log" | tr '\n' ';' | cut -c1-400)"
  echo "   rabbit kept: flag $flag key ${key:0:16}..  colours $(kept $mode | cut -d' ' -f3-)"
  echo "   belly: $(belly $mode)"
  case $mode in
    on|off)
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
    badkey|refuse)
      [ "$flag" = - ] && [ -z "$want" ] \
        && verdict PASS "$mode: no key kept" || verdict FAIL "$mode: a key was kept (flag $flag)"
      ;;
  esac
  [ $mode = on ] && { grep -q 'hybrid X25519 + ML-KEM-768' "$OUT/warren-on.log" \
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
  podman rm -f $NAME >/dev/null 2>&1
fi
echo "proof-done: $OUT, $fails failure(s)"
[ $fails = 0 ]
