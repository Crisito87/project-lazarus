#!/usr/bin/env python3
"""Prepare the owner's PS3 disc-key folder for Lazarus (D-036).

Runs on the owner's PC. Reads a disc-key pack the owner obtained (a folder or .zip of Redump-style
`.dkey` files: 32 hex characters, or 16 raw bytes, one key per file) and writes one merged file,
LAZARUS_KEYS.txt, with one line per key:  <32 hex> <name>
Copy that file to LAZARUS/KEYS/ on the PS3 HDD or a USB drive.

Nothing is downloaded or uploaded. Keys are never printed.

Optional pre-check (--probe): given the first bytes of a file as the console returned it (for
example EBOOT.BIN copied from /dev_bdvd) and its start sector, report which key names turn it into
the documented header. A match proves both that the key is right and that the console returns the
disc's stored bytes, which is what Lazarus needs.

  python3 tools/lz_keys_prepare.py PACK [--out DIR] [--find TEXT ...] [--probe FILE --lba N]
"""
import argparse
import io
import os
import re
import sys
import zipfile

HEX32 = re.compile(rb"^\s*([0-9A-Fa-f]{32})\b(.*)$")
MAGICS = (b"SCE\x00\x00\x00\x00\x02", b"PS3LICDA")


def entries(src):
    """Yield (name, bytes) for every candidate key file in a folder or zip (nested zips included)."""
    def from_zip(zf, prefix=""):
        for info in zf.infolist():
            if info.is_dir() or info.file_size > 1 << 20:
                continue
            data = zf.read(info)
            if info.filename.lower().endswith(".zip"):
                yield from from_zip(zipfile.ZipFile(io.BytesIO(data)), prefix + info.filename + "/")
            else:
                yield prefix + info.filename, data
    if os.path.isdir(src):
        for root, _, files in os.walk(src):
            for f in sorted(files):
                p = os.path.join(root, f)
                if f.lower().endswith(".zip"):
                    with zipfile.ZipFile(p) as zf:
                        yield from from_zip(zf, os.path.relpath(p, src) + "/")
                elif os.path.getsize(p) <= 1 << 20:
                    with open(p, "rb") as h:
                        yield os.path.relpath(p, src), h.read()
    else:
        with zipfile.ZipFile(src) as zf:
            yield from from_zip(zf)


def keys_in(name, data):
    """Return [(key16, label)] found in one file."""
    base = os.path.splitext(os.path.basename(name))[0]
    if len(data) == 16 and name.lower().endswith((".dkey", ".key")):
        return [(data, base)]
    out = []
    for line in data.splitlines():
        m = HEX32.match(line)
        if m:
            rest = m.group(2).decode("utf-8", "replace").strip()
            out.append((bytes.fromhex(m.group(1).decode()), rest or base))
    return out


def clean(label):
    label = re.sub(r"[\x00-\x1f\x7f]", " ", label).strip()
    return label[:200] or "unnamed"


def aes_block_decrypt(key, block):
    try:
        from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
    except ImportError:
        sys.exit("--probe needs the Python 'cryptography' package")
    d = Cipher(algorithms.AES(key), modes.ECB()).decryptor()
    return d.update(block) + d.finalize()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("pack", help="folder or .zip with the disc-key pack")
    ap.add_argument("--out", default="LAZARUS/KEYS", help="output folder (default LAZARUS/KEYS)")
    ap.add_argument("--find", action="append", default=[], help="report key names containing TEXT")
    ap.add_argument("--probe", help="first sector(s) of a disc file as the console returned it")
    ap.add_argument("--lba", type=int, help="start sector of that file on the disc")
    a = ap.parse_args()
    if bool(a.probe) != (a.lba is not None):
        ap.error("--probe and --lba go together")

    keys, files, rejected, dup = {}, 0, 0, 0
    for name, data in entries(a.pack):
        files += 1
        found = keys_in(name, data)
        if not found:
            rejected += 1
        for k, label in found:
            if k in keys:
                dup += 1
            else:
                keys[k] = clean(label)
    if not keys:
        sys.exit(f"No keys found in {a.pack} ({files} files read).")

    os.makedirs(a.out, exist_ok=True)
    out = os.path.join(a.out, "LAZARUS_KEYS.txt")
    tmp = out + ".tmp"
    with open(tmp, "w", encoding="utf-8", newline="\n") as h:
        for k, label in sorted(keys.items(), key=lambda kv: kv[1].lower()):
            h.write(f"{k.hex().upper()} {label}\n")
    os.replace(tmp, out)
    print(f"{len(keys)} keys written to {out}  ({files} files read, {rejected} without a key, {dup} duplicates)")

    for text in a.find:
        hits = [label for label in keys.values() if text.lower() in label.lower()]
        print(f"names containing {text!r}: {len(hits)}")
        for label in sorted(hits)[:50]:
            print("   ", label)

    if a.probe:
        with open(a.probe, "rb") as h:
            first = h.read(16)
        if len(first) < 16:
            sys.exit("--probe file is shorter than 16 bytes")
        iv = a.lba.to_bytes(16, "big")
        hits = []
        for k, label in keys.items():
            plain = bytes(x ^ y for x, y in zip(aes_block_decrypt(k, first), iv))
            if any(plain.startswith(m) for m in MAGICS):
                hits.append(label)
        if hits:
            print(f"PROBE: {len(hits)} key(s) decrypt the sample at sector {a.lba} to a valid header:")
            for label in hits:
                print("   ", label)
            print("The console returns this disc's stored bytes and the pack has its key: Lazarus can decrypt it.")
        else:
            print(f"PROBE: no key in the pack decrypts the sample at sector {a.lba}.")
            print("Either the pack lacks this disc's key, or the console does not return the stored bytes.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
