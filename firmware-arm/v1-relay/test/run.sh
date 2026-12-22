#!/bin/sh
# The relay's rules on the host (test/guard_test.c), the gates of the
# rabbit's set-up (test/setup_test.c) and the light of each board
# (test/panel_test.c), in an Alpine container with the sanitizers on: no
# ESP32 needed. The set-up itself against Violet's
# firmware: ../emulator/tools/v1-relay-setup-proof.sh.
#   sh firmware-arm/v1-relay/test/run.sh
set -eu
cd "$(dirname "$0")/.."
podman run --rm -v "$PWD":/src:Z,ro -w /src docker.io/library/alpine:3.23 sh -ec '
apk add -q gcc musl-dev >/dev/null
gcc -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=undefined -fno-sanitize-recover \
    -o /tmp/guard_test test/guard_test.c main/guard.c main/dnsmsg.c
/tmp/guard_test
gcc -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=undefined -fno-sanitize-recover \
    -o /tmp/setup_test test/setup_test.c main/ibss.c main/v1setup.c
/tmp/setup_test
# The light, for each board: its blinks against the ones relay.c had, its
# pins, its words; and a blink moved by a tick must be caught.
for b in "" -DBOARD_XIAO; do
  gcc -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=undefined -fno-sanitize-recover $b \
      -o /tmp/panel_test test/panel_test.c main/panel.c main/page.c
  /tmp/panel_test
done
gcc -std=c11 -Wall -Wextra -O1 -DPANEL_CONTROL -o /tmp/panel_ctl test/panel_test.c main/panel.c main/page.c
if /tmp/panel_ctl >/tmp/ctl.log; then echo "CONTROL FAILED: a blink a tick late passed"; exit 1; fi
echo "control OK: a slow blink a tick late is caught ($(grep -c ^FAIL /tmp/ctl.log) check)"
echo "== control: a relay that routes everything must fail the tests"
gcc -std=c11 -Wall -Wextra -O1 -DGUARD_CONTROL_OPEN -o /tmp/guard_open \
    test/guard_test.c main/guard.c main/dnsmsg.c 2>/dev/null
if /tmp/guard_open >/tmp/open.log; then echo "CONTROL FAILED: the tests passed an open relay"; exit 1; fi
echo "control OK: $(grep -c ^FAIL /tmp/open.log) route checks caught it"'
