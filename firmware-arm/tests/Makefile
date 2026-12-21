# The crypto half of the WPA2 fix, tested on a build machine.
#
# eapol.c cannot be compiled off the rabbit — it reaches into the RT2501
# driver, the 802.11 state machine and the debug UART — so the group-key path
# was historically only testable by flashing a rabbit and hoping. Everything
# under test here touches nothing but bytes, so it runs anywhere, including in
# CI, and under the sanitizers.
#
#   make           vectors, then every suite, with ASan and UBSan
#   make vectors   regenerate vectors.h (needs python + cryptography)
#   make arm       prove it still cross-compiles for the ARM7TDMI

CC      ?= cc
CFLAGS  ?= -O1 -g -std=c99 -Wall -Wextra -Werror -pedantic
# Third-party TweetNaCl's own flags (it does not survive our warning policy):
# -O1 as the firmware's, TNFLAGS="-Os -g -std=c99 -w" for a run at the level
# opt_size_crypto compiles it at (2026-11-19).
TNFLAGS ?= -O1 -g -std=c99 -w
SAN     ?= -fsanitize=address,undefined -fno-omit-frame-pointer
INC     := -I. -I../crypto -Inet
# Where the suites take our crypto sources. `make space-crypto` leaves in
# /tmp/nab-space-crypto the files as naboot-1.2.1.8-space compiles them
# (shared_zero32, aes_one_schedule); `make CRYPTO=/tmp/nab-space-crypto`
# then runs every suite on those.
CRYPTO  ?= ../crypto
# After share_sbox and aes_one_schedule cmac.c takes its S-box and its key
# schedule from aes128.c.
CMAC_AES := $(if $(filter ../crypto,$(CRYPTO)),,$(CRYPTO)/aes128.c)
SRC     := $(CRYPTO)/aes128.c
# Defined before any rule that uses it: a prerequisite list is
# expanded when the rule is read, not when it runs.
CRYPTO_H := net/aes128.h net/p256.h net/sha256.h net/cmac.h net/sae.h net/nab_kx.h net/nab_tls.h net/nab_rng.h net/nab_pki.h net/chachapoly.h net/nab_mlkem.h

comma := ,
ARM_CC  ?= arm-none-eabi-gcc
ARM_FLAGS ?= -O2 -mcpu=arm7tdmi -std=c99 -Wall -Wextra -Werror

.PHONY: all vectors clean arm sign_open verify-inplace tn-consts space-crypto aes-one rate-tables rate-12-18 kx kx-commit tls tls-interop tls-interop-dhe tls-interop-chacha vm_strcmp wdt_order rng pki chachapoly tls-cert
# `all` must stay the default goal. The rules below used to come first,
# which made the staging file the default target: `make` then built that
# one file, ran not a single suite, and exited 0. The ARM step noticed
# only because net/*.h was never created.
.DEFAULT_GOAL := all
# The shipped tweetnacl is upstream + apply-mods' `sign_open_alias`, so the
# test has to be built against the patched copy, not against upstream: the
# whole point is the one-buffer call, and upstream fails it.
# TN_EXTRA=,tweetnacl_small_consts (the leading comma is the list's) runs
# every suite that links TweetNaCl on the file that step leaves, as
# naboot-1.2.1.8-space builds it; `tn-consts` compares the two builds.
TN_EXTRA ?=
TN_DIR := /tmp/nab-tn$(subst $(comma),-,$(TN_EXTRA))
$(TN_DIR)/tweetnacl.c: ../upstream/tweetnacl/tweetnacl.c ../apply-mods.py
	@mkdir -p $(TN_DIR)/src/crypto
	@# apply-mods.py checks it is looking at a nabgcc tree; this stub is
	@# enough for a step that only touches src/crypto/tweetnacl.c.
	@touch $(TN_DIR)/Makefile
	@cp ../upstream/tweetnacl/tweetnacl.c $(TN_DIR)/src/crypto/tweetnacl.c
	@cp ../upstream/tweetnacl/tweetnacl.h $(TN_DIR)/
	@python3 ../apply-mods.py --steps sign_open_alias$(TN_EXTRA) $(TN_DIR) >/dev/null
	@cp $(TN_DIR)/src/crypto/tweetnacl.c $(TN_DIR)/tweetnacl.c

