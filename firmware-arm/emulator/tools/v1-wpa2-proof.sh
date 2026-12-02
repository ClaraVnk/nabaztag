#!/bin/sh
# WPA2-PSK (CCMP) in the v1's native firmware (firmware-arm/v1-native, built
# with WPA2=1), in the v1 emulator against its WPA2 access point (v1/wpa2ap.c)
# and a Prism card with station firmware 1.7.4. PASS or FAIL.
#
#   tools/v1-wpa2-proof.sh            from firmware-arm/emulator, on a machine
#                                     with podman (the dev VM, never HAOS)
#
# The board is the PIC18F6627's (96 KB): WPA2 beside everything else does not
# fit Lazare's PIC18LF6525 (48 KB), and the script prints by how much (see
# v1-native/DESIGN.md section 10 for the table).
#
# What is run:
#   1  the handshake, DHCP, DNS, polls, a sound fetched (full-size segments)
#      and played; a group key renewed; a broadcast under the group key
#      answered before and after; the pairwise key renewed under the old
#      one; four probes (an echo request under the key: answered; the same
#      frame replayed, one with a bit flipped, one in clear: not answered);
#      the card flags every frame "undecryptable", as a card that was told
#      the host decrypts may
#   2  the passphrase is not the network's: no key, no frame, and the
#      EEPROM report says where it stopped
#   3  the card's station firmware is 1.4.2 (Lazare's, 2026-11-24): the join
#      stops at the record that does not exist
#   4  before message 1, a message 3 forged under keys of zeros (what
#      someone without the passphrase can send; the first cut of wpa.c
#      answered it and installed the attacker's key, 2026-12-02): not
#      answered; then message 2 lost on the air: message 1 is repeated
#   5  message 4 lost: the access point gives up, the card associates again
#   6  the same image, a PMK, an open network: no association
#   7  the same build with no PMK in the EEPROM, an open network: as before
#   8  built with WPA_GTK=0: the handshake and the polls, broadcasts unheard
#   9  the capture of run 1 read by aircrack-ng and tshark
#      (tools/v1-wpa2-witness/Containerfile)
#
# V1_PORT overrides the warren's port (28170).
set -eu
cd "$(dirname "$0")/.."
PORT=${V1_PORT:-28170}
OUT=$(mktemp -d)
NATIVE=$(cd ../v1-native && pwd)
PASS=carotte-et-navet
fail() { echo "FAIL: $*"; exit 1; }
need() { grep -q -- "$2" "$1" || fail "$3"; }
never() { ! grep -q -- "$2" "$1" || fail "$3"; }

podman build -q -t v1native-toolchain -f "$NATIVE/Containerfile" "$NATIVE" >/dev/null
podman build -q -t nabaztag-v1-native -f v1/Containerfile .. >/dev/null
podman build -q -t v1-wpa2-witness tools/v1-wpa2-witness >/dev/null

mkdir -p "$OUT/fw"
printf '%s\n' "$PASS" > "$OUT/fw/pass.txt"
printf '%s\n' "un-autre-secret" > "$OUT/fw/other.txt"
build() {   # build <name> <make variables>: the 6627's image, sizes in $OUT/<name>.size
  name=$1; shift
  podman run --rm -v "$NATIVE":/src:Z -w /src v1native-toolchain sh -c "make clean >/dev/null && make DEV=18f6627 $* loader app size" > "$OUT/$name.build" 2>&1 \
    || { cat "$OUT/$name.build"; fail "the firmware does not build ($name)"; }
  grep -A2 '^app-30:$' "$OUT/$name.build" | tr '\n' ' ' > "$OUT/$name.size"
  cp "$NATIVE/out/18f6627/loader.hex" "$OUT/fw/$name-loader.hex"
  cp "$NATIVE/out/18f6627/app-30.hex" "$OUT/fw/$name-app.hex"
}
image() {   # image <build> <out> [mkimage options]
  b=$1; o=$2; shift 2
  python3 "$NATIVE/mkimage.py" full --loader "$OUT/fw/$b-loader.hex" --app "$OUT/fw/$b-app.hex" \
    --key "$NATIVE/keys/test-rabbit.key" --out "$OUT/fw/$o.hex" "$@" > /dev/null
}
build plain
build nogtk WPA2=1 WPA_GTK=0
build wpa2 WPA2=1
image wpa2 wpa2 --passphrase-file "$OUT/fw/pass.txt" --ssid Terrier
image wpa2 other --passphrase-file "$OUT/fw/other.txt" --ssid Terrier
image wpa2 nopmk
image nogtk nogtk --passphrase-file "$OUT/fw/pass.txt" --ssid Terrier
# The plain build is what the other proofs run: leave the tree as they do.
podman run --rm -v "$NATIVE":/src:Z -w /src v1native-toolchain make clean >/dev/null

