#!/bin/sh
# The whole v1 Reborn, each half real (../../v1-esp32/REBORN.md, steps 1
# and 2 together): the PIC's firmware (LINK=esp) in the v1 emulator, the
# bridge's image in Espressif's QEMU for the ESP32-C3, the two joined by
# the line (the emulator's --esp-tty on QEMU's UART1). The other proofs
# hold each half against a model of the other; this one holds them against
# each other, and against a warren:
#   - the proof's own (v1_reborn_warren.py, as v1-reborn-kx-proof.sh), or
#   - with --terrier-image, a real Terrier: its core, its site and a
#     PostgreSQL in a pod, as the Terrier's own tools/v1-reborn-proof/run.sh
#     starts them; the owner's yes and no are then the store's, as its
#     pages' buttons.
#
#   adopt      the PIC polls; the bridge adopts (v3, hw=v1reborn) and carries
#              the poll inside TLS 1.3 on the key; the key is pending
#   colours    the PIC's five LEDs show the colours the warren holds for the
#              page, worked out here from the warren's (on/off word, dot
#              correction)
#   state      the bridge asks kx.jsp?s=1 inside its session and takes the
#              answer ("pending"); with a Terrier, its row keeps the
#              bridge's version
#   confirmed  the owner's yes: the bridge learns it ("confirmed"), the
#              PIC's LEDs go back to the network's, the polls go on
#   rejected   the owner's no: three handshakes refused, a new exchange,
#              other colours on the LEDs, the warren's again
#   clear      no poll went in the clear
# PASS or FAIL. Everything runs at the wall clock's pace: about four
# minutes after the builds.
#
#   tools/v1-reborn-rabbit-proof.sh                          from firmware-arm/emulator, with podman
#   tools/v1-reborn-rabbit-proof.sh --terrier-image IMAGE    against that Terrier image
#       (in a checkout of the Terrier: podman build -t localhost/terrier:v1-reborn-proof .)
set -eu
cd "$(dirname "$0")/../../v1-esp32"
TOOLS=$(cd ../emulator/tools && pwd)
NATIVE=$(cd ../v1-native && pwd)
W=v1-reborn-rabbit
MAC=0019dbdeadbe
IMAGE=""
HTTP=28482 PSK=28483
if [ "${1:-}" = --terrier-image ]; then
  [ -n "${2:-}" ] || { echo "usage: $0 [--terrier-image IMAGE]" >&2; exit 2; }
  IMAGE=$2
  HTTP=8080 PSK=5223                    # the Terrier's own, inside its pod
fi
OUT=$(mktemp -d)
chmod 755 "$OUT"
fail() { echo "FAIL: $*"; exit 1; }
# the bridge lives in the warren's network: it goes first, or the warren stays
cleanup() {
  for c in $W-pic $W-bridge $W; do podman rm -f $c >/dev/null 2>&1 || true; done
  podman pod rm -f $W >/dev/null 2>&1 || true
  podman volume rm -f $W-data >/dev/null 2>&1 || true
}
cleanup
trap cleanup EXIT

echo "== 1. build: the PIC's firmware, the bridge's image, the emulator"
podman build -q -t v1native-toolchain -f "$NATIVE/Containerfile" "$NATIVE" >/dev/null
# the server the PIC asks for: QEMU's name for the machine it runs on, where the warren is
podman run --rm -v "$NATIVE":/src:z -w /src v1native-toolchain sh -c \
  'make clean >/dev/null && make LINK=esp APP_DEFS="-DSERVER_NAME=\\\"10.0.2.2\\\""' \
  > "$OUT/build-pic.log" 2>&1 || { tail -20 "$OUT/build-pic.log"; fail "the PIC's firmware does not build"; }
cp "$NATIVE/out/18f6525/full.hex" "$OUT/"
./build.sh --kx-proof $HTTP $PSK > "$OUT/build-bridge.log" 2>&1 || { tail -30 "$OUT/build-bridge.log"; fail "the bridge does not build"; }
podman build -q -t nabaztag-v1-native -f ../emulator/v1/Containerfile .. >/dev/null

