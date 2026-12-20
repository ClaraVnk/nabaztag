#!/usr/bin/env python3
"""make-ota.py -- Terrier OS as an update the rabbit's page can send.

    python3 karotz/lapinlibre/make-ota.py <key dir | terrier-os-*.img.xz> <out dir>
        [--priv <32-byte Ed25519 seed>]          # sign the manifest
        [--mldsa-key <ML-DSA-65 private key, PEM>]   # and its post-quantum half
    python3 karotz/lapinlibre/make-ota.py --resign <out dir>/terrier-os-<v>.ota --mldsa-key <pem>
    python3 karotz/lapinlibre/make-ota.py --check <out dir>/terrier-os-<v>.ota --pub <signing_pubkey.h> \
        [--mldsa-pub <signing_pubkey_mldsa.pem>]
    python3 karotz/lapinlibre/make-ota.py --verify-img terrier-os-<v>.img.xz terrier-os-<v>.ota.tar \
        [--pub <signing_pubkey.h>] [--mldsa-pub <signing_pubkey_mldsa.pem>]

The package is the key's files, its settings emptied (the install reads them from
/mnt/usbkey; the client binds the package there, see
firmware-arm/emulator/karotz/ota, OTA_MODE=package) and a manifest:

    terrier-os-manifest 1
    version v0.2.0-50-ga60c9e8f14c5
    build 02d7ab2873a9ff99
    file <sha256> <size> <path>        one per file, sorted by path

manifest.sig is the Ed25519 signature of the manifest's bytes, in hex, by the
Karotz client key (karotz/src/signing_pubkey.h): the key the client already
trusts for its own updates. A manifest cannot be taken for a client image
(those are ELF files carrying TK_IMAGE_MARK), nor the other way round. The
client checks the signature on the manifest alone, a few hundred bytes, then
each file's sha256 as it downloads it: the 24 MB package never has to be in
the Karotz's 64 MB of RAM at once, which signing the whole of it would need.

manifest.mldsa (Clara, 2026-12-10) is the ML-DSA-65 signature of the same
bytes, raw (3309 bytes), by the Karotz ML-DSA key
(karotz/src/signing_pubkey_mldsa.pem in the Terrier's repository): pure,
empty context, `openssl pkeyutl -sign -rawin` (OpenSSL 3.5 or later). From
client 0.1.28 both must hold. --resign adds it to a package already signed
with Ed25519, and writes its .tar again.

Writes <out>/terrier-os-<version>.ota/ (the files, manifest, manifest.sig
and manifest.mldsa when signed) and <out>/terrier-os-<version>.ota.tar, which the release
carries and the Terrier unpacks. --check does what the client does.

--verify-img checks a downloaded USB key image (or a key's folder) against the
release's signed package: the signatures on the manifest, then every file of
the image against it (lapinlibre.txt with its settings emptied, as the package
carries it), and no file the manifest does not name. The image's own
checksums (install.conf's MD5s, the .sha256 beside it) travel with it, so
they show a broken download, not a changed one (Terrier OS review,
2026-12-20). The public keys default to keys/ beside this file: the Karotz
client key, the one the client checks its updates with.

The signing key is used only on explicit request (--priv); without it the
manifest is left unsigned, for a proof with a throwaway key.
"""
import argparse
import hashlib
import lzma
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "firmware-arm" / "signing"))
import ed25519  # noqa: E402

MAGIC = "terrier-os-manifest 1"
MLDSA_BYTES = 3309
# The key's own files; autorun.sig is the factory boot's, which an update
# does not go through.
SKIP = {"autorun.sig", "install-log.txt"}


def key_from_image(img: Path, dest: Path) -> Path:
    """The key's files out of a released .img.xz (one FAT32 partition at
    1 MiB, as make-img.sh writes it), with mtools."""
    raw = dest / "t.img"
    with lzma.open(img) as src, open(raw, "wb") as out:
        shutil.copyfileobj(src, out)
    key = dest / "key"
    key.mkdir()
    subprocess.run(["mcopy", "-s", "-i", f"{raw}@@1M", "::/*", str(key)], check=True)
    raw.unlink()
    return key


def conf(key: Path) -> dict:
    out = {}
    for line in (key / "install.conf").read_text().splitlines():
        m = re.match(r"^([A-Z_]+)=(.*)$", line.strip())
        if m:
            out[m.group(1)] = m.group(2).strip().strip('"')
    return out


def sha256(p: Path) -> str:
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def manifest(key: Path) -> str:
    c = conf(key)
    version, build = c.get("BUILD_VERSION", ""), c.get("BUILD_ID", "")
    if not version or not build:
        sys.exit(f"{key}/install.conf has no BUILD_VERSION or BUILD_ID")
    if (key / "build_id").read_text().strip() != build:
        sys.exit("build_id and install.conf's BUILD_ID differ")
    lines = [MAGIC, f"version {version}", f"build {build}"]
    for p in sorted(q for q in key.rglob("*") if q.is_file()):
        rel = p.relative_to(key).as_posix()
        if rel in SKIP or rel.startswith("._"):
            continue
        if not re.fullmatch(r"[A-Za-z0-9._/-]+", rel) or ".." in rel.split("/"):
            sys.exit(f"{rel}: a path the client would refuse")
        lines.append(f"file {sha256(p)} {p.stat().st_size} {rel}")
    return "\n".join(lines) + "\n"