python3 tools/violet-vasm/v1-audi.py 16000 0.5 tools/proof.audi > /dev/null
podman run --rm --network host --name "v1warren-$PORT" -v "$PWD/tools":/t:ro,Z \
  docker.io/library/python:3.13-alpine python3 -u /t/v1_native_warren.py "$PORT" --sound /t/proof.audi \
  > "$OUT/warren.log" 2>&1 &
WARREN=$!
trap 'kill $WARREN 2>/dev/null; podman rm -f "v1warren-$PORT" >/dev/null 2>&1; rm -f tools/proof.audi' EXIT
sleep 2

emu() {     # emu <image> <log> <options>
  i=$1; l=$2; shift 2
  rm -f "$OUT/fw/v1.flash"
  podman run --rm --network host -v "$OUT/fw":/img:Z nabaztag-v1-native \
    --hex "/img/$i.hex" --pic 6627 --flash-chip 081 --flash /img/v1.flash \
    --warren 127.0.0.1 --port80 "$PORT" "$@" > "$OUT/$l.log" 2>&1 || true
}
quiet() {   # the PIC ran to the end
  never "$1" 'watchdog:' "the watchdog fired ($1)"
  never "$1" 'halted' "the PIC halted ($1)"
  never "$1" 'unknown opcode' "an opcode the emulator does not know ($1)"
}

# --- 1: everything, on one association ---------------------------------------
emu wpa2 run1 --seconds 75 --slider 2 --wpa2 "$PASS" --pcap /img/air.pcap --card-undecr \
  --ap-bcast 13 --ap-rekey 30 --ap-reauth 44 --ap-probes 52