field() { python3 -c 'import json, sys; d = json.load(sys.stdin); print(eval(sys.argv[1], {"d": d}))' "$1"; }
if [ -z "$IMAGE" ]; then
  echo "== 2. the proof's warren, the bridge in QEMU, the PIC in the emulator"
  NET="--network container:$W"
  podman run -d --name $W -v "$TOOLS":/t:z,ro docker.io/library/python:3.13-alpine sh -c \
    "pip install -q --root-user-action=ignore cryptography==49.0.0 2>/dev/null && exec python3 /t/v1_reborn_warren.py $HTTP $PSK" >/dev/null
  i=0; until podman logs $W 2>&1 | grep -q "^v1_reborn_warren:" || [ $i -ge 90 ]; do sleep 1; i=$((i + 1)); done
  podman logs $W 2>&1 | grep -q "^v1_reborn_warren:" || { podman logs $W 2>&1 | tail -5; fail "the warren did not start"; }
  warren() { podman exec $W python3 -c 'import sys, urllib.request; print(urllib.request.urlopen("http://127.0.0.1:%s/_proof/%s" % (sys.argv[1], sys.argv[2]), timeout=10).read().decode())' $HTTP "$1"; }
  # "colours state kind" as the page has them; the owner's answers; polls in the clear
  page() { warren state | field "(lambda k: k['colors'] + ' ' + k['state'] + ' ' + k['hw'])(d['keys']['$MAC'])"; }
  owner_yes() { warren "confirm?m=$MAC" >/dev/null; }
  owner_no() { warren "reject?m=$MAC" >/dev/null; }
  in_clear() { warren state | field "d['seen']['plain_polls']"; }
  asked() { warren state | field "d['seen']['bv'] if d['seen']['state'] else ''"; }
  WANT_KIND=v1reborn
else
  echo "== 2. the Terrier ($IMAGE: core, site, PostgreSQL), the bridge in QEMU, the PIC in the emulator"
  NET="--pod $W"
  podman pod create --name $W >/dev/null
  podman volume create $W-data >/dev/null
  ENV="-e TERRIER_DOMAIN=t.example -e TERRIER_SECRET_KEY=proof-not-a-secret -e TERRIER_ADMIN_EMAILS=admin@example.com
    -e TERRIER_DATA=/data -e TERRIER_DATABASE_URL=postgresql://postgres:t@127.0.0.1/postgres
    -e TERRIER_HTTP_PORT=8080 -e TERRIER_UI_PORT=8000"
  podman run -d --pod $W --name $W-db -e POSTGRES_PASSWORD=t docker.io/library/postgres:17-alpine >/dev/null
  # a runtime for the tags, which this proof never serves: the core will not start without one
  podman run --rm --pod $W -v $W-data:/data "$IMAGE" sh -c \
    'mkdir -p /data/bytecode && printf "amber0000000cPROOF no-tagMind" > /data/bytecode/baseline-tls.hybrid'
  i=0; until podman exec $W-db pg_isready -q -U postgres 2>/dev/null || [ $i -ge 60 ]; do sleep 1; i=$((i + 1)); done
  # shellcheck disable=SC2086
  podman run -d --pod $W --name $W-core -v $W-data:/data $ENV -e TERRIER_ROLE=core "$IMAGE" >/dev/null
  i=0; until podman logs $W-core 2>&1 | grep -q "core link on" || [ $i -ge 120 ]; do sleep 1; i=$((i + 1)); done
  # shellcheck disable=SC2086
  podman run -d --pod $W --name $W-web -v $W-data:/data $ENV -e TERRIER_ROLE=web "$IMAGE" >/dev/null
  i=0; until podman logs $W-web 2>&1 | grep -q "UI on :8000" || [ $i -ge 180 ]; do sleep 1; i=$((i + 1)); done
  podman logs $W-web 2>&1 | grep -q "UI on :8000" || { podman logs $W-core 2>&1 | tail -5; podman logs $W-web 2>&1 | tail -5; fail "the Terrier did not start"; }
  sleep 2
  # The store, as the pages reach it: Python in the web's image.
  db() { { printf 'import os\nfrom terrier.tenant import Store\nst = Store(os.environ["TERRIER_DATABASE_URL"]); mac = "%s"\n' "$MAC"; cat; } | podman exec -i $W-web python3 -; }
  page() { db <<'PY'
row = st.kx_get(mac); cfg = (st.get_rabbit(mac) or {}).get("config") or {}
print("".join(str(c) for c in row["colors"]), row["state"], cfg.get("hw"), cfg.get("v1_reborn"))
PY
  }
  # what /pair and the page's button do (run.sh)
  owner_yes() { db <<'PY'
oid = st.create_owner("owner@example.com", "x" * 12)
with st._cur() as cur:
    cur.execute("UPDATE rabbits SET owner_id=? WHERE mac=?", (oid, mac))
assert st.kx_decide(mac, True)
st.patch_rabbit_config(mac, {"v1_boot_jingle": False})
PY
  }
  owner_no() { db <<'PY'
with st._cur() as cur:
    cur.execute("UPDATE rabbit_keys SET state=? WHERE mac=?", ("rejected", mac))
PY
  }
  in_clear() { db <<'PY'
print(len([e for e in st.list_events(mac) if e["kind"] == "v1_plain_refused"]))
PY
  }
  asked() { db <<'PY'
print(st.get_rabbit(mac)["config"].get("v1_bridge") or "")
PY
  }
  WANT_KIND="v1 True"