def keep_settings(key: Path) -> None:
    """Every setting of lapinlibre.txt emptied: empty keeps the rabbit's.
    The stick's own file says TERRIER=<host>, and the install then wrote
    the client's settings anew and drew a new web password: the rabbit's
    options (--ears-up) and password were lost to an update (karotz/ota-live,
    2026-11-21)."""
    f = key / "lapinlibre.txt"
    if f.is_file():
        f.write_text("".join(re.sub(r"^([A-Z_]+)=.*$", r"\1=", line) + "\n"
                             for line in f.read_text().splitlines()))


def _openssl(*args: str) -> subprocess.CompletedProcess:
    v = subprocess.run(["openssl", "version"], capture_output=True, text=True).stdout
    m = re.match(r"OpenSSL (\d+)\.(\d+)", v)
    if not m or (int(m[1]), int(m[2])) < (3, 5):
        sys.exit(f"ML-DSA needs OpenSSL 3.5 or later, not {v.strip() or 'none'}")
    return subprocess.run(["openssl", *args], capture_output=True)


def sign_mldsa(pkg: Path, pem: Path) -> None:
    """manifest.mldsa: ML-DSA-65 over the manifest's bytes."""
    out = pkg / "manifest.mldsa"
    r = _openssl("pkeyutl", "-sign", "-rawin", "-inkey", str(pem),
                 "-in", str(pkg / "manifest"), "-out", str(out))
    if r.returncode != 0 or out.stat().st_size != MLDSA_BYTES:
        out.unlink(missing_ok=True)
        sys.exit("the ML-DSA signature failed: " + r.stderr.decode(errors="replace").strip())


def write_tar(pkg: Path) -> Path:
    tar = pkg.parent / f"{pkg.name}.tar"
    with tarfile.open(tar, "w") as t:
        t.add(pkg, arcname=pkg.name)
    return tar