L="$OUT/run1.log"
grep -E 'ap:|uart: (wpa|dhcp|dns|poll|sound|oki|card)|card: (RID FC(28|48|BB)|link)' "$L" | cut -c1-200
quiet "$L"
need "$L" 'ap: WPA2-PSK, CCMP, network "Terrier" (crypto self-test passed)' "the access point's own vectors fail"
need "$L" 'uart: wpa: a PMK, WPA2' "the firmware did not find its PMK"
need "$L" 'card: RID FC28 WEP flags <- 2 bytes: 91 00' "the card was not told the host encrypts and decrypts"
need "$L" 'card: RID FCBB SSN handling mode <- 2 bytes: 01 00' "the card was not told WPA is the host's"
need "$L" 'card: RID FC48 generic element <- 24 bytes: 16 00 30 14 01 00 00 0f ac 04 01 00 00 0f ac 04 01 00 00 0f ac 02 00 00' "not our RSN element"
need "$L" 'ap: the station is associated (RSN: CCMP, PSK)' "no association"
need "$L" 'ap: 4-way message 2 from the station, MIC good' "message 2's MIC is not the PMK's"
need "$L" 'ap: 4-way message 4 from the station: keys installed' "no message 4"
need "$L" 'uart: dhcp: 10.0.0.42 mask 255.255.255.0 gw 10.0.0.1 dns 10.0.0.1' "no lease under CCMP"
need "$L" 'uart: dns: p.nabaztag.com -> 10.0.0.1' "no DNS answer under CCMP"
need "$L" 'uart: poll 5 done' "fewer than five polls"
need "$OUT/warren.log" 'GET /vl/v1/snd?sn=0019DB00BEEF&i=01 HTTP/1.0' "the sound was not fetched"
need "$L" 'uart: sound: in, playing' "the sound did not come whole through CCMP"
need "$L" 'uart: oki: done' "the sound was not played"
need "$L" 'ap: group key message 2 from the station: key 2 in use' "the group key was not renewed"
[ "$(grep -c 'ap: the station answered the broadcast ARP request' "$L")" -ge 4 ] || fail "broadcasts under the group key are not heard, before or after its renewal"
need "$L" 'ap: 4-way message 1 to the station (a new pairwise key, under the old one)' "no second handshake"
[ "$(grep -c 'ap: 4-way message 4 from the station: keys installed' "$L")" -eq 2 ] || fail "the pairwise key was not renewed"
need "$L" 'ap: echo reply from the station (probe 0)' "an echo request under the key was not answered"
need "$L" 'ap: probe 3, an echo request in clear' "the probes were not sent"
need "$L" 'ap: 1 association(s), 0 refused, 2 handshake(s), 1 group rekey(s), 0 retransmission(s), 0 deauthentication(s)' "not one association, two handshakes, one group key"
need "$L" ' 0 undecryptable, 0 replayed, 0 in clear dropped, 0 wrong EAPOL MIC' "the access point refused frames of the station"
need "$L" 'echo replies 1$' "a replayed, altered or clear frame was answered"
echo "PASS 1: handshake, DHCP, DNS, polls, a sound, group key renewed, pairwise key renewed, replay/altered/clear refused"

# --- 2: not the network's passphrase -----------------------------------------
emu other run2 --seconds 50 --wpa2 "$PASS"
L="$OUT/run2.log"; quiet "$L"
need "$L" "ap: message 2's MIC is wrong: not our passphrase" "a wrong PMK was not seen as such"
need "$L" 'ap: 4-way handshake timeout: the station is deauthenticated' "the access point kept the station"
never "$L" 'uart: dhcp: discover' "the firmware sent data without a key"
never "$L" 'keys installed' "keys with a wrong PMK"
need "$L" 'eeprom: \[0F4\] <- 57' "no WPA2 line in the card report"
need "$L" 'eeprom: \[0F6\] <- 01' "the report does not say the handshake stopped after message 1"
python3 ../v1-icsp/card-report.py --log "$L" > "$OUT/report2.txt"
need "$OUT/report2.txt" 'WPA2: .*message 1 seen, no key' "card-report.py does not read the WPA2 line"
echo "PASS 2: a wrong passphrase: no key, nothing sent, reported"

# --- 3: Lazare's card as it is ------------------------------------------------
emu wpa2 run3 --seconds 50 --wpa2 "$PASS" --card-fw 1.4.2
L="$OUT/run3.log"; quiet "$L"
need "$L" 'card: RID FCBB SSN handling mode does not exist in station firmware 1.4.2' "the 1.4.2 card took the WPA record"
need "$L" 'uart: card: join error 8' "the firmware did not stop at the missing record"
need "$L" 'ap: 0 association(s)' "an association with a 1.4.2 card"
python3 ../v1-icsp/card-report.py --log "$L" > "$OUT/report3.txt"
need "$OUT/report3.txt" 'station firmware 1.4.2' "card-report.py does not show the station firmware"
echo "PASS 3: station firmware 1.4.2 refused at the join, and named in the report"

