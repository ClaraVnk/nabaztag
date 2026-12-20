"""ML-KEM-768 (FIPS 203), for the hybrid adoption key exchange.

A copy of Le Terrier's terrier/mlkem.py (2026-12-10): a Naboot rabbit built
with adoption_pq asks for kx.jsp?v=2, gets our X25519 key and an ML-KEM-768
encapsulation key, and sends back the ciphertext; both secrets go into one
HKDF (adoption.derive_hybrid), so whoever records the exchange today needs
to break both. Stdlib only, like adoption.py's X25519: one decapsulation per
adoption does not justify a native dependency. Written from FIPS 203's
algorithms (numbers in the comments are its); tests/test_adoption.py holds
it to OpenSSL 3.5's ML-KEM-768 on the same seeds as the firmware.
"""
from __future__ import annotations

import hashlib
import hmac
import secrets

N, Q = 256, 3329
K, ETA1, ETA2, DU, DV = 3, 2, 2, 10, 4          # ML-KEM-768
EK_LEN = 384 * K + 32                           # 1184
DK_LEN = 768 * K + 96                           # 2400
CT_LEN = 32 * (DU * K + DV)                     # 1088


def _bitrev7(i: int) -> int:
    return int(f"{i:07b}"[::-1], 2)


_ZETAS = [pow(17, _bitrev7(i), Q) for i in range(128)]
_GAMMAS = [pow(17, 2 * _bitrev7(i) + 1, Q) for i in range(128)]


def _G(b: bytes) -> tuple[bytes, bytes]:
    h = hashlib.sha3_512(b).digest()
    return h[:32], h[32:]


def _H(b: bytes) -> bytes:
    return hashlib.sha3_256(b).digest()


def _J(b: bytes) -> bytes:
    return hashlib.shake_256(b).digest(32)


def _prf(eta: int, s: bytes, b: int) -> bytes:
    return hashlib.shake_256(s + bytes([b])).digest(64 * eta)


# --- 4.2.1: encoding ---------------------------------------------------------

def _encode(f: list[int], d: int) -> bytes:                 # Algorithm 5
    bits = 0
    acc = 0
    out = bytearray()
    for a in f:
        acc |= (a & ((1 << d) - 1)) << bits
        bits += d
        while bits >= 8:
            out.append(acc & 0xFF)
            acc >>= 8
            bits -= 8
    return bytes(out)


def _decode(b: bytes, d: int) -> list[int]:                 # Algorithm 6
    m = Q if d == 12 else 1 << d
    acc = int.from_bytes(b, "little")
    return [((acc >> (d * i)) & ((1 << d) - 1)) % m for i in range(N)]