def make(src: Path, out: Path, priv: Path | None, mldsa: Path | None = None) -> Path:
    with tempfile.TemporaryDirectory() as tmp:
        key = Path(tmp) / "key"
        if src.is_file():
            key = key_from_image(src, Path(tmp))
        else:
            shutil.copytree(src, key)
        keep_settings(key)
        text = manifest(key)
        version = text.splitlines()[1].split(" ", 1)[1]
        pkg = out / f"terrier-os-{version}.ota"
        if pkg.exists():
            shutil.rmtree(pkg)
        pkg.mkdir(parents=True)
        for line in text.splitlines()[3:]:
            rel = line.split(" ", 3)[3]
            (pkg / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(key / rel, pkg / rel)
        (pkg / "manifest").write_text(text)
        if priv:
            seed = priv.read_bytes()[:32]
            (pkg / "manifest.sig").write_text(ed25519.sign(seed, text.encode()).hex() + "\n")
        if mldsa:
            sign_mldsa(pkg, mldsa)
    tar = write_tar(pkg)
    signed = ", signed" + (" twice" if mldsa else "") if priv else ", NOT signed"
    print(f"{pkg} ({len(text.splitlines()) - 3} files{signed})")
    print(f"{tar} ({tar.stat().st_size} bytes)")
    return pkg


def read_pub(h: Path) -> bytes:
    body = h.read_text().split("{", 1)[1].split("}", 1)[0]
    b = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", body))
    if len(b) != 32:
        sys.exit(f"{h}: not a 32-byte public key")
    return b


def signed_manifest(pkg: Path, pub: Path, mldsa_pub: Path | None = None) -> list | None:
    """The manifest's lines once its signatures hold (ML-DSA too with
    mldsa_pub, as client 0.1.28 does), else None, said."""
    text = (pkg / "manifest").read_bytes()
    sig_file = pkg / "manifest.sig"
    sig = bytes.fromhex(sig_file.read_text().strip()) if sig_file.is_file() else b""
    if not ed25519.verify(read_pub(pub), text, sig):
        print("FAIL the manifest's signature")
        return None
    if mldsa_pub:
        pq = pkg / "manifest.mldsa"
        r = _openssl("pkeyutl", "-verify", "-rawin", "-pubin", "-inkey", str(mldsa_pub),
                     "-in", str(pkg / "manifest"), "-sigfile", str(pq)) if pq.is_file() else None
        if r is None or r.returncode != 0 or pq.stat().st_size != MLDSA_BYTES:
            print("FAIL the manifest's ML-DSA signature" + ("" if r else ": missing"))
            return None
    lines = text.decode().splitlines()
    if lines[0] != MAGIC:
        print("FAIL not a Terrier OS manifest")
        return None
    return lines


def check(pkg: Path, pub: Path, mldsa_pub: Path | None = None) -> int:
    """What the client does: the signatures on the manifest, then every
    file's size and sha256, and nothing on disk the manifest does not name."""
    lines = signed_manifest(pkg, pub, mldsa_pub)
    if lines is None:
        return 1
    bad = 0
    named = set()
    for line in lines[3:]:
        _, digest, size, rel = line.split(" ", 3)
        named.add(rel)
        p = pkg / rel
        if not p.is_file() or p.stat().st_size != int(size) or sha256(p) != digest:
            print(f"FAIL {rel}")
            bad += 1
    extra = [q.relative_to(pkg).as_posix() for q in pkg.rglob("*")
             if q.is_file() and q.relative_to(pkg).as_posix() not in named | {"manifest", "manifest.sig", "manifest.mldsa"}]
    for e in extra:
        print(f"FAIL {e}: not in the manifest")
    both = " (Ed25519 + ML-DSA-65)" if mldsa_pub else ""
    print(f"{lines[1]}, {lines[2]}: {len(named)} files{both}, {'ok' if not bad and not extra else 'REFUSED'}")
    return 1 if bad or extra else 0


def verify_img(src: Path, ota: Path, pub: Path, mldsa_pub: Path | None = None) -> int:
    """A USB key image (or a key's folder) against the release's signed
    package (its .ota.tar or folder): the files the manifest names, as the
    package carries them, and nothing else."""
    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp)
        pkg = ota
        if ota.is_file():
            with tarfile.open(ota) as tf:
                names = [m.name for m in tf.getmembers()]
                if any(n.startswith("/") or ".." in n.split("/") for n in names):
                    print(f"FAIL {ota}: a path outside the package")
                    return 1
                kw = {"filter": "data"} if hasattr(tarfile, "data_filter") else {}
                tf.extractall(t / "ota", members=[m for m in tf.getmembers() if m.isfile() or m.isdir()], **kw)
            found = sorted((t / "ota").glob("*.ota"))
            if len(found) != 1:
                print(f"FAIL {ota}: not one terrier-os-*.ota folder")
                return 1
            pkg = found[0]
        lines = signed_manifest(pkg, pub, mldsa_pub)
        if lines is None:
            return 1
        key = key_from_image(src, t) if src.is_file() else Path(shutil.copytree(src, t / "key"))
        keep_settings(key)
        bad = 0
        named = set()
        for line in lines[3:]:
            _, digest, size, rel = line.split(" ", 3)
            named.add(rel)
            p = key / rel
            if not p.is_file() or p.stat().st_size != int(size) or sha256(p) != digest:
                print(f"FAIL {rel}: not the signed one")
                bad += 1
        extra = [q.relative_to(key).as_posix() for q in key.rglob("*") if q.is_file()
                 and q.relative_to(key).as_posix() not in named | SKIP and not q.name.startswith("._")]
        for e in extra:
            print(f"FAIL {e}: on the image, not in the manifest")
        both = " (Ed25519 + ML-DSA-65)" if mldsa_pub else " (Ed25519)"
        ok = not bad and not extra
        print(f"{src.name}: {lines[1]}, {lines[2]}: {len(named)} files signed{both}, "
              f"{'the image is the signed build' if ok else 'NOT the signed build'}")
        return 0 if ok else 1


def main():
    a = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    a.add_argument("src", nargs="?")
    a.add_argument("out", nargs="?")
    a.add_argument("--priv", type=Path)
    a.add_argument("--check", type=Path)
    a.add_argument("--pub", type=Path)
    a.add_argument("--mldsa-key", type=Path)
    a.add_argument("--mldsa-pub", type=Path)
    a.add_argument("--resign", type=Path)
    a.add_argument("--verify-img", nargs=2, type=Path, metavar=("IMAGE", "OTA"))
    o = a.parse_args()
    if o.verify_img:
        keys = HERE / "keys"
        mp = o.mldsa_pub or (keys / "karotz_signing_pubkey_mldsa.pem" if not o.pub else None)
        sys.exit(verify_img(*o.verify_img, o.pub or keys / "karotz_signing_pubkey.h", mp))
    if o.check:
        if not o.pub:
            a.error("--check needs --pub (the Terrier's terrier/karotz_signing_pubkey.h)")
        sys.exit(check(o.check, o.pub, o.mldsa_pub))
    if o.resign:
        if not o.mldsa_key or not (o.resign / "manifest.sig").is_file():
            a.error("--resign needs --mldsa-key and a package signed with Ed25519")
        sign_mldsa(o.resign, o.mldsa_key)
        tar = write_tar(o.resign)
        print(f"{o.resign}: manifest.mldsa added; {tar} ({tar.stat().st_size} bytes)")
        return
    if not o.src or not o.out:
        a.error("give the key dir or image, and the out dir")
    make(Path(o.src), Path(o.out), o.priv, o.mldsa_key)


if __name__ == "__main__":
    os.umask(0o022)
    main()
