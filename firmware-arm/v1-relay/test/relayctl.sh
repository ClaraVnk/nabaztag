#!/bin/sh
# relay.sh's USB talk (tools/relayctl.py) against the relay's own parser
# (test/fake_usb.c: usb_task and improv_rpc of main/relay.c, on a pty, the
# radio replaced by "the password 'wrong' fails"). A name with spaces must
# arrive whole: the plain "wifi" line would cut it at the space.
#   sh firmware-arm/v1-relay/test/relayctl.sh
set -eu
cd "$(dirname "$0")/.."
podman run --rm -v "$PWD":/src:Z,ro -w /src docker.io/library/python:3.13-alpine sh -ec '
apk add -q gcc musl-dev >/dev/null
pip install -q --root-user-action=ignore pyserial==3.5 >/dev/null 2>&1
gcc -std=gnu11 -Wall -O1 -o /tmp/fake test/fake_usb.c
/tmp/fake > /tmp/pty & sleep 0.5; P=$(cat /tmp/pty)
fail=0
out=$(python3 tools/relayctl.py $P wifi "Box de Clara" "mot de passe é") || fail=1
echo "$out"
echo "$out" | grep -q "house Box de Clara (up), pass-len 15" || { echo "FAIL: name or password not whole"; fail=1; }
out=$(python3 tools/relayctl.py $P wifi "Box" "wrong") && { echo "FAIL: a refused join returned 0"; fail=1; }
echo "$out" | grep -q "could not join" || { echo "FAIL: no reason given"; fail=1; }
python3 tools/relayctl.py $P status | grep -q "^relay 0.1.0" || { echo "FAIL: status"; fail=1; }
echo "== control: the plain line would have cut the name"
printf "wifi Box de Clara x\n" | awk "{print \"sscanf %64s gives: \" \$2}"
[ $fail = 0 ] && echo PASS || { echo FAILED; exit 1; }'
