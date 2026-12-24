#!/usr/bin/env python3
"""The emulator's MOD_STEPS for a firmware mode: the mode's steps that the
emulator builds (run.sh's list), in the mode's order.

    python3 tools/emu-steps.py naboot-1.0.0.3
    podman build -f firmware-arm/emulator/Containerfile \\
        --build-arg MOD_STEPS=$(python3 firmware-arm/emulator/tools/emu-steps.py naboot-1.0.0.3) -t emu-1003 .

The emulator cannot take every step of a release (size work, linker and page
steps only make sense for an image); the network, crypto and VM steps it
does take are the ones that decide how a rabbit of that version behaves.
2026-11-13: done by hand for 1.0.0.3 to prove its update to 1.2.0.0.
"""
import re
import sys
from pathlib import Path

here = Path(__file__).resolve().parent
mods = (here / "../../apply-mods.py").read_text()
run = (here / "../run.sh").read_text()
emu = re.search(r"^STEPS=(\S+)", run, re.M).group(1).split(",")
# The two flash levers (2026-11-19): not in run.sh's default list, but the
# emulator's Makefile reads them off the patched tree (tls_chacha_only
# compiles AES-GCM out, opt_size_crypto puts the crypto objects at -Os), so a
# mode that carries them is emulated with them. Without this the emulator of
# naboot-1.2.1.0-lean-tel bound its session on a suite the image no longer
# offers.
emu += ["opt_size_crypto", "tls_chacha_only"]
# wifi_diag (2026-11-19): its opcode must exist in the emulator's VM, or the
# image's bootloader, which calls wifiDiag, stops where it writes its line.
emu += ["wifi_diag"]
# Every step that adds a core opcode, in the mode's own order: opcodes are
# numbered as they come (add_core_opcode), so one missing before wifi_diag
# gave wifiDiag another number in the emulator than in the image -- the
# image's bootloader then called the wrong opcode (2026-11-19). tls_certs
# adds them; boot_https goes with it (RUNBOOK §4 already added both by hand).
emu += ["tls_certs", "boot_https"]
# usb_watch (2026-11-20): vm_main.c stands in for the USB host controller.
emu += ["usb_watch"]
# config_boot (2026-11-22): counters.c holds its mark and vm_main.c takes its
# reset (reason 6); without it the triple-press proof of naboot-1.2.1.3 saw a
# station where the rabbit should be its own access point.
emu += ["config_boot"]
# adoption_pq (2026-12-04): kxEncap, after config_boot as in the image.
emu += ["adoption_pq"]
# verify_slh (2026-12-10): the VM's verifySig takes Ed25519 + SLH-DSA, as
# the image's does (the Makefile compiles the tree's nab_sig.c and nab_slh.c).
emu += ["verify_slh"]
# psk_dhe, no_rsa (2026-12-13): defines in the tree's nab_tls.h and
# nab_pki.h, which the emulator includes before ../crypto's, so its XMPP
# session offers psk_dhe_ke as the image's does.
emu += ["psk_dhe", "no_rsa"]
# tweetnacl_small_consts (2026-12-15): the emulator compiles the tree's
# tweetnacl.c, so its key exchange and its verifySig run the rewritten
# constants. Not small_mem nor poly_arm: ARM assembly and an ARM-state
# attribute, which a host build cannot see (tests/arm-mem.sh, arm-crypto.sh).
emu += ["tweetnacl_small_consts"]
# rate_tables (2026-12-15): the emulator compiles the tree's ieee80211.c, so
# its association runs the tables. Not shared_zero32 nor aes_one_schedule:
# nab_tls.c, cmac.c and aes128.c come from ../crypto here (tests/Makefile's
# space-crypto runs the suites on those).
emu += ["rate_tables"]
# rate_12_18 (2026-12-16): which rate the radio is handed; the emulator
# counts them (vap_stats.tx_at_rate, expect-tx-rate).
emu += ["rate_12_18"]
# kx_commit (2026-12-20): kxEncap and kxFinish take the commitment and its
# reveal in the VM, as in the image.
emu += ["kx_commit"]
# verify_inplace (2026-12-20): the tree's tweetnacl.c, nab_sig.c and
# vinterp.c, so the VM's verifySig allocates no scratch, as the image's.
emu += ["verify_inplace"]
# vm_verify (2026-12-24): the VM checks a runtime before loading it. mtl_opt
# is not here: it rewrites the image's bootloader, which the emulator lifts
# from the Nab.elf (bootbc.py), so it is tested through the image.
emu += ["vm_verify"]
# --tree (2026-12-15): for an emulator built with NAB_EMU_TREE, which takes
# our crypto from the patched tree: the steps that rewrite those files, and
# the two only an ARM build sees (Containerfile.arm). Without the flag the
# list is the one every image before was built from.
if "--tree" in sys.argv:
    sys.argv.remove("--tree")
    emu += ["small_mem", "poly_arm", "shared_zero32", "aes_one_schedule"]
mode = sys.argv[1] if len(sys.argv) > 1 else sys.exit(__doc__)
m = re.search(r'"%s":\s*"([^"]+)"' % re.escape(mode), mods)
if not m:
    sys.exit(f"no mode {mode!r} in apply-mods.py")
print(",".join(s for s in m.group(1).split(",") if s in emu))