# --- 4, 5: frames lost ---------------------------------------------------------
emu wpa2 run4 --seconds 30 --wpa2 "$PASS" --ap-forge --ap-lose 1
L="$OUT/run4.log"; quiet "$L"
need "$L" 'ap: the forged message 3 was not answered' "a message 3 under a key of zeros was answered"
need "$L" 'ap: no answer, the message again (2 of 4)' "message 1 was not repeated"
need "$L" 'uart: poll 1 done' "no poll after a lost message 2"
need "$L" ' 0 deauthentication(s)' "a deauthentication for one lost frame"
emu wpa2 run5 --seconds 45 --wpa2 "$PASS" --ap-lose 2
L="$OUT/run5.log"; quiet "$L"
need "$L" 'ap: 4-way handshake timeout: the station is deauthenticated' "message 4 lost and no timeout"
need "$L" 'ap: 2 association(s), 0 refused, 1 handshake(s)' "no second association after a lost message 4"
need "$L" 'uart: poll 1 done' "no poll after a lost message 4"
echo "PASS 4, 5: a forged message 3 ignored; message 2 lost: repeated; message 4 lost: associated again"

# --- 6, 7: open networks -------------------------------------------------------
emu wpa2 run6 --seconds 25
L="$OUT/run6.log"; quiet "$L"
need "$L" 'card: privacy invoked and the network is open: no association' "a PMK and an open network: associated"
never "$L" 'uart: dhcp: discover' "data on an open network with a PMK"
emu nopmk run7 --seconds 40 --bcast-deaf
L="$OUT/run7.log"; quiet "$L"
never "$L" 'uart: wpa:' "WPA2 without a PMK"
never "$L" 'RID FC48' "an RSN element without a PMK"
need "$L" 'uart: poll 2 done' "the WPA2 build does not poll on an open network"
echo "PASS 6, 7: a PMK never talks to an open network; without a PMK the open network works as before"

# --- 8: without the group key --------------------------------------------------
emu nogtk run8 --seconds 40 --wpa2 "$PASS" --ap-bcast 13 --ap-rekey 20
L="$OUT/run8.log"; quiet "$L"
need "$L" 'ap: 4-way message 4 from the station: keys installed' "WPA_GTK=0: no handshake"
need "$L" 'ap: group key message 2 from the station' "WPA_GTK=0: the group key's handshake was not answered"
need "$L" 'uart: poll 2 done' "WPA_GTK=0: no poll"
never "$L" 'ap: the station answered the broadcast ARP request' "WPA_GTK=0 heard a broadcast"
echo "PASS 8: WPA_GTK=0: handshake and polls, broadcasts unheard"

# --- 9: the witnesses ----------------------------------------------------------
printf 'lapin\n%s\nterrier\n' "$PASS" > "$OUT/fw/words.txt"
wit() { podman run --rm -v "$OUT/fw":/w:ro,Z v1-wpa2-witness "$@"; }
wit aircrack-ng -q -a 2 -w /w/words.txt -b 02:00:5e:10:00:01 /w/air.pcap > "$OUT/aircrack.txt" 2>&1 || true
need "$OUT/aircrack.txt" "KEY FOUND! \[ $PASS \]" "aircrack-ng does not find the passphrase from the PIC's message 2"
wit tshark -r /w/air.pcap -o wlan.enable_decryption:TRUE -o "uat:80211_keys:\"wpa-pwd\",\"$PASS:Terrier\"" \
  -Y 'http.request || dhcp || icmp || arp' -T fields -e frame.number -e wlan.sa -e _ws.col.Info > "$OUT/tshark.txt" 2>&1 || true
GETS=$(grep -c 'GET /vl/FR/p3.jsp' "$OUT/tshark.txt" || true)
[ "$GETS" -ge 5 ] || { tail -20 "$OUT/tshark.txt"; fail "tshark decrypts $GETS polls of the PIC's frames, not five"; }
need "$OUT/tshark.txt" 'DHCP Discover' "tshark does not decrypt the PIC's DHCP discover"
need "$OUT/tshark.txt" 'Echo (ping) reply' "tshark does not decrypt the PIC's echo reply"
echo "PASS 9: aircrack-ng finds the passphrase; tshark decrypts $GETS polls, the DHCP exchange, the echo"

echo "PASS v1-wpa2 (PIC18F6627):"
echo "  without WPA2:       $(cat "$OUT/plain.size")"
echo "  WPA2:               $(cat "$OUT/wpa2.size")"
echo "  WPA2, no group key: $(cat "$OUT/nogtk.size")"
echo "  ($OUT)"