def _compress(x: int, d: int) -> int:
    return ((x << d) + Q // 2) // Q % (1 << d)


def _decompress(y: int, d: int) -> int:
    return (y * Q + (1 << (d - 1))) >> d


# --- 4.2.2: sampling ---------------------------------------------------------

def _sample_ntt(seed: bytes) -> list[int]:                  # Algorithm 7
    xof = hashlib.shake_128(seed)
    stream = xof.digest(840)                                # 280 triples: rarely short
    a, j, pos = [], 0, 0
    while j < N:
        if pos + 3 > len(stream):
            stream = xof.digest(len(stream) * 2)
        c0, c1, c2 = stream[pos], stream[pos + 1], stream[pos + 2]
        pos += 3
        d1 = c0 + 256 * (c1 % 16)
        d2 = c1 // 16 + 16 * c2
        if d1 < Q:
            a.append(d1)
            j += 1
        if d2 < Q and j < N:
            a.append(d2)
            j += 1
    return a


def _cbd(b: bytes, eta: int) -> list[int]:                  # Algorithm 8
    bits = int.from_bytes(b, "little")
    f = []
    for i in range(N):
        x = sum((bits >> (2 * i * eta + j)) & 1 for j in range(eta))
        y = sum((bits >> (2 * i * eta + eta + j)) & 1 for j in range(eta))
        f.append((x - y) % Q)
    return f


# --- 4.3: the NTT -------------------------------------------------------------

def _ntt(f: list[int]) -> list[int]:                        # Algorithm 9
    f = list(f)
    i, length = 1, 128
    while length >= 2:
        for start in range(0, N, 2 * length):
            z = _ZETAS[i]
            i += 1
            for j in range(start, start + length):
                t = z * f[j + length] % Q
                f[j + length] = (f[j] - t) % Q
                f[j] = (f[j] + t) % Q
        length //= 2
    return f


def _intt(f: list[int]) -> list[int]:                       # Algorithm 10
    f = list(f)
    i, length = 127, 2
    while length <= 128:
        for start in range(0, N, 2 * length):
            z = _ZETAS[i]
            i -= 1
            for j in range(start, start + length):
                t = f[j]
                f[j] = (t + f[j + length]) % Q
                f[j + length] = z * (f[j + length] - t) % Q
        length *= 2
    return [x * 3303 % Q for x in f]                        # 128^-1 mod q


def _mul_ntt(f: list[int], g: list[int]) -> list[int]:      # Algorithms 11, 12
    h = [0] * N
    for i in range(128):
        a0, a1, b0, b1 = f[2 * i], f[2 * i + 1], g[2 * i], g[2 * i + 1]
        h[2 * i] = (a0 * b0 + a1 * b1 * _GAMMAS[i]) % Q
        h[2 * i + 1] = (a0 * b1 + a1 * b0) % Q
    return h


def _add(f: list[int], g: list[int]) -> list[int]:
    return [(a + b) % Q for a, b in zip(f, g)]


def _matrix(rho: bytes) -> list[list[list[int]]]:
    return [[_sample_ntt(rho + bytes([j, i])) for j in range(K)] for i in range(K)]


# --- 5: K-PKE -----------------------------------------------------------------

def _pke_keygen(d: bytes) -> tuple[bytes, bytes]:           # Algorithm 13
    rho, sigma = _G(d + bytes([K]))
    a = _matrix(rho)
    s = [_ntt(_cbd(_prf(ETA1, sigma, n), ETA1)) for n in range(K)]
    e = [_ntt(_cbd(_prf(ETA1, sigma, K + n), ETA1)) for n in range(K)]
    t = []
    for i in range(K):
        acc = e[i]
        for j in range(K):
            acc = _add(acc, _mul_ntt(a[i][j], s[j]))
        t.append(acc)
    ek = b"".join(_encode(x, 12) for x in t) + rho
    dk = b"".join(_encode(x, 12) for x in s)
    return ek, dk


def _pke_encrypt(ek: bytes, m: bytes, r: bytes) -> bytes:   # Algorithm 14
    t = [_decode(ek[384 * i:384 * (i + 1)], 12) for i in range(K)]
    a = _matrix(ek[384 * K:])
    y = [_ntt(_cbd(_prf(ETA1, r, n), ETA1)) for n in range(K)]
    e1 = [_cbd(_prf(ETA2, r, K + n), ETA2) for n in range(K)]
    e2 = _cbd(_prf(ETA2, r, 2 * K), ETA2)
    u = []
    for i in range(K):                                      # A^T y
        acc = [0] * N
        for j in range(K):
            acc = _add(acc, _mul_ntt(a[j][i], y[j]))
        u.append(_add(_intt(acc), e1[i]))
    mu = [_decompress(b, 1) for b in _decode(m, 1)]
    acc = [0] * N
    for i in range(K):
        acc = _add(acc, _mul_ntt(t[i], y[i]))
    v = _add(_add(_intt(acc), e2), mu)
    c1 = b"".join(_encode([_compress(x, DU) for x in p], DU) for p in u)
    return c1 + _encode([_compress(x, DV) for x in v], DV)


def _pke_decrypt(dk: bytes, c: bytes) -> bytes:             # Algorithm 15
    u = [[_decompress(x, DU) for x in _decode(c[32 * DU * i:32 * DU * (i + 1)], DU)]
         for i in range(K)]
    v = [_decompress(x, DV) for x in _decode(c[32 * DU * K:], DV)]
    s = [_decode(dk[384 * i:384 * (i + 1)], 12) for i in range(K)]
    acc = [0] * N
    for i in range(K):
        acc = _add(acc, _mul_ntt(s[i], _ntt(u[i])))
    w = [(a - b) % Q for a, b in zip(v, _intt(acc))]
    return _encode([_compress(x, 1) for x in w], 1)


# --- 6, 7: ML-KEM ---------------------------------------------------------------

def keygen(d: bytes | None = None, z: bytes | None = None) -> tuple[bytes, bytes]:
    """(encapsulation key, decapsulation key). Algorithms 16 and 19; d and z
    only for the tests."""
    d = d or secrets.token_bytes(32)
    z = z or secrets.token_bytes(32)
    ek, dk_pke = _pke_keygen(d)
    return ek, dk_pke + ek + _H(ek) + z


def check_ek(ek: bytes) -> bool:
    """7.2's input check: the right length, and every coefficient below q."""
    if len(ek) != EK_LEN:
        return False
    return all(_encode(_decode(ek[384 * i:384 * (i + 1)], 12), 12) == ek[384 * i:384 * (i + 1)]
               for i in range(K))


def encaps(ek: bytes, m: bytes | None = None) -> tuple[bytes, bytes]:
    """(shared secret, ciphertext). Algorithms 17 and 20; m only for the
    tests. Raises ValueError on a key 7.2 refuses."""
    if not check_ek(ek):
        raise ValueError("not an ML-KEM-768 encapsulation key")
    m = m or secrets.token_bytes(32)
    key, r = _G(m + _H(ek))
    return key, _pke_encrypt(ek, m, r)


def decaps(dk: bytes, c: bytes) -> bytes:
    """The shared secret. Algorithms 18 and 21: a ciphertext that does not
    re-encrypt gives the implicit rejection key, never an error."""
    if len(dk) != DK_LEN or len(c) != CT_LEN:
        raise ValueError("wrong ML-KEM-768 key or ciphertext length")
    dk_pke, ek = dk[:384 * K], dk[384 * K:768 * K + 32]
    h, z = dk[768 * K + 32:768 * K + 64], dk[768 * K + 64:]
    m2 = _pke_decrypt(dk_pke, c)
    key, r = _G(m2 + h)
    reject = _J(z + c)
    return key if hmac.compare_digest(_pke_encrypt(ek, m2, r), c) else reject