# Third-party code does not get our warning policy -- upstream tweetnacl does
# not survive -Wextra -Werror -pedantic, and the firmware does not build it
# that way either. The sanitizers still apply: those are what matter here.
sign_open: $(TN_DIR)/tweetnacl.c
	@echo "== crypto_sign_open called with one buffer, as nab_sig.c calls it"
	@$(CC) $(TNFLAGS) $(SAN) -I$(TN_DIR) -c -o /tmp/tn.o $(TN_DIR)/tweetnacl.c
	@$(CC) $(CFLAGS) $(SAN) -I$(TN_DIR) -o /tmp/t_sign_open \
		test_sign_open.c /tmp/tn.o && /tmp/t_sign_open

# verify_inplace (2026-12-20): Ed25519 over the image where it lies, against
# crypto_sign_open, on the tweetnacl.c the step leaves.
verify-inplace: ../upstream/tweetnacl/tweetnacl.c ../apply-mods.py
	@echo "== nab_sign_verify_inplace against crypto_sign_open"
	@mkdir -p /tmp/nab-tnvi/src/crypto /tmp/nab-tnvi/src/vm && touch /tmp/nab-tnvi/Makefile
	@cp ../upstream/tweetnacl/tweetnacl.c /tmp/nab-tnvi/src/crypto/
	@cp ../crypto/nab_sig.c /tmp/nab-tnvi/src/crypto/
	@printf '            int32_t scratch=VMALLOCBIN(VSIZEBIN(payload)+64);\n            if (scratch>=0)\n (void*)VSTARTBIN(scratch));\n' > /tmp/nab-tnvi/src/vm/vinterp.c
	@python3 ../apply-mods.py --steps sign_open_alias,verify_wdt,x25519_wdt$(TN_EXTRA),verify_inplace /tmp/nab-tnvi >/dev/null
	@printf 'void nab_verify_tick(void) {}\n' > /tmp/nab-tnvi/tick.c
	@$(CC) $(TNFLAGS) $(SAN) -I../upstream/tweetnacl -c -o /tmp/tnvi.o /tmp/nab-tnvi/src/crypto/tweetnacl.c
	@$(CC) $(CFLAGS) $(SAN) -I../upstream/tweetnacl -o /tmp/t_verify_inplace test_verify_inplace.c /tmp/tnvi.o /tmp/nab-tnvi/tick.c && /tmp/t_verify_inplace

all: verify-inplace

# tweetnacl_small_consts (2026-12-15): the field constants as 16-bit limbs.
# The reference is upstream with the steps every image has; the other build
# is the same with the step, its symbols prefixed small_ so both link
# together (test_tn_consts.c). A fresh copy of upstream each time.
tn-consts: ../upstream/tweetnacl/tweetnacl.c ../apply-mods.py
	@echo "== tweetnacl_small_consts against the TweetNaCl it rewrites"
	@for d in ref small; do mkdir -p /tmp/nab-tnc-$$d/src/crypto && touch /tmp/nab-tnc-$$d/Makefile \
	  && cp ../upstream/tweetnacl/tweetnacl.c /tmp/nab-tnc-$$d/src/crypto/ || exit 1; done
	@python3 ../apply-mods.py --steps sign_open_alias,verify_wdt,x25519_wdt /tmp/nab-tnc-ref >/dev/null
	@python3 ../apply-mods.py --steps sign_open_alias,verify_wdt,x25519_wdt,tweetnacl_small_consts /tmp/nab-tnc-small >/dev/null
	@$(CC) $(TNFLAGS) $(SAN) -I../upstream/tweetnacl -c -o /tmp/tnc_ref.o /tmp/nab-tnc-ref/src/crypto/tweetnacl.c
	@$(CC) $(TNFLAGS) $(SAN) -I../upstream/tweetnacl -c -o /tmp/tnc_small.o /tmp/nab-tnc-small/src/crypto/tweetnacl.c
	@objcopy $$(nm /tmp/tnc_small.o | awk '$$2 == "T" {printf "--redefine-sym %s=small_%s ", $$3, $$3}') /tmp/tnc_small.o
	@$(CC) $(CFLAGS) $(SAN) -I../upstream/tweetnacl -o /tmp/t_tn_consts test_tn_consts.c /tmp/tnc_ref.o /tmp/tnc_small.o && /tmp/t_tn_consts

# The lean-wpa3-slim steps that touch C, tested the way they land in the
# tree: apply-mods.py is run on a stub tree holding copies of the files it
# edits, and the tests compile what came out. uart_fmt and sbox need nothing
# but this repository; md5 edits nabgcc's src/net/hash.c, so it wants a
# checkout (make md5 NABGCC=/path/to/nabgcc) and the emulator container has
# one. The control runs first in each: the pristine file must pass too.
SLIM_DIR := /tmp/nab-slim
NABGCC ?=

