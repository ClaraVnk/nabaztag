#!/bin/sh
# The relay's rules on the host (test/guard_test.c), in an Alpine container
# with the sanitizers on: no ESP32 needed.
#   sh firmware-arm/v1-relay/test/run.sh
set -eu
cd "$(dirname "$0")/.."
podman run --rm -v "$PWD":/src:Z,ro -w /src docker.io/library/alpine:3.23 sh -ec '
apk add -q gcc musl-dev >/dev/null
gcc -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=undefined -fno-sanitize-recover \
    -o /tmp/guard_test test/guard_test.c main/guard.c main/dnsmsg.c
/tmp/guard_test
echo "== control: a relay that routes everything must fail the tests"
gcc -std=c11 -Wall -Wextra -O1 -DGUARD_CONTROL_OPEN -o /tmp/guard_open \
    test/guard_test.c main/guard.c main/dnsmsg.c 2>/dev/null
if /tmp/guard_open >/tmp/open.log; then echo "CONTROL FAILED: the tests passed an open relay"; exit 1; fi
echo "control OK: $(grep -c ^FAIL /tmp/open.log) route checks caught it"'
