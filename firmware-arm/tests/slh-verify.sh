#!/bin/sh
# nab_slh.c (the firmware's SLH-DSA-SHAKE-128s check) against OpenSSL 3.5:
# signatures OpenSSL makes must verify, a changed message, signature or key
# must not. In a Rocky 10 container (OpenSSL 3.5, gcc):
#   sh firmware-arm/tests/slh-verify.sh
set -eu
HERE=$(cd "$(dirname "$0")/.." && pwd)
podman run --rm -v "$HERE:/fw:ro,Z" docker.io/rockylinux/rockylinux:10 sh -c '
set -eu
dnf -q -y install gcc openssl >/dev/null 2>&1
W=$(mktemp -d); cd $W
# The firmware Keccak, out of nab_mlkem.c: its tables and nab_keccakf1600.
sed -n "/^static const uint8_t kx_m5/,/^void nab_keccakf1600/p" /fw/crypto/nab_mlkem.c | head -n -1 > tables.c
{ echo "#include <stdint.h>"; echo "void nab_verify_tick(void);"; cat tables.c; sed -n "/^void nab_keccakf1600/,/^}/p" /fw/crypto/nab_mlkem.c; } > keccak.c
gcc -O2 -Wall -Wextra -I/fw/crypto -o t /fw/tests/test_slh_verify.c /fw/crypto/nab_slh.c keccak.c
openssl genpkey -algorithm SLH-DSA-SHAKE-128s -out k.pem 2>/dev/null
openssl pkey -in k.pem -pubout -outform DER -out pub.der
tail -c 32 pub.der > pk.bin
pass=0; fail=0
check() { if [ "$1" = "$2" ]; then pass=$((pass+1)); else fail=$((fail+1)); echo "FAIL: $3"; fi; }
for size in 1 135 136 137 4096 125780; do
  head -c $size /dev/urandom > m.bin
  openssl pkeyutl -sign -inkey k.pem -rawin -in m.bin -out s.bin
  r=0; ./t pk.bin m.bin s.bin >/dev/null || r=$?; check $r 0 "a good signature, $size bytes"
done
printf "\x01" | dd of=m.bin bs=1 seek=100 conv=notrunc 2>/dev/null
r=0; ./t pk.bin m.bin s.bin >/dev/null || r=$?; check $r 1 "a changed message"
openssl pkeyutl -sign -inkey k.pem -rawin -in m.bin -out s.bin
for off in 0 20 3000 7855; do
  cp s.bin s2.bin; printf "\x80" | dd of=s2.bin bs=1 seek=$off conv=notrunc 2>/dev/null
  r=0; ./t pk.bin m.bin s2.bin >/dev/null || r=$?; check $r 1 "a signature changed at byte $off"
done
openssl genpkey -algorithm SLH-DSA-SHAKE-128s -out k2.pem 2>/dev/null
openssl pkey -in k2.pem -pubout -outform DER | tail -c 32 > pk2.bin
r=0; ./t pk2.bin m.bin s.bin >/dev/null || r=$?; check $r 1 "another key"
echo "$pass passed, $fail failed"
[ $fail = 0 ]
'