uart_fmt:
	@echo "== the console formatters, against the sprintf they replace"
	@mkdir -p $(SLIM_DIR)
	@python3 -c 'import importlib.util as u; s=u.spec_from_file_location("am","../apply-mods.py"); m=u.module_from_spec(s); s.loader.exec_module(m); open("$(SLIM_DIR)/uart_fmt.inc","w").write(m._UART_FMT_C)'
	@$(CC) $(CFLAGS) $(SAN) -I$(SLIM_DIR) -o /tmp/t_uart_fmt test_uart_fmt.c && /tmp/t_uart_fmt

sbox: $(CRYPTO_H)
	@echo "== cmac.c on aes128.c's S-box: FIPS-197, RFC 3394, CMAC and BIP again"
	@rm -rf $(SLIM_DIR)/sbox && mkdir -p $(SLIM_DIR)/sbox/src/net && touch $(SLIM_DIR)/sbox/Makefile
	@cp $(addprefix ../crypto/,aes128.c cmac.c) $(SLIM_DIR)/sbox/src/net/
	@python3 ../apply-mods.py --steps share_sbox $(SLIM_DIR)/sbox >/dev/null
	@$(CC) $(CFLAGS) $(SAN) $(INC) -o /tmp/t_aes_shared test_aes.c $(SLIM_DIR)/sbox/src/net/aes128.c && /tmp/t_aes_shared
	@$(CC) $(CFLAGS) $(SAN) $(INC) -o /tmp/t_cmac_shared test_cmac.c $(SLIM_DIR)/sbox/src/net/cmac.c $(SLIM_DIR)/sbox/src/net/aes128.c && /tmp/t_cmac_shared

md5:
	@test -n "$(NABGCC)" || { echo "make md5 NABGCC=/path/to/nabgcc (it edits src/net/hash.c)"; exit 2; }
	@echo "== MD5 and HMAC-MD5, pristine hash.c (control)"
	@$(CC) $(CFLAGS) $(SAN) -Wno-unused-function -I$(NABGCC)/inc -DHASH_C='"$(NABGCC)/src/net/hash.c"' -o /tmp/t_md5_control test_md5.c && /tmp/t_md5_control
	@rm -rf $(SLIM_DIR)/md5 && mkdir -p $(SLIM_DIR)/md5/src/net && touch $(SLIM_DIR)/md5/Makefile
	@cp $(NABGCC)/src/net/hash.c $(SLIM_DIR)/md5/src/net/
	@python3 ../apply-mods.py --steps md5_compact $(SLIM_DIR)/md5 >/dev/null
	@echo "== MD5 and HMAC-MD5, hash.c after md5_compact"
	@$(CC) $(CFLAGS) $(SAN) -Wno-unused-function -I$(NABGCC)/inc -DHASH_C='"$(SLIM_DIR)/md5/src/net/hash.c"' -o /tmp/t_md5 test_md5.c && /tmp/t_md5

slim: uart_fmt sbox md5

