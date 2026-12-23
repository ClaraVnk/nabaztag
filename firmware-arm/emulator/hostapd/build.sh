#!/bin/sh
# Builds hostapd-auth (hostapd_auth.c) against a hostapd source tree:
# its authenticator, its element writer and its own crypto, nothing of its
# drivers or its configuration file.
#   sh build.sh <hostapd-2.11 tree> <output>
set -eu
H=$1/src
HERE=$(cd "$(dirname "$0")" && pwd)
SRC="$H/ap/wpa_auth.c $H/ap/wpa_auth_ie.c $H/ap/pmksa_cache_auth.c
$H/common/wpa_common.c $H/common/ieee802_11_common.c
$H/utils/common.c $H/utils/wpa_debug.c $H/utils/wpabuf.c $H/utils/os_unix.c
$H/crypto/sha1.c $H/crypto/sha1-internal.c $H/crypto/sha1-prf.c $H/crypto/sha1-pbkdf2.c
$H/crypto/md5.c $H/crypto/md5-internal.c $H/crypto/rc4.c
$H/crypto/aes-wrap.c $H/crypto/aes-unwrap.c $H/crypto/aes-internal.c
$H/crypto/aes-internal-enc.c $H/crypto/aes-internal-dec.c $H/crypto/aes-omac1.c
$H/crypto/sha256.c $H/crypto/sha256-internal.c $H/crypto/sha256-prf.c"
# hostapd's own warnings are hostapd's; ours are errors.
cc -O1 -g -Wall -Wextra -Werror -isystem "$H" -isystem "$H/utils" -DCONFIG_NO_RANDOM_POOL -DCONFIG_SHA256 -DCONFIG_CRYPTO_INTERNAL \
   -c "$HERE/hostapd_auth.c" -o /tmp/hostapd_auth.o
# shellcheck disable=SC2086
cc -O1 -g -w -I"$H" -I"$H/utils" -DCONFIG_NO_RANDOM_POOL -DCONFIG_SHA256 -DCONFIG_CRYPTO_INTERNAL \
   -o "$2" /tmp/hostapd_auth.o $SRC