fi

# The bridge, in the warren's network (QEMU's 10.0.2.2 is then the
# warren's 127.0.0.1); its UART1 is a socket in $OUT. -icount: v1_reborn_pic.py.
# shellcheck disable=SC2086
podman run -d --name $W-bridge $NET -v "$PWD":/b:z,ro -v "$OUT":/o:z -w /o v1-esp32-idf sh -c '
  esptool.py --chip esp32c3 merge_bin --fill-flash-size 4MB -o /o/flash.bin \
    0x0 /b/out-kxproof/bootloader.bin 0x8000 /b/out-kxproof/partition-table.bin \
    0xf000 /b/out-kxproof/ota_data_initial.bin 0x20000 /b/out-kxproof/v1-bridge.bin >/dev/null
  python3 -c "import sys; sys.path.insert(0, \"$IDF_PATH/tools\"); from idf_py_actions.qemu_ext import QEMU_TARGETS; open(\"/o/efuse.bin\", \"wb\").write(QEMU_TARGETS[\"esp32c3\"].default_efuse)"
  exec qemu-system-riscv32 -machine esp32c3 -display none -icount 3 -monitor none \
    -drive file=/o/flash.bin,if=mtd,format=raw \
    -drive file=/o/efuse.bin,if=none,format=raw,id=efuse \
    -global driver=nvram.esp32c3.efuse,property=drive,value=efuse \
    -global driver=timer.esp32c3.timg,property=wdt_disable,value=true \
    -global driver=esp32c3.gpio,property=strap_mode,value=0x08 \
    -nic user,model=open_eth -serial file:/o/bridge.log -serial unix:/o/u1.sock,server=on,wait=off' >/dev/null
i=0; until [ -S "$OUT/u1.sock" ] || [ $i -ge 60 ]; do sleep 1; i=$((i + 1)); done
[ -S "$OUT/u1.sock" ] || { podman logs $W-bridge 2>&1 | tail -5; fail "QEMU did not start"; }
i=0; until grep -q "proof: bridge .* key none" "$OUT/bridge.log" 2>/dev/null || [ $i -ge 60 ]; do sleep 1; i=$((i + 1)); done
grep -q "proof: bridge .* key none" "$OUT/bridge.log" || { tail -20 "$OUT/bridge.log"; fail "the bridge did not start"; }

# The PIC: its UART1 on a pseudo-terminal, that on QEMU's socket.
podman run -d --name $W-pic -v "$OUT":/o:z --entrypoint sh nabaztag-v1-native -c "
  socat pty,raw,echo=0,link=/tmp/pic unix-connect:/o/u1.sock & sleep 1
  ./nabv1 --hex /o/full.hex --pic 6525 --flash-chip 081 --flash /o/sf.bin \
    --seconds 400 --slider 1 --esp-tty /tmp/pic > /o/pic.log 2>&1" >/dev/null

want() {
  python3 -c '
import sys
rgb = ["100", "010", "001", "110", "011", "101", "111", "110"]      # the page: red green blue yellow cyan magenta white orange
on, dc = "", []
for c in sys.argv[1]:
    r, g, b = rgb[int(c)]
    on += "".join("#" if x == "1" else "." for x in (r, b, g))
    dc += ["7f", "7f", "40" if c == "7" else "7f"]
print(on + "." if sys.argv[2] == "on" else " ".join(dc + ["7f"]))' "$1" "$2"
}
count() { n=$(grep -c "$1" "$2" 2>/dev/null) || true; echo "${n:-0}"; }
polls() { count 'uart: poll [0-9]* done' "$OUT/pic.log"; }
diag() { grep 'uart: leds\|uart: poll\|uart: http\|uart: tcp' "$OUT/pic.log" | tail -12; grep ' kx: \| conn: \|W (' "$OUT/bridge.log" | tail -12; }
# the PIC's LEDs against the page's colours, for the $1-th time colours come
leds_are_the_pages() {
  i=0; until [ "$(count 'uart: leds: key [0-9A-Fa-f]' "$OUT/pic.log")" -ge "$1" ] || [ $i -ge "$2" ]; do sleep 1; i=$((i + 1)); done
  [ "$(count 'uart: leds: key [0-9A-Fa-f]' "$OUT/pic.log")" -ge "$1" ] || { diag; fail "the PIC did not show colours ($OUT)"; }
  sleep 3
  PAGE=$(page)
  COLS=${PAGE%% *}
  [ "${PAGE#* }" = "pending $WANT_KIND" ] || fail "the warren holds '$PAGE', wanted pending $WANT_KIND"
  GOT=$(grep '\] leds: [#.]' "$OUT/pic.log" | tail -1 | sed -E 's/^\[[^]]*\] //')
  [ "$GOT" = "leds: $(want "$COLS" on)" ] || { grep 'leds' "$OUT/pic.log" | tail; fail "the LEDs are '$GOT', the page's colours $COLS want $(want "$COLS" on)"; }
  DC=$(grep 'leds dc:' "$OUT/pic.log" | tail -1 | sed -E 's/^\[[^]]*\] //')
  [ "$DC" = "leds dc: $(want "$COLS" dc)" ] || fail "the dot correction is '$DC', wanted $(want "$COLS" dc)"
}