# naboot-1.2.1.8-space's steps on our own files (2026-12-15). A fresh copy
# each time; ieee80211.c is not here, so shared_zero32 does nab_tls.c alone.
SPACE_DIR := /tmp/nab-space-crypto
space-crypto:
	@echo "== crypto/ as naboot-1.2.1.8-space compiles it, in $(SPACE_DIR)"
	@mkdir -p $(SPACE_DIR)/src/net && touch $(SPACE_DIR)/Makefile
	@cp $(wildcard ../crypto/*.c) $(SPACE_DIR)/src/net/
	@python3 ../apply-mods.py --steps share_sbox,shared_zero32,aes_one_schedule $(SPACE_DIR) | sed 's/^/   /'
	@cp $(SPACE_DIR)/src/net/*.c $(SPACE_DIR)/

# aes_one_schedule: aes128.c and cmac.c after the step against the same two
# before it, linked together (the old ones prefixed old_), FIPS-197 both
# ways and random blocks (test_aes_one.c).
aes-one: $(CRYPTO_H)
	@echo "== aes_one_schedule against the AES it rewrites"
	@for d in old new; do mkdir -p /tmp/nab-aes-$$d/src/net && touch /tmp/nab-aes-$$d/Makefile \
	  && cp $(addprefix ../crypto/,aes128.c cmac.c) /tmp/nab-aes-$$d/src/net/ || exit 1; done
	@python3 ../apply-mods.py --steps share_sbox /tmp/nab-aes-old >/dev/null
	@python3 ../apply-mods.py --steps share_sbox,aes_one_schedule /tmp/nab-aes-new >/dev/null
	@for d in old new; do for f in aes128 cmac; do \
	  $(CC) $(CFLAGS) $(SAN) $(INC) -c -o /tmp/aes1_$${d}_$$f.o /tmp/nab-aes-$$d/src/net/$$f.c || exit 1; done; done
	@for f in aes128 cmac; do objcopy $$(nm /tmp/aes1_old_$$f.o | awk '$$NF ~ /^(__odr_asan\.)?(aes|rsn|bip)/ {n = $$NF; sub(/(aes|rsn|bip)/, "old_&", n); printf "--redefine-sym %s=%s ", $$NF, n}') /tmp/aes1_old_$$f.o || exit 1; done
	@$(CC) $(CFLAGS) $(SAN) $(INC) -o /tmp/t_aes_one test_aes_one.c /tmp/aes1_old_aes128.o /tmp/aes1_old_cmac.o \
		/tmp/aes1_new_aes128.o /tmp/aes1_new_cmac.o && /tmp/t_aes_one

# rate_tables: ieee80211.c's four rate functions, cut out of the vendored
# file before and after the step, on every mask and every rate
# (test_rate_tables.c). The radio must be handed the same bytes.
rate-tables:
	@echo "== rate_tables against the switch statements it replaces"
	@mkdir -p /tmp/nab-rate/src/net /tmp/nab-rate/inc/usb && touch /tmp/nab-rate/Makefile
	@cp ../vendor/nabgcc/src/net/ieee80211.c /tmp/nab-rate/src/net/ && cp ../vendor/nabgcc/inc/usb/rt2501usb.h /tmp/nab-rate/inc/usb/
	@tr -d '\r' < /tmp/nab-rate/src/net/ieee80211.c | sed -n '/^static uint16_t ieee80211_rate_to_mask/,/^static uint8_t ieee80211_crypt_to_rt2501cipher/p' | sed '$$d' > /tmp/nab-rate/old.inc
	@python3 ../apply-mods.py --steps rate_tables /tmp/nab-rate >/dev/null
	@tr -d '\r' < /tmp/nab-rate/src/net/ieee80211.c | sed -n '/^\/\* rate_tables (apply-mods.py/,/^static uint8_t ieee80211_crypt_to_rt2501cipher/p' | sed '$$d' > /tmp/nab-rate/new.inc
	@cat ../vendor/nabgcc/inc/usb/rt2501usb.h ../vendor/nabgcc/inc/usb/rt2501usb_hw.h | tr -d '\r' | grep -E '^#define[[:space:]]+(IEEE80211_RATEMASK|RT2501_RATEMASK|RT2501_RATE)_[0-9_]+[[:space:]]' > /tmp/nab-rate/defs.h
	@test -s /tmp/nab-rate/old.inc && test -s /tmp/nab-rate/new.inc && test $$(wc -l < /tmp/nab-rate/defs.h) -eq 36
	@$(CC) $(CFLAGS) $(SAN) -I/tmp/nab-rate -o /tmp/t_rate_tables test_rate_tables.c && /tmp/t_rate_tables

# rate_12_18 (2026-12-16): 12 and 18 Mb/s get their own RT2501 rate, on
# the switch (rate_12_18 alone) and on rate_tables' table; every other mask,
# rate and function must stay as before (test_rate_tables.c -DRATE_12_18).
rate-12-18:
	@for steps in rate_12_18 rate_tables,rate_12_18; do \
	  echo "== $$steps against the switch statements"; \
	  rm -rf /tmp/nab-r1218 && mkdir -p /tmp/nab-r1218/src/net /tmp/nab-r1218/inc/usb && touch /tmp/nab-r1218/Makefile; \
	  cp ../vendor/nabgcc/src/net/ieee80211.c /tmp/nab-r1218/src/net/ && cp ../vendor/nabgcc/inc/usb/rt2501usb.h /tmp/nab-r1218/inc/usb/; \
	  tr -d '\r' < /tmp/nab-r1218/src/net/ieee80211.c | sed -n '/^static uint16_t ieee80211_rate_to_mask/,/^static uint8_t ieee80211_crypt_to_rt2501cipher/p' | sed '$$d' > /tmp/nab-r1218/old.inc; \
	  python3 ../apply-mods.py --steps $$steps /tmp/nab-r1218 >/dev/null || exit 1; \
	  tr -d '\r' < /tmp/nab-r1218/src/net/ieee80211.c | sed -n '/^\(\/\* rate_tables (apply-mods.py\|static uint16_t ieee80211_rate_to_mask\)/,/^static uint8_t ieee80211_crypt_to_rt2501cipher/p' | sed '$$d' > /tmp/nab-r1218/new.inc; \
	  cat ../vendor/nabgcc/inc/usb/rt2501usb.h ../vendor/nabgcc/inc/usb/rt2501usb_hw.h | tr -d '\r' | grep -E '^#define[[:space:]]+(IEEE80211_RATEMASK|RT2501_RATEMASK|RT2501_RATE)_[0-9_]+[[:space:]]' > /tmp/nab-r1218/defs.h; \
	  $(CC) $(CFLAGS) $(SAN) -DRATE_12_18 -I/tmp/nab-r1218 -o /tmp/t_r1218 test_rate_tables.c && /tmp/t_r1218 || exit 1; \
	done; rm -rf /tmp/nab-r1218 /tmp/t_r1218

# The adoption key exchange: TweetNaCl's X25519 patched as the firmware
# builds it (sign_open_alias, verify_wdt, x25519_wdt -- the last two call
# nab_verify_tick, which test_kx.c counts) under nab_kx.c, against OpenSSL
# via vectors_kx.py.
TNKX_DIR := /tmp/nab-tn-kx$(subst $(comma),-,$(TN_EXTRA))
$(TNKX_DIR)/tweetnacl.c: ../upstream/tweetnacl/tweetnacl.c ../apply-mods.py
	@mkdir -p $(TNKX_DIR)/src/crypto
	@touch $(TNKX_DIR)/Makefile
	@cp ../upstream/tweetnacl/tweetnacl.c $(TNKX_DIR)/src/crypto/tweetnacl.c
	@cp ../upstream/tweetnacl/tweetnacl.h $(TNKX_DIR)/
	@python3 ../apply-mods.py --steps sign_open_alias,verify_wdt,x25519_wdt$(TN_EXTRA) $(TNKX_DIR) >/dev/null
	@cp $(TNKX_DIR)/src/crypto/tweetnacl.c $(TNKX_DIR)/tweetnacl.c

kx: $(TNKX_DIR)/tweetnacl.c $(CRYPTO_H)
	@echo "== the adoption key exchange, against OpenSSL"
	@$(CC) $(TNFLAGS) $(SAN) -I$(TNKX_DIR) -c -o /tmp/tn_kx.o $(TNKX_DIR)/tweetnacl.c
	@$(CC) $(CFLAGS) $(SAN) $(INC) -I$(TNKX_DIR) -o /tmp/t_kx test_kx.c \
		$(CRYPTO)/nab_kx.c $(CRYPTO)/sha256.c /tmp/tn_kx.o && /tmp/t_kx

# The hybrid exchange (adoption_pq, 2026-12-04): mlkem-native's
# encapsulation in nab_mlkem.c and nab_kx_derive_hybrid, against OpenSSL's
# ML-KEM-768 and HKDF (vectors_kx_pq.py).
kx-pq: $(TNKX_DIR)/tweetnacl.c $(CRYPTO_H)
	@echo "== the hybrid adoption exchange, against OpenSSL"
	@python3 vectors_kx_pq.py > /tmp/vectors_kx_pq.h
	@$(CC) $(TNFLAGS) $(SAN) -I$(TNKX_DIR) -c -o /tmp/tn_kxpq.o $(TNKX_DIR)/tweetnacl.c
	@$(CC) $(CFLAGS) $(SAN) $(INC) -I$(TNKX_DIR) -I/tmp -I../vendor/mlkem-native -I../crypto/mlk-host -DNAB_KX_PQ \
		-DVEC='"../tools/cost/mlkem"' -o /tmp/t_kx_pq test_kx_pq.c $(CRYPTO)/nab_mlkem.c \
		$(CRYPTO)/nab_kx.c $(CRYPTO)/nab_kx_vm.c $(CRYPTO)/sha256.c /tmp/tn_kxpq.o && /tmp/t_kx_pq

# kx_commit (2026-12-20): the same file with adoption v3's commit-then-reveal.
kx-commit: $(TNKX_DIR)/tweetnacl.c $(CRYPTO_H)
	@echo "== adoption v3, commit-then-reveal, against OpenSSL"
	@python3 vectors_kx_pq.py > /tmp/vectors_kx_pq.h
	@$(CC) $(TNFLAGS) $(SAN) -I$(TNKX_DIR) -c -o /tmp/tn_kxpq.o $(TNKX_DIR)/tweetnacl.c
	@$(CC) $(CFLAGS) $(SAN) $(INC) -I$(TNKX_DIR) -I/tmp -I../vendor/mlkem-native -I../crypto/mlk-host -DNAB_KX_PQ -DNAB_KX_COMMIT \
		-DVEC='"../tools/cost/mlkem"' -o /tmp/t_kx_commit test_kx_pq.c $(CRYPTO)/nab_mlkem.c \
		$(CRYPTO)/nab_kx.c $(CRYPTO)/nab_kx_vm.c $(CRYPTO)/sha256.c /tmp/tn_kxpq.o && /tmp/t_kx_commit

# TLS 1.3 PSK. `tls` replays the recorded OpenSSL session offline
# (test_tls.c) and needs nothing; `tls-interop` runs the live client against
# `openssl s_server` and Python's ssl (tls_interop.py), which needs an
# openssl on PATH and Python 3.13+ (SSLContext.set_psk_server_callback).
tls: $(CRYPTO_H)
	@echo "== TLS 1.3 PSK: the recorded OpenSSL session, replayed and damaged"
	@$(CC) $(CFLAGS) $(SAN) $(INC) -o /tmp/t_tls test_tls.c \
		$(CRYPTO)/nab_tls.c $(CRYPTO)/sha256.c $(CRYPTO)/cmac.c $(CMAC_AES) && /tmp/t_tls

# The same client built ChaCha20-Poly1305-only (tls_chacha_only, a
# measurement step): openssl s_server offering that suite alone.
tls-interop-chacha: $(CRYPTO_H)
	@echo "== TLS 1.3 PSK, ChaCha20-Poly1305 only, live against OpenSSL and Python"
	@$(CC) $(CFLAGS) $(SAN) $(INC) -DNAB_TLS_CHACHA_ONLY -o /tmp/t_tls_client_cc tls_client.c \
		$(CRYPTO)/nab_tls.c $(CRYPTO)/sha256.c $(CRYPTO)/cmac.c $(CMAC_AES) $(CRYPTO)/chachapoly.c
	@python3 tls_interop.py --client /tmp/t_tls_client_cc --suite TLS_CHACHA20_POLY1305_SHA256

# OPstrcmp's memcmp length (review S-4): the shipped expression reads past
# the shorter string; vm_strcmp_bound's does not. FIRSTCUT=1 is 1.2.1.0's
# cut, bounded but blind to the trailing NULs B64toS leaves (2026-11-18:
# no rabbit answered its DIGEST-MD5 challenge). All under ASan.
vm_strcmp:
	@echo "== OPstrcmp: the shorter string, then the longer one's tail (vm_strcmp_bound)"
	@$(CC) $(CFLAGS) $(SAN) $(if $(BEFORE),-DBEFORE) $(if $(FIRSTCUT),-DFIRSTCUT) -o /tmp/t_vm_strcmp test_vm_strcmp.c && /tmp/t_vm_strcmp

# psk_dhe (2026-12-13): the warren session with an X25519 key share,
# psk_dhe_ke alone, against servers that do not allow psk_ke -- the Terrier
# takes it as it is (Python ssl prefers DHE when offered). Needs tls_certs'
# X25519, so tweetnacl, and ChaCha20-Poly1305 as the release builds.
tls-interop-dhe: $(TN_DIR)/tweetnacl.c $(CRYPTO_H)
	@echo "== TLS 1.3 PSK with (EC)DHE: live, against OpenSSL and Python"
	@$(CC) $(TNFLAGS) $(SAN) -I$(TN_DIR) -c -o /tmp/tn_dhe.o $(TN_DIR)/tweetnacl.c
	@$(CC) $(CFLAGS) $(SAN) $(INC) -DNAB_TLS_CERTS -DNAB_TLS_PSK_DHE -DNAB_TLS_CHACHA_ONLY -DNAB_NO_RSA \
		-o /tmp/t_tls_client_dhe tls_client.c $(CRYPTO)/nab_tls.c $(CRYPTO)/sha256.c $(CRYPTO)/cmac.c $(CMAC_AES) \
		$(CRYPTO)/chachapoly.c $(CRYPTO)/nab_bn.c $(CRYPTO)/nab_ecdsa.c $(CRYPTO)/nab_x509.c \
		$(CRYPTO)/nab_sha384.c /tmp/tn_dhe.o
	@python3 tls_interop.py --client /tmp/t_tls_client_dhe --suite TLS_CHACHA20_POLY1305_SHA256 --dhe

tls-interop: $(CRYPTO_H)
	@echo "== TLS 1.3 PSK: live, against OpenSSL and Python"
	@$(CC) $(CFLAGS) $(SAN) $(INC) -o /tmp/t_tls_client tls_client.c \
		$(CRYPTO)/nab_tls.c $(CRYPTO)/sha256.c $(CRYPTO)/cmac.c $(CMAC_AES)
	@python3 tls_interop.py --client /tmp/t_tls_client

# x25519_wdt runs before verify_wdt in every adoption mode. verify_wdt used
# to take x25519_wdt's declaration of nab_verify_tick for its own work and
# skip: the signature check lost its four watchdog ticks and every OTA from
# an adoption image was reset mid-verifySig, on hardware only (2026-11-08).
wdt_order:
	@echo "== x25519_wdt then verify_wdt: five watchdog ticks in tweetnacl.c"
	@rm -rf /tmp/nab-wdt && mkdir -p /tmp/nab-wdt/src/crypto && touch /tmp/nab-wdt/Makefile
	@cp ../upstream/tweetnacl/tweetnacl.c /tmp/nab-wdt/src/crypto/ && cp ../upstream/tweetnacl/tweetnacl.h /tmp/nab-wdt/
	@python3 ../apply-mods.py --steps x25519_wdt,strip_tweetnacl,sign_open_alias,verify_wdt /tmp/nab-wdt >/dev/null
	@n=$$(grep -c "nab_verify_tick();" /tmp/nab-wdt/src/crypto/tweetnacl.c); \
	  if [ "$$n" -eq 5 ]; then echo "  ok    5 ticks"; else echo "  FAIL  $$n ticks, want 5"; exit 1; fi

# The entropy pool: the gate, the stored seed, and that every input --
# frame RSSI and arrival time, retained RAM, carry, seed -- changes a draw.
rng: $(CRYPTO_H)
	@echo "== the entropy pool: gate, seed, inputs, draws"
	@$(CC) $(CFLAGS) $(SAN) $(INC) -o /tmp/t_rng test_rng.c \
		$(CRYPTO)/nab_rng.c $(CRYPTO)/sha256.c && /tmp/t_rng

# Certificates: SHA-384, RSA, ECDSA and X.509 (nab_pki.h), against what
# vectors_pki.py had OpenSSL make, every tampered variant refused.
pki: $(TN_DIR)/tweetnacl.c $(CRYPTO_H)
	@echo "== certificates: SHA-384, RSA, ECDSA P-256/P-384, X.509 chains"
	@$(CC) $(TNFLAGS) $(SAN) -I$(TN_DIR) -c -o /tmp/tn_pki.o $(TN_DIR)/tweetnacl.c
	@$(CC) $(CFLAGS) $(SAN) $(INC) -o /tmp/t_pki test_pki.c $(CRYPTO)/nab_bn.c \
		$(CRYPTO)/nab_rsa.c $(CRYPTO)/nab_ecdsa.c $(CRYPTO)/nab_x509.c $(CRYPTO)/nab_sha384.c \
		$(CRYPTO)/sha256.c /tmp/tn_pki.o && /tmp/t_pki

# ChaCha20-Poly1305 (RFC 8439): its vectors, then OpenSSL's for every length.
chachapoly: $(CRYPTO_H)
	@echo "== ChaCha20-Poly1305, RFC 8439 and OpenSSL"
	@$(CC) $(CFLAGS) $(SAN) $(INC) -o /tmp/t_chachapoly test_chachapoly.c $(CRYPTO)/chachapoly.c && /tmp/t_chachapoly

# The certificate session (NAB_TLS_CERTS) live against openssl s_server:
# Let's Encrypt-shaped and RSA chains, both suites, 16 KB records, and what
# must be refused. Needs openssl and python3 with cryptography.
tls-cert: $(TN_DIR)/tweetnacl.c $(CRYPTO_H)
	@echo "== TLS 1.3 with a certificate, against openssl s_server"
	@$(CC) $(TNFLAGS) $(SAN) -I$(TN_DIR) -c -o /tmp/tn_tlsc.o $(TN_DIR)/tweetnacl.c
	@$(CC) $(CFLAGS) $(SAN) $(INC) -DNAB_TLS_CERTS -o /tmp/t_tls_cert_client tls_cert_client.c \
		$(CRYPTO)/nab_tls.c $(CRYPTO)/sha256.c $(CRYPTO)/cmac.c $(CMAC_AES) $(CRYPTO)/chachapoly.c \
		$(CRYPTO)/nab_bn.c $(CRYPTO)/nab_rsa.c $(CRYPTO)/nab_ecdsa.c $(CRYPTO)/nab_x509.c \
		$(CRYPTO)/nab_sha384.c /tmp/tn_tlsc.o
	@python3 tls_cert_interop.py --client /tmp/t_tls_cert_client

all: $(CRYPTO_H) sign_open tn-consts uart_fmt sbox kx kx-pq kx-commit tls wdt_order rng pki chachapoly vm_strcmp aes-one rate-tables rate-12-18
	@echo "== AES-128 and RFC 3394, against FIPS-197 and the RFC"
	@$(CC) $(CFLAGS) $(SAN) $(INC) -o /tmp/t_aes test_aes.c $(CRYPTO)/aes128.c && /tmp/t_aes
	@echo
	@echo "== a real WPA2 message 3, end to end"
	@$(CC) $(CFLAGS) $(SAN) $(INC) -o /tmp/t_wpa2 test_wpa2.c $(SRC) && /tmp/t_wpa2
	@echo
	@echo "== random, truncated and adversarial input"
	@$(CC) $(CFLAGS) $(SAN) $(INC) -o /tmp/t_fuzz test_fuzz.c $(SRC) && /tmp/t_fuzz
	@echo
	@echo "== P-256, against OpenSSL and against the curve"
	@$(CC) $(CFLAGS) $(SAN) $(INC) -o /tmp/t_p256 test_p256.c $(CRYPTO)/p256.c && /tmp/t_p256
	@echo
	@echo "== SHA-256, HMAC and the 802.11 KDF"
	@$(CC) $(CFLAGS) $(SAN) $(INC) -o /tmp/t_sha256 test_sha256.c $(CRYPTO)/sha256.c && /tmp/t_sha256
	@echo
	@echo "== the AES forward cipher, CMAC and BIP"
	@$(CC) $(CFLAGS) $(SAN) $(INC) -o /tmp/t_cmac test_cmac.c $(CRYPTO)/cmac.c $(CMAC_AES) && /tmp/t_cmac
	@echo
	@echo "== SAE: 802.11-2020 Annex J.10 and RFC 9380 vectors, then a full exchange"
	@$(CC) $(CFLAGS) $(SAN) $(INC) -o /tmp/t_sae test_sae.c $(CRYPTO)/sae.c $(CRYPTO)/p256.c $(CRYPTO)/sha256.c && /tmp/t_sae

# The sources include <net/aes128.h> the way the firmware tree lays them out.
# The prerequisite matters: without it the copy is made once and then goes
# stale in silence, so a new declaration in crypto/aes128.h reads as an
# undeclared function in a file that includes the header it is in.
net/%.h: ../crypto/%.h
	@mkdir -p net
	@cp $< net/

vectors:
	python3 vectors.py > vectors.h
	python3 vectors_p256.py > vectors_p256.h
	python3 vectors_sha256.py > vectors_sha256.h
	python3 vectors_pki.py > vectors_pki.h
	python3 vectors_chachapoly.py > vectors_chachapoly.h
	python3 vectors_cmac.py > vectors_cmac.h
	python3 vectors_tls.py session_openssl.dump > vectors_tls.h
	python3 vectors_h2e.py > vectors_h2e.h

# The flash budget is the reason WPA3 was "not impossible, just unimplemented"
# for so long, so the size is part of the test, not a footnote.
arm:
	$(ARM_CC) $(ARM_FLAGS) $(INC) -c $(CRYPTO)/aes128.c -o /tmp/aes128.o
	@arm-none-eabi-size /tmp/aes128.o
	$(ARM_CC) $(ARM_FLAGS) $(INC) -c $(CRYPTO)/p256.c -o /tmp/p256.o
	@arm-none-eabi-size /tmp/p256.o
	$(ARM_CC) $(ARM_FLAGS) $(INC) -c $(CRYPTO)/sha256.c -o /tmp/sha256.o
	@arm-none-eabi-size /tmp/sha256.o
	$(ARM_CC) $(ARM_FLAGS) $(INC) -c $(CRYPTO)/cmac.c -o /tmp/cmac.o
	@arm-none-eabi-size /tmp/cmac.o
	$(ARM_CC) $(ARM_FLAGS) $(INC) -c $(CRYPTO)/sae.c -o /tmp/sae.o
	@arm-none-eabi-size /tmp/sae.o
	$(ARM_CC) $(ARM_FLAGS) $(INC) -c $(CRYPTO)/nab_tls.c -o /tmp/nab_tls.o
	@arm-none-eabi-size /tmp/nab_tls.o
	$(ARM_CC) $(ARM_FLAGS) $(INC) -c $(CRYPTO)/nab_rng.c -o /tmp/nab_rng.o
	@arm-none-eabi-size /tmp/nab_rng.o

clean:
	rm -rf net /tmp/t_aes /tmp/t_wpa2 /tmp/t_fuzz /tmp/t_p256 \
		/tmp/t_sha256 /tmp/t_cmac /tmp/t_sae /tmp/t_rng
