#!/bin/sh
# slh_verify's inputs: a throwaway SLH-DSA-SHAKE-128s key and its signature
# of bootcode.bin (pure, empty context, as signing/slhdsa.py signs), into
# slh/. OpenSSL 3.5 or later; in a Rocky 10 container when the host's is
# older:  podman run --rm -v $PWD:/m:Z -w /m docker.io/rockylinux/rockylinux:10 \
#           sh -c 'dnf -q -y install openssl >/dev/null && sh slh-prep.sh'
set -e
cd "$(dirname "$0")"
mkdir -p slh
openssl genpkey -algorithm SLH-DSA-SHAKE-128s -out slh/key.pem
openssl pkey -in slh/key.pem -pubout -outform DER | tail -c 32 > slh/pk.bin
openssl pkeyutl -sign -rawin -inkey slh/key.pem -in bootcode.bin -out slh/sig.bin
rm slh/key.pem
test "$(wc -c < slh/sig.bin)" -eq 7856
echo "slh/: pk.bin, sig.bin over bootcode.bin ($(wc -c < bootcode.bin) bytes)"
