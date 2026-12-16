# Build environment for the Nabaztag:tag v2 ARM firmware (nabgcc fork).
# Target SoC: OKI ML67Q4051 (ARM7TDMI). Output: firmware0.0.0.13.sim ready to
# upload via the rabbit's config-mode page (no opening required).

# Debian, the one exception to the Alpine-or-Rocky rule, and pinned by digest:
# this image is the compiler of every signed release. bookworm's gcc 12.2 and
# newlib 3.3 are what `releases/README.md` rebuilds byte-identically from;
# Rocky 10 ships gcc 14.1 and newlib 4.5 (measured 2026-11-12), which make
# another binary, in a flash with 3.4 KB to spare. Nothing here runs in
# production -- only the signed image leaves. A toolchain change is a firmware
# change: done by hand, measured for size, proven in the emulator.
FROM docker.io/library/debian:bookworm@sha256:366a6da5efcceffbaa19c560a101b97b87a1a9664eeeac8bc3d24395ddbf14f3

RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      gcc-arm-none-eabi \
      libnewlib-arm-none-eabi \
      build-essential \
      g++-multilib \
      php-cli \
      python3 \
      git \
      ca-certificates \
      make \
 && rm -rf /var/lib/apt/lists/*

ARG NABGCC_COMMIT=2c05b53fe4b17506cfff6570b9f1624ff7c2cdc3
ARG MTL_LINUX_COMMIT=7e557a15373523f819e49d57e7a9c5419327b651

WORKDIR /build
# nabgcc and its mtl/mtl_linux compiler are vendored in the repo at the commits
# named above (vendor/, see vendor/README.md), so the firmware builds with no
# network and survives the upstream repositories disappearing.
COPY vendor/nabgcc /build/nabgcc

# Drop our crypto module + vendored TweetNaCl + the embedded public key.
# .c files go under src/crypto/ (compiled in via the existing src/**/*.c
# glob). Headers go under inc/ so the existing -Iinc/ resolves them from
# any source file (vinterp.c lives in src/vm/ and needs to #include them).
COPY upstream/tweetnacl/tweetnacl.c /build/nabgcc/src/crypto/tweetnacl.c
COPY crypto/nab_sig.c               /build/nabgcc/src/crypto/nab_sig.c
COPY upstream/tweetnacl/tweetnacl.h /build/nabgcc/inc/tweetnacl.h
COPY crypto/nab_sig.h               /build/nabgcc/inc/nab_sig.h
# Replaces nabgcc's stub aes128.c, whose every function was empty while
# eapol.c called it to recover a WPA2 group key. Vendored from uplg/nabgcc
# (MIT) — see the note in the file and upstream/UPLG-LICENSE.
COPY crypto/aes128.c                /build/nabgcc/src/net/aes128.c
COPY crypto/aes128.h                /build/nabgcc/inc/net/aes128.h
# WPA3-SAE's cryptography, staged OUTSIDE the nabgcc tree. The `wpa3_sae`
# step copies it in; modes without that step never compile it.
#
# It was COPY'd straight into src/net/ first, on the assumption that
# --gc-sections would drop what nothing calls and the image would be
# unchanged. It does drop it, and the image still changed: same size,
# 107 288 bytes, hash 31060c76 -> c10440d6. Linking is not that
# predictable, and `releases/README.md` promises the released image rebuilds
# byte-identically. Measured, not assumed -- which is the only reason it was
# caught before being written down as fact.
COPY crypto/p256.c crypto/p256.h crypto/sha256.c crypto/sha256.h \
     crypto/cmac.c crypto/cmac.h crypto/sae.c crypto/sae.h \
     crypto/nab_kx.c crypto/nab_kx.h crypto/nab_kx_vm.c \
     crypto/nab_tls.c crypto/nab_tls.h crypto/nab_tls_vm.c \
     crypto/nab_rng.c crypto/nab_rng.h \
     crypto/nab_pki.h crypto/nab_bn.c crypto/nab_rsa.c crypto/nab_ecdsa.c \
     crypto/nab_x509.c crypto/nab_sha384.c crypto/chachapoly.c crypto/chachapoly.h \
     crypto/nab_https_vm.c crypto/nab_mlkem.c crypto/nab_mlkem.h \
     crypto/nab_slh.c crypto/nab_slh.h crypto/nab_mem.s \
     /build/sae-crypto/
