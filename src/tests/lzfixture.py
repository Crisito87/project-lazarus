"""Synthetic encrypted PS3 disc used by test_lazarus_raw.py and test_lazarus_perf.py (same layout as
test_lazarus_decrypt.py): ISO 9660 + Joliet mastered with genisoimage, a sector-0 region table, AES-128-CBC per
sector with a random test key. No real disc, key or game data."""
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

SECTOR = 2048
TITLE = "BLJM99998"
MIB = 1 << 20
KEY = os.urandom(16)
OTHERS = [os.urandom(16) for _ in range(20)]
SAMPLES = {0, 16, 17, 32, 64, 1024}


def stream(n, salt):
    blocks, i = [], 0
    while sum(map(len, blocks)) < n:
        blocks.append(hashlib.sha256(b"%d:%d" % (salt, i)).digest()); i += 1
    return b"".join(blocks)[:n]


def sfo(title):
    b = bytearray(160)
    b[:4] = b"\0PSF"
    struct.pack_into("<III", b, 8, 68, 112, 3)
    struct.pack_into("<HHIII", b, 20, 0, 0x204, 10, 10, 0)
    struct.pack_into("<HHIII", b, 36, 9, 0x204, 6, 6, 16)
    struct.pack_into("<HHIII", b, 52, 17, 0x204, 3, 3, 32)
    b[68:94] = b"TITLE_ID\0VERSION\0CATEGORY\0"
    b[112:122], b[128:134], b[144:147] = title.encode() + b"\0", b"01.00\0", b"DG\0"
    return bytes(b)


FILES = {
    "PS3_DISC.SFB": b".SFB" + stream(1532, 1),
    "PS3_GAME/PARAM.SFO": sfo(TITLE),
    "PS3_GAME/ICON0.PNG": b"\x89PNG" + stream(70000, 2),
    "PS3_GAME/USRDIR/EBOOT.BIN": b"SCE\0\0\0\0\x02" + stream(300001, 4),
    "PS3_GAME/USRDIR/data/sound/m0001.sgd": b"SGXD" + stream(90000, 5),
    "PS3_GAME/USRDIR/data/movie/op.pam": b"PAMF" + stream(1400003, 6),
    "PS3_GAME/USRDIR/data/big.dat": stream(2 * MIB + 12345, 7),
    "PS3_GAME/USRDIR/data/empty.bin": b"",
}


def tree(iso):
    def sec(n, c=1):
        return iso[n * SECTOR:(n + c) * SECTOR]
    for s in range(16, 32):
        b = sec(s)
        if b[0] == 2 and b[88:91] in (b"%/@", b"%/C", b"%/E"):
            root = b[156:190]; break
    res, todo = {}, [("", struct.unpack_from("<I", root, 2)[0], struct.unpack_from("<I", root, 10)[0])]
    while todo:
        pre, lba, size = todo.pop()
        d, off = sec(lba, (size + SECTOR - 1) // SECTOR), 0
        while off < size:
            n = d[off]
            if not n:
                off = (off // SECTOR + 1) * SECTOR; continue
            r = d[off:off + n]; off += n
            name = r[33:33 + r[32]]
            if name in (b"\0", b"\1"):
                continue
            p = (pre + "/" if pre else "") + name.decode("utf-16-be").split(";")[0]
            if r[25] & 2:
                todo.append((p, struct.unpack_from("<I", r, 2)[0], struct.unpack_from("<I", r, 10)[0]))
            else:
                res.setdefault(p, []).append((struct.unpack_from("<I", r, 2)[0], struct.unpack_from("<I", r, 10)[0]))
    return res


def master(work):
    src = work/"src"
    for rel, data in FILES.items():
        (src/rel).parent.mkdir(parents=True, exist_ok=True)
        (src/rel).write_bytes(data)
    sort = work/"sort.txt"
    sort.write_text("".join(f"{src/rel} {0 if '/USRDIR/' in rel else 100}\n" for rel in FILES))
    iso = work/"image.iso"
    subprocess.run(["genisoimage", "-quiet", "-J", "-joliet-long", "-sort", str(sort), "-o", str(iso), str(src)], check=True)
    image = bytearray(iso.read_bytes())
    t = tree(bytes(image))
    first = min(lba for rel, ext in t.items() if "/USRDIR/" in rel for lba, z in ext if z)
    last = len(image) // SECTOR - 1
    struct.pack_into(">II", image, 0, 2, 0)
    struct.pack_into(">IIII", image, 8, 0, first - 1, last, last)
    return bytes(image), t, first, last


def encrypt(image, first, last, key):
    b = bytearray(image)
    for s in range(first, last):
        e = Cipher(algorithms.AES(key), modes.CBC(s.to_bytes(16, "big"))).encryptor()
        b[s * SECTOR:(s + 1) * SECTOR] = e.update(bytes(b[s * SECTOR:(s + 1) * SECTOR])) + e.finalize()
    return bytes(b)


def make_disc(root, enc, t):
    disc = root/"dev_bdvd"
    if disc.exists():
        shutil.rmtree(disc)
    for rel, ext in t.items():
        (disc/rel).parent.mkdir(parents=True, exist_ok=True)
        (disc/rel).write_bytes(b"".join(enc[l * SECTOR:l * SECTOR + z] for l, z in ext))
    (root/"dev_bdvd.raw").write_bytes(enc)


