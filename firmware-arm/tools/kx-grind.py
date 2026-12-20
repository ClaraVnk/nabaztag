#!/usr/bin/env python3
"""A party in the middle of the adoption exchange, matching the colours.

    python3 firmware-arm/tools/kx-grind.py [--attacks 3] [--tries 200]

The owner confirms five colours, 15 bits: the rabbit's belly against the
warren's page. They protect the key only if whoever sits between the rabbit
and the warren cannot make both sides show the same five. Two simulations,
with the rabbit and the warren played honestly (the formulas of
crypto/nab_kx.c and the Terrier's kx.py, on OpenSSL through `cryptography`):

  v2 (adoption_pq): the attacker answers the rabbit with its own X25519 and
     ML-KEM keys, reads the rabbit's ciphertext -- the rabbit's colours are
     then fixed and known to it -- and grinds the ciphertext it sends the
     warren until the warren's colours are the same. It always wins, in
     32,768 encapsulations on average.
  v3 (kx_commit): the warren commits to a nonce before the rabbit's comes,
     the rabbit sends its nonce with its ciphertext, the warren reveals.
     The same attacker, in either order, makes its last choice on each side
     before the nonce that fixes that side's colours: --tries attempts
     each, and a match is one in 32,768.

2026-12-20 review of Naboot. Needs cryptography >= 46 (ML-KEM).
"""
import argparse
import hashlib
import os
import time

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import mlkem
from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
from cryptography.hazmat.primitives.kdf.hkdf import HKDF


def x_pair():
    k = X25519PrivateKey.generate()
    return k, k.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)


def dh(k, pub):
    return k.exchange(X25519PublicKey.from_public_bytes(pub))


def colours(okm):
    bits = (okm[32] << 8) | okm[33]
    return tuple((bits >> (3 * (4 - i))) & 7 for i in range(5))


def v2(shared, rpub, wpub, ss, ek, ct):
    info = b"nabkx2" + rpub + wpub + hashlib.sha256(ek).digest() + hashlib.sha256(ct).digest()
    return colours(HKDF(hashes.SHA256(), 36, b"nabaztag adoption v2", info).derive(shared + ss))


def v3(shared, rpub, wpub, ss, ek, ct, nr, nw):
    info = (b"nabkx3" + rpub + wpub + hashlib.sha256(ek).digest() + hashlib.sha256(ct).digest()
            + nr + nw)
    return colours(HKDF(hashes.SHA256(), 36, b"nabaztag adoption v3", info).derive(shared + ss))


def kem():
    dk = mlkem.MLKEM768PrivateKey.generate()
    return dk, dk.public_key().public_bytes_raw()


def encaps(ek):
    ss, ct = mlkem.MLKEM768PublicKey.from_public_bytes(ek).encapsulate()
    return ss, ct


def attack_v2():
    # The rabbit asks; the attacker answers as the warren.
    r, rpub = x_pair()
    m1, m1pub = x_pair()
    mdk, mek = kem()
    ss_r, ct_r = encaps(mek)                        # the rabbit encapsulates
    rabbit = v2(dh(r, m1pub), rpub, m1pub, ss_r, mek, ct_r)
    # The attacker, as the rabbit, asks the warren.
    w, wpub = x_pair()
    wdk, wek = kem()
    m2, m2pub = x_pair()
    shared = dh(m2, wpub)
    tries = 0
    while True:
        tries += 1
        ss, ct = encaps(wek)
        if v2(shared, m2pub, wpub, ss, wek, ct) == rabbit:
            break
    # What the warren computes from the ciphertext it gets.
    warren = v2(dh(w, m2pub), m2pub, wpub, wdk.decapsulate(ct), wek, ct)
    return rabbit == warren, tries


def attack_v3(rabbit_first):
    def rabbit_side():
        r, rpub = x_pair()
        m1, m1pub = x_pair()
        mdk, mek = kem()
        nw_m = os.urandom(32)                      # committed before the rabbit's nonce
        ss_r, ct_r = encaps(mek)
        nr = os.urandom(32)                        # the rabbit's, revealed with ct
        return v3(dh(r, m1pub), rpub, m1pub, ss_r, mek, ct_r, nr, nw_m)

    def warren_side():
        w, wpub = x_pair()
        wdk, wek = kem()
        nw = os.urandom(32)                        # the warren commits to it
        m2, m2pub = x_pair()
        # The attacker's last choice, ct and its nonce, before nw is revealed:
        # nothing to grind against.
        ss, ct = encaps(wek)
        nr_m = os.urandom(32)
        return v3(dh(w, m2pub), m2pub, wpub, wdk.decapsulate(ct), wek, ct, nr_m, nw)

    if rabbit_first:
        a = rabbit_side(); b = warren_side()
    else:
        b = warren_side(); a = rabbit_side()
    return a == b


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--attacks", type=int, default=3)
    ap.add_argument("--tries", type=int, default=200)
    a = ap.parse_args()
    print(f"== v2 (adoption_pq): {a.attacks} attacks, the ciphertext to the warren ground")
    for i in range(a.attacks):
        t0 = time.time()
        ok, tries = attack_v2()
        print(f"   attack {i + 1}: colours matched={ok} after {tries} encapsulations, {time.time() - t0:.1f} s")
    for order, label in ((True, "the rabbit's side first"), (False, "the warren's side first")):
        wins = sum(attack_v3(order) for _ in range(a.tries))
        print(f"== v3 (kx_commit), {label}: {wins} matches in {a.tries} attempts "
              f"(chance alone: {a.tries / 32768:.3f})")


if __name__ == "__main__":
    main()
