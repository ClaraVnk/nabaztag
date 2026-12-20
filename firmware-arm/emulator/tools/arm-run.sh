#!/bin/sh
# Runs an ARM-built emulator under qemu-arm (Containerfile.arm's
# NAB_EMU_RUN), as a child and not by exec. The proof tools start the
# emulator as the last command of a container's shell, which execs it: it
# is then process 1, and a process 1 that crashes is not killed by the
# signal qemu-arm raises on itself. The BREAK_MEM control crashes at once
# and sat there until stopped by hand, twice (2026-12-15). As a child it
# dies, and this script hands back its status.
ulimit -c 0
qemu-arm "$@"
exit $?