echo "== 3. adoption, and the colours on the PIC's LEDs"
leds_are_the_pages 1 90
[ "$(count 'adoption v3, committed' "$OUT/bridge.log")" = 1 ] || fail "the bridge did not adopt by v3, once"
grep -q "psk: TLSv1.3, .* identity $MAC" "$OUT/bridge.log" || fail "no TLS 1.3 session on the key"
FIRST=$COLS
echo "ok adopt: adoption v3, the key pending, the poll inside TLS 1.3 on it"
echo "ok colours: the page $COLS; the PIC's $GOT, $DC"

echo "== 4. the key's state, asked inside the session"
i=0; until [ -n "$(asked)" ] || [ $i -ge 40 ]; do sleep 1; i=$((i + 1)); done
BV=$(asked)
[ -n "$BV" ] || { diag; fail "kx.jsp?s=1 was not asked while the key was pending"; }
sleep 12
grep -q "the key's state: " "$OUT/bridge.log" && { grep "the key's state: " "$OUT/bridge.log"; fail "the bridge did not take the answer to kx.jsp?s=1"; }
grep -q "the Terrier says the key is confirmed" "$OUT/bridge.log" && fail "confirmed before the owner said so"
[ "$(count 'uart: leds: key off' "$OUT/pic.log")" = 0 ] || fail "the colours went before the owner answered"
HELD=$(polls)
[ "$HELD" -ge 2 ] || { diag; fail "$HELD polls answered while the key was pending"; }
echo "ok state: asked while pending (bridge $BV) and taken; the colours stay; $HELD polls answered, held"

echo "== 5. the owner confirms"
owner_yes
i=0; until grep -q 'uart: leds: key off' "$OUT/pic.log" || [ $i -ge 40 ]; do sleep 1; i=$((i + 1)); done
grep -q 'uart: leds: key off' "$OUT/pic.log" || { diag; fail "the colours stayed after the owner confirmed ($OUT)"; }
grep -q "the Terrier says the key is confirmed" "$OUT/bridge.log" || fail "the bridge did not learn it from the Terrier"
grep -q "the key's state: " "$OUT/bridge.log" && fail "the bridge did not take the answer to kx.jsp?s=1"
T=$i
i=0; until [ "$(polls)" -ge $((HELD + 3)) ] || [ $i -ge 90 ]; do sleep 1; i=$((i + 1)); done
ANS=$(($(polls) - HELD))
[ "$ANS" -ge 3 ] || { diag; fail "$ANS polls answered after the confirmation"; }
[ "$(count 'the key was refused' "$OUT/bridge.log")" = 0 ] || fail "a handshake was refused"
echo "ok confirmed: the bridge learnt it inside its session, the colours went $T s after the owner's yes, $ANS more polls answered"

echo "== 6. the owner says the colours differ"
owner_no
leds_are_the_pages 2 120
[ "$(count 'the key was refused' "$OUT/bridge.log")" = 3 ] || { diag; fail "not three refusals before the new exchange"; }
[ "$(count 'adoption v3, committed' "$OUT/bridge.log")" = 2 ] || fail "no second exchange"
[ "$COLS" != "$FIRST" ] || fail "the same colours after a new exchange"
echo "ok rejected: three handshakes refused, a new exchange; the page $COLS; the PIC's $GOT"

[ "$(in_clear)" = 0 ] || fail "a poll went in the clear"
echo "ok clear: no poll in the clear"
if [ -z "$IMAGE" ]; then podman logs $W > "$OUT/warren.log" 2>&1 || true
else podman logs $W-core > "$OUT/core.log" 2>&1 || true; podman logs $W-web > "$OUT/web.log" 2>&1 || true; fi
AGAINST=${IMAGE:-"the proof's warren"}
echo "PASS v1-reborn-rabbit: the PIC's firmware and the bridge's image together, against $AGAINST: adopted by v3, colours $FIRST on the PIC's LEDs as on the page, the key's state asked and taken, held then answered inside TLS 1.3 PSK once confirmed, rejected then new colours $COLS, none in the clear ($OUT)"
