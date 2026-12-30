#!/bin/sh
# c3.sh's USB talk (c3ctl.py) against the relay's own parser
# (fake_relay_usb.c: usb_task and improv_rpc of ../v1-relay/main/relay.c, on a pty, the
# radio replaced by "the password 'wrong' fails"). A name with spaces must
# arrive whole: the plain "wifi" line would cut it at the space.
#   sh firmware-arm/v1-c3/test-usb.sh
set -eu
cd "$(dirname "$0")"
podman run --rm -v "$PWD":/src:Z,ro -w /src docker.io/library/python:3.13-alpine sh -ec '
apk add -q gcc musl-dev >/dev/null
pip install -q --root-user-action=ignore pyserial==3.5 >/dev/null 2>&1
gcc -std=gnu11 -Wall -O1 -o /tmp/fake fake_relay_usb.c
/tmp/fake > /tmp/pty & sleep 0.5; P=$(cat /tmp/pty)
fail=0
out=$(python3 c3ctl.py $P wifi "Box de Clara" "mot de passe é") || fail=1
echo "$out"
echo "$out" | grep -q "house Box de Clara (up).*pass-len 15" || { echo "FAIL: name or password not whole"; fail=1; }
out=$(python3 c3ctl.py $P wifi "Box" "wrong") && { echo "FAIL: a refused join returned 0"; fail=1; }
echo "$out" | grep -q "could not join" || { echo "FAIL: no reason given"; fail=1; }
python3 c3ctl.py $P status | grep -q "^relay 0.3.0" || { echo "FAIL: status"; fail=1; }
out=$(python3 c3ctl.py $P rabbit) || { echo "FAIL: rabbit did not end done"; fail=1; }
echo "$out"
[ "$(echo "$out" | grep -c "^rabbit")" = 4 ] || { echo "FAIL: the rabbit telemetry is not whole, or has the log noise in it"; fail=1; }
echo "== the option: the rabbit'"'"'s cell on WPA2 for a v2, and back"
python3 c3ctl.py $P cell wpa2 "carotte-8" | grep -q "on WPA2 (a Nabaztag:tag" || { echo "FAIL: cell wpa2"; fail=1; }
python3 c3ctl.py $P cell wpa2 "court" | grep -q "nothing changed" || { echo "FAIL: a short key was taken"; fail=1; }
python3 c3ctl.py $P cell open | grep -q "cell open (a Nabaztag v1" || { echo "FAIL: cell open"; fail=1; }
echo "== a relay that has just started: status waits for the house, and says so"
/tmp/fake 5 > /tmp/pty2 & sleep 0.5; P2=$(cat /tmp/pty2)
out=$(python3 c3ctl.py $P2 wifi "Box" "ok"); echo "$out"
echo "$out" | grep -q "still joining the house: waiting" || { echo "FAIL: no word of the wait"; fail=1; }
echo "$out" | tail -1 | grep -q "house Box (up).*(1 address)" || { echo "FAIL: status answered the young relay (down)"; fail=1; }
echo "== a XIAO, which has no light: its status line says the state in words, and status still waits"
RELAY_TAIL=", no light on a xiao: house joined, no rabbit" /tmp/fake 5 > /tmp/pty3 & sleep 0.5; P3=$(cat /tmp/pty3)
out=$(python3 c3ctl.py $P3 wifi "Box" "ok"); echo "$out"
echo "$out" | grep -q "still joining the house: waiting" || { echo "FAIL: no word of the wait (xiao)"; fail=1; }
echo "$out" | tail -1 | grep -q "house Box (up).*(1 address).*no light on a xiao: house joined, no rabbit$" || { echo "FAIL: the state in words did not come whole"; fail=1; }
echo "== control: the plain line would have cut the name"
printf "wifi Box de Clara x\n" | awk "{print \"sscanf %64s gives: \" \$2}"
[ $fail = 0 ] && echo PASS || { echo FAILED; exit 1; }'