# adoption_pq (2026-12-04): mlkem-native v2.1.0, beside the tree as
# apply-mods.py looks for it; only the modes with adoption_pq compile it.
COPY vendor/mlkem-native /build/mlkem-native
COPY keys/signing_pubkey.h          /build/nabgcc/inc/signing_pubkey.h
# verify_slh (2026-12-10): the second public key (SLH-DSA-SHAKE-128s, the
# release one; the emulator builds with keys/slh_pubkey.test.h). Only the
# modes with verify_slh read it.
ARG SLH_PUBKEY=keys/slh_pubkey.h
COPY ${SLH_PUBKEY}                  /build/nabgcc/inc/slh_pubkey.h
# boot_https: the root the bootloader trusts for its warren (ISRG Root X2),
# and the warren. The emulator proof passes its own test root and host.
ARG BOOT_ANCHOR=keys/boot_anchor.der
COPY ${BOOT_ANCHOR}                 /build/keys/boot_anchor.der
ARG BOOT_HTTPS_HOST=
ARG BOOT_FLOOR=
# kx_report's wait, in seconds (empty: its default)
ARG KX_HTTPTIMEOUT=
ENV NAB_BOOT_HTTPS_HOST=$BOOT_HTTPS_HOST NAB_BOOT_FLOOR=$BOOT_FLOOR NAB_KX_HTTPTIMEOUT=$KX_HTTPTIMEOUT

# Apply our source modifications (idempotent, prints what landed).
COPY apply-mods.py /build/apply-mods.py
COPY pages/ /build/pages/
COPY boot-mods/ /build/boot-mods/

# MODE controls which mods land:
#   full    = everything (default; verify-enforced + modernized UI)
#   minimal = opcode + crypto only — bootloader HTML and httpflash stay
#             byte-identical to vanilla wpa2. This is the rescue/parachute
#             build: closest possible to what's already known to flash
#             cleanly on the maintainer's rabbit, but still ships verifySig so
#             future OTAs can verify .sim signatures.
ARG MODE=full
ENV NAB_MODE=$MODE
# The build stamp the boot URL carries. Passed in by build.sh so the stamp is
# the moment the image was built, not the moment a cached layer was. An image
# that cannot say which one it is cannot be told apart from the one it was
# meant to replace -- which is how five months of flashes went unnoticed.
ARG BUILD_MARK=
ENV NAB_BUILD_MARK=$BUILD_MARK
# Quick sanity probe before the real patch run — confirms apply-mods.py is
# the version we just shipped and the stdlib anchors are still present in
# upstream. (Helps diagnose cache hits that mask stale patch logic.)
RUN sha256sum /build/apply-mods.py /build/nabgcc/mtl/mtl_linux/src/vcomp/stdlib_core.cpp \
 && grep -c verifySig /build/nabgcc/mtl/mtl_linux/src/vcomp/stdlib_core.cpp || true
RUN python3 /build/apply-mods.py --mode "$NAB_MODE" /build/nabgcc

# Optional patches/ dir (for ad-hoc tweaks that don't belong in apply-mods.py).
COPY patches/ /patches/
RUN cd /build/nabgcc && \
    set -e; \
    if ls /patches/*.patch >/dev/null 2>&1; then \
      for p in /patches/*.patch; do \
        echo "Applying $p"; \
        git apply --check "$p"; \
        git apply "$p"; \
      done; \
    else \
      echo "no .patch files to apply"; \
    fi

# Build: bytecode bootloader → ELF → bin → .sim
RUN cd /build/nabgcc \
 && make mtl_boot \
 && make -j"$(nproc)" \
 && php utils/mkfirmware.php bin/Nab.bin bin/firmware0.0.0.13.sim \
 && arm-none-eabi-size bin/Nab.elf \
 && ls -la bin/Nab.bin bin/firmware0.0.0.13.sim

# Outputs the artifacts to a tar on stdout when run with no command.
# ONE tar stream only: the previous `tar A || tar B` form appended a second
# stream to the first one's partial output whenever an optional member was
# missing (Nab.map is written to obj/, never bin/), which made the extracting
# tar exit non-zero and killed build.sh before it could sign. Required members
# are listed outright (missing one must fail); optional ones are globbed in.
CMD ["sh", "-c", "cd /build/nabgcc/bin && exec tar -cf - Nab.bin firmware0.0.0.13.sim $(ls Nab.elf Nab.map 2>/dev/null)"]
