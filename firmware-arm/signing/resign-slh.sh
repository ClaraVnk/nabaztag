#!/bin/sh
# Give older Ed25519-only images the second signature (SLH-DSA) a rabbit on
# verify_slh (Naboot 1.2.1.7 and later) needs to go back to them: there is
# no anti-rollback, testers must be able to flash an older release (Clara,
# 2026-12-13: "signer les anciens firmwares").
#
#   resign-slh.sh <slh.pem> <out-dir> <file.signed.sim>...
#
# Each file must verify with the project's Ed25519 key first; one that
# already carries SLH-DSA is copied as it is; the output is checked with
# both signatures, as the rabbit checks it. OpenSSL 3.5 or later.
set -eu
key=$1; out=$2; shift 2
here=$(dirname "$0")
# The release key unless a test asks for another (SLH_PUB=<header>).
pub=${SLH_PUB:-$here/../keys/slh_pubkey.h}
mkdir -p "$out"
fail=0
for f in "$@"; do
  n=$(basename "$f")
  if ! python3 "$here/verify_sim.py" "$f" >/dev/null; then
    echo "SKIP $n: its Ed25519 signature does not verify"; fail=1; continue
  fi
  if python3 "$here/verify_sim.py" --slh-header "$pub" "$f" >/dev/null; then
    cp "$f" "$out/$n"; echo "KEEP $n: already signed twice"; continue
  fi
  if [ "$(grep -ao -- '-sig-' "$f" | wc -l)" -ge 3 ]; then
    echo "SKIP $n: it has an SLH-DSA signature, not by this key"; fail=1; continue
  fi
  python3 "$here/sign_sim.py" --add-slh --slh-key "$key" -o "$out/$n" "$f" >/dev/null
  python3 "$here/verify_sim.py" --slh-header "$pub" "$out/$n" >/dev/null
  echo "SIGNED $n"
done
exit $fail
