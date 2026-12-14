"""D-036: owner-supplied disc key -> verified decrypted ISO (LAZR00007) on the lv2 simulator.

Fixture: a synthetic plaintext PS3 game tree is mastered into ISO 9660 + Joliet (genisoimage) with a
sector-0 table marking [0, first USRDIR sector) unencrypted. The simulated disc stores the encrypted
region as AES-128-CBC per sector (IV = sector number), with a random test key generated here; the
console returns those stored bytes (dev_bdvd.raw and the mounted files). No real disc, key or game
content is used. Checks: key selection from a pack, nothing written without a key, read-error resume,
retries, split parts, readback, comparison with an earlier backup, no overwrite, key never written.
"""
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

out = Path(sys.argv[1])
SECTOR = 2048
TITLE = "BLJM99998"
MIB = 1 << 20
KEY = os.urandom(16)
OTHERS = [os.urandom(16) for _ in range(299)]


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
    # two unencrypted regions like a real disc: [0, first-1] and the final sector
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


def fresh(name):
    root = out/name
    for d in ("dev_hdd0", "dev_usb001"):
        (root/d).mkdir(parents=True)
    make_disc(root, ENC, T)
    return root


def keys_txt(root, keys, where="dev_usb001"):
    d = root/where/"LAZARUS/KEYS"
    d.mkdir(parents=True, exist_ok=True)
    lines = [f"{k.hex().upper()} Game {i} (Japan)" for i, k in enumerate(keys)]
    (d/"LAZARUS_KEYS.txt").write_text("\n".join(lines) + "\n")
    return d


def run(root, name, extra=None, script="W5 X R W5", expect_rc=0):
    env = dict(os.environ, LZ_SIM_ROOT=str(root), LZ_SIM_RES="480", LZ_SIM_SCRIPT=script,
               LZ_SIM_WAIT_LIMIT="2", LZ_SIM_DEC_PART=str(MIB), **(extra or {}))
    with (out/(name + ".stderr")).open("wb") as err:
        rc = subprocess.run([str(out/"lazsim")], env=env, stderr=err, timeout=600).returncode
    assert rc == expect_rc, (name, rc)
    if expect_rc:
        return None
    reps = sorted((root/"dev_hdd0/LAZARUS").glob("REPORT-*.txt"), key=lambda p: p.stat().st_mtime_ns)
    return reps[-1].read_text()


def placed(root):
    return sorted((root/"dev_hdd0/PS3ISO").glob(f"{TITLE}-LAZARUS.iso.*"), key=lambda p: int(p.suffix[1:]))


def no_key_written(root):
    """Neither the right key nor any other key appears in anything Lazarus wrote."""
    needles = [k.hex().encode() for k in [KEY] + OTHERS[:20]] + [k.hex().upper().encode() for k in [KEY] + OTHERS[:20]] + [KEY]
    for p in root.rglob("*"):
        if p.is_file() and "KEYS" not in p.parts and p.name != "dev_bdvd.raw":
            data = p.read_bytes()
            assert not any(n in data for n in needles), f"key material in {p}"


work = out/"dec"
work.mkdir()
PLAIN, T, FIRST, LAST = master(work)
ENC = encrypt(PLAIN, FIRST, LAST, KEY)
VOLUME = len(PLAIN)
assert VOLUME > 3 * MIB, VOLUME
NPARTS = (VOLUME + MIB - 1) // MIB

# 1. no key folder: nothing decrypted, nothing written, waits for re-insertion
root = fresh("nofolder")
text = run(root, "nofolder")
assert "disc_key=NO_KEY_FOLDER" in text and "representation=SYSTEMATIC_HEADER_MISMATCH" in text, text
assert "eject=NOT_TRIED" in text and not (root/"EJECTED").exists(), text   # waiting for re-insertion
assert not (root/"dev_hdd0/PS3ISO").exists() and not list((root/"dev_hdd0/LAZARUS").glob("*-ISO")), text
print("PASS no LAZARUS/KEYS folder: nothing decrypted or written; re-insertion wait as before")

# 2. a pack without this disc's key: every key tested, refused, nothing written, no key in the report
root = fresh("nomatch")
keys_txt(root, OTHERS)
(root/"dev_usb001/LAZARUS/KEYS/Other (USA).dkey").write_bytes(OTHERS[0])
text = run(root, "nomatch")
assert "disc_key=NO_MATCHING_KEY" in text and "keys_tested=300" in text and "key_files=2" in text, text
assert not (root/"EJECTED").exists(), text
assert not (root/"dev_hdd0/PS3ISO").exists(), text
no_key_written(root)
print("PASS 300 non-matching keys (merged list + binary .dkey): all tested, refused, nothing written")

# 3. the key is in the pack; an earlier consistent partial backup exists; the image is split in parts
root = fresh("match")
keys_txt(root, OTHERS[:150] + [KEY] + OTHERS[150:])
bk = root/"dev_usb001/PS3ISO"; bk.mkdir(parents=True)
(bk/"MY GAME.iso.0").write_bytes(PLAIN[:2 * MIB])               # first part only, like the owner's
before = {p: hashlib.sha256(p.read_bytes()).hexdigest() for p in [bk/"MY GAME.iso.0", root/"dev_bdvd.raw"]}
text = run(root, "match")
assert "action=RECOVER outcome=COMPLETE" in text, text
assert "disc_key=MATCHED" in text and "raw_match=YES" in text and "logical_match=YES" in text, text
assert "label=Game 150 (Japan)" in text and "keys_tested=" in text, text
assert "decrypted_image=PLACED" in text and "decrypted_image_check=READY" in text, text
assert "eject=DONE" in text and (root/"EJECTED").read_text().count("\n") == 1, text   # D-037
assert "readback=MATCHES_WRITE_JOURNAL content_checks=READY independent_reference=EARLIER_BACKUP_EQUAL_WHERE_PRESENT" in text, text
assert f"earlier_owner_backup=INCOMPLETE path=/dev_usb001/PS3ISO/MY GAME.iso.0" in text and "compare=EQUAL" in text, text
assert f"bytes={2 * MIB} different_sectors=0" in text, text
parts = placed(root)
assert len(parts) == NPARTS and all(p.stat().st_size == MIB for p in parts[:-1]), [p.stat().st_size for p in parts]
assert b"".join(p.read_bytes() for p in parts) == PLAIN, "decrypted image differs from the plaintext master"
assert all(hashlib.sha256(p.read_bytes()).hexdigest() == h for p, h in before.items()), "owner backup or disc changed"
no_key_written(root)
print(f"PASS key found among 300, image decrypted in {NPARTS} parts, read back, checked, identical to the "
      "plaintext master and to the earlier backup; placed in PS3ISO; key never written")

# 3b. the decrypt screen shows a live speed, elapsed time and ETA (hardware run of BLUS30214, f2f7ff6:
#     "Read 0.0 MiB/s | elapsed 00:00:00" at 25% because the elapsed time was only set at the end)
import re
sroot = fresh("screen")
keys_txt(sroot, [KEY])
screen = out/"screen-text.txt"
stext = run(sroot, "screen", {"LZ_SIM_TEXT": str(screen), "LZ_SIM_RAW_DELAY_US": "40000"})
assert "action=RECOVER outcome=COMPLETE" in stext and "decrypted_image=PLACED" in stext, stext
lines = [l.split("|", 1)[1] for l in screen.read_text().splitlines() if "|" in l]
pat = re.compile(r"^Read (\d+\.\d) MiB/s \| elapsed (\d\d):(\d\d):(\d\d)(?: \| ETA ~(\d\d):(\d\d):(\d\d))?$")
rows = [m.groups() for m in map(pat.match, lines) if m]
assert rows, "no decrypt speed line on screen"
speeds = [float(g[0]) for g in rows]
secs = [int(g[1]) * 3600 + int(g[2]) * 60 + int(g[3]) for g in rows]
etas = [g for g in rows if g[4] is not None]
assert max(speeds) > 0.0, rows[:5]
assert secs == sorted(secs) and max(secs) >= 1, (secs[:3], secs[-3:])
assert etas, "no ETA shown while decrypting"
heads = {l for l in lines if l.startswith("Disc BLJM99998")}
assert any(l.endswith("| ISO in PS3ISO") for l in heads), heads
assert not any("JB Folder" in l for l in heads), heads     # never claims a folder for a keyed rip
assert not any("Output Format" in l for l in lines), "the menu still offers a format that cannot be chosen"
assert "it needs your disc key -> ISO in PS3ISO" in lines, "the menu does not say what decides the output"
print(f"PASS decrypt screen: speed up to {max(speeds)} MiB/s, elapsed reaches {max(secs)} s, ETA shown on "
      f"{len(etas)} of {len(rows)} progress frames")

# 4. second Recover Disc: the placed image is found and verified; nothing is decrypted again
mt = [p.stat().st_mtime_ns for p in parts]
text = run(root, "match-again")
assert "owner_backup=READY" in text and f"/dev_hdd0/PS3ISO/{TITLE}-LAZARUS.iso.0" in text, text
assert "decrypted_image=" not in text and [p.stat().st_mtime_ns for p in parts] == mt, text
print("PASS second run: placed image verified as a READY backup; no second decryption")

# 5. unreadable sector: stops with progress kept; the next run resumes and completes
root = fresh("readerr")
keys_txt(root, [KEY])
bad = 2 * 512 + 7
text = run(root, "readerr-1", {"LZ_SIM_RAW_FAIL": f"{bad}:1000"})
assert "decrypted_image=READ_ERROR" in text and f"unreadable_lba={bad}" in text and "outcome=BLOCKED" in text, text
assert not (root/"dev_hdd0/PS3ISO").exists(), text
text = run(root, "readerr-2")
assert "decrypted_image=PLACED" in text and f"resumed_from={2 * MIB}" in text, text
assert b"".join(p.read_bytes() for p in placed(root)) == PLAIN
print("PASS unreadable sector: BLOCKED with progress kept, resumed from 2 MiB, completed identical")

# 6. transient read errors are retried
root = fresh("retry")
keys_txt(root, [KEY])
text = run(root, "retry", {"LZ_SIM_RAW_FAIL": f"{FIRST + 40}:2"})
assert "decrypted_image=PLACED" in text and "retries=2\n" in text, text
assert b"".join(p.read_bytes() for p in placed(root)) == PLAIN
print("PASS transient read errors retried; image identical")

# 7. an earlier backup that disagrees inside the encrypted area: not placed, nothing changed
root = fresh("differs")
keys_txt(root, [KEY])
bk = root/"dev_usb001/PS3ISO"; bk.mkdir(parents=True)
wrong = bytearray(PLAIN[:3 * MIB]); wrong[(FIRST + 3) * SECTOR + 100] ^= 0xFF
(bk/"MY GAME.iso.0").write_bytes(bytes(wrong))
text = run(root, "differs")
assert "decrypted_image=EARLIER_BACKUP_DIFFERS" in text and "compare=DIFFERENT" in text, text
assert f"first_different_lba={FIRST + 3}" in text and "outcome=PARTIAL" in text, text
assert not (root/"dev_hdd0/PS3ISO").exists() and (bk/"MY GAME.iso.0").read_bytes() == bytes(wrong)
print("PASS earlier backup differs in one sector: image kept in LAZARUS, not placed; backup untouched")

# 8. a file with the image's name already in PS3ISO is never overwritten
root = fresh("exists")
keys_txt(root, [KEY])
d = root/"dev_hdd0/PS3ISO"; d.mkdir(parents=True)
(d/f"{TITLE}-LAZARUS.iso.0").write_bytes(b"not an image")
text = run(root, "exists")
assert "decrypted_image=TARGET_EXISTS" in text and "outcome=BLOCKED" in text, text
assert (d/f"{TITLE}-LAZARUS.iso.0").read_bytes() == b"not an image"
print("PASS an existing PS3ISO file with the image's name is never overwritten")


def staged(root):
    return sorted((root/"dev_hdd0/LAZARUS").glob(f"{TITLE}-*-ISO/{TITLE}-LAZARUS.iso.*"))


def visible(root):
    return (root/"dev_hdd0/PS3ISO"/f"{TITLE}-LAZARUS.iso.0").exists()


def owner_backup(root, data):
    bk = root/"dev_usb001/PS3ISO"; bk.mkdir(parents=True)
    (bk/"MY GAME.iso.0").write_bytes(data)
    return bk/"MY GAME.iso.0"


# 9. B1: the earlier backup becomes unreadable after 2 MiB matched -> incomplete, never EQUAL, not placed;
#    the staged image is kept and the next run (readable again) completes the comparison and places it
root = fresh("cmp-incomplete")
keys_txt(root, [KEY])
ob = owner_backup(root, PLAIN[:3 * MIB])
text = run(root, "cmp-incomplete-1", {"LZ_SIM_CMP_FAIL_AT": str(2 * MIB + 1)})
assert "decrypted_image=EARLIER_BACKUP_COMPARE_INCOMPLETE" in text and "compare=INCOMPLETE" in text, text
assert "compare=EQUAL" not in text and "outcome=PARTIAL" in text and "independent_reference=NOT_TESTED" in text, text
assert not (root/"dev_hdd0/PS3ISO").exists() and len(staged(root)) == NPARTS, text
assert ob.read_bytes() == PLAIN[:3 * MIB]
text = run(root, "cmp-incomplete-2")
assert "decrypted_image=PLACED" in text and "compare=EQUAL" in text and f"bytes={3 * MIB} different_sectors=0" in text, text
assert b"".join(p.read_bytes() for p in placed(root)) == PLAIN
print("PASS comparison cut short by an unreadable earlier backup: INCOMPLETE, not placed, image kept; "
      "next run compares fully and places")

# 10. B1: a difference found before the comparison breaks off stays disqualifying
root = fresh("cmp-diff-then-fail")
keys_txt(root, [KEY])
wrong = bytearray(PLAIN[:3 * MIB]); wrong[(FIRST + 3) * SECTOR + 100] ^= 0xFF
owner_backup(root, bytes(wrong))
text = run(root, "cmp-diff-then-fail", {"LZ_SIM_CMP_FAIL_AT": str(MIB + 1)})
assert "decrypted_image=EARLIER_BACKUP_DIFFERS" in text and "compare=DIFFERENT" in text, text
assert f"first_different_lba={FIRST + 3}" in text and not (root/"dev_hdd0/PS3ISO").exists(), text
print("PASS difference found, then the comparison fails: still DIFFERENT, not placed")

# 11. B2: power loss after 2 of the part moves: no image visible; next run re-reads and finishes
root = fresh("crash")
keys_txt(root, [KEY])
run(root, "crash-1", {"LZ_SIM_PLACE_CRASH": "2"}, expect_rc=7)
moved = sorted(p.name for p in (root/"dev_hdd0/PS3ISO").glob("*"))
assert moved == sorted(f"{TITLE}-LAZARUS.iso.{i}" for i in (NPARTS - 1, NPARTS - 2)), moved
assert not visible(root) and len(staged(root)) == NPARTS - 2
assert list((root/"dev_hdd0/LAZARUS").glob("*-ISO/PLACING.LZU"))
text = run(root, "crash-2")
assert "decrypted_image=PLACED" in text and "outcome=COMPLETE" in text and "disc_key=" not in text, text
assert b"".join(p.read_bytes() for p in placed(root)) == PLAIN and not staged(root)
assert not list((root/"dev_hdd0/LAZARUS").glob("*-ISO/PLACING.LZU"))
no_key_written(root)
print("PASS interrupted after 2 part moves: no image visible; next run re-read every part against the "
      "journal and finished the moves without decrypting again")

# 12. B2: a moved part damaged after the interruption is not placed and nothing else moves
root = fresh("crash-corrupt")
keys_txt(root, [KEY])
run(root, "crash-corrupt-1", {"LZ_SIM_PLACE_CRASH": "1"}, expect_rc=7)
last = root/"dev_hdd0/PS3ISO"/f"{TITLE}-LAZARUS.iso.{NPARTS - 1}"
b = bytearray(last.read_bytes()); b[5] ^= 1; last.write_bytes(bytes(b))
text = run(root, "crash-corrupt-2")
assert "decrypted_image=PLACEMENT_INTERRUPTED" in text and "does not match its journal" in text, text
assert "outcome=BLOCKED" in text and not visible(root) and len(staged(root)) == NPARTS - 1, text
print("PASS a part damaged after the interruption: refused, nothing more moved, no image visible")

# 13. B2: a file appears in PS3ISO under a part's name during the interruption: never overwritten
root = fresh("crash-conflict")
keys_txt(root, [KEY])
run(root, "crash-conflict-1", {"LZ_SIM_PLACE_CRASH": "1"}, expect_rc=7)
squat = root/"dev_hdd0/PS3ISO"/f"{TITLE}-LAZARUS.iso.0"
squat.write_bytes(b"someone else's file")
text = run(root, "crash-conflict-2")
assert "decrypted_image=PLACEMENT_INTERRUPTED" in text and "Nothing was overwritten or moved" in text, text
assert squat.read_bytes() == b"someone else's file" and len(staged(root)) == NPARTS - 1, text
print("PASS a PS3ISO file with a part's name after the interruption: untouched, explicit stop")

# 14. B2: a rename fails mid-placement: explicit stop, no image visible; the next run finishes
root = fresh("rename-fail")
keys_txt(root, [KEY])
text = run(root, "rename-fail-1", {"LZ_SIM_PLACE_FAIL": "1"})
assert "decrypted_image=PLACEMENT_INTERRUPTED" in text and "Moving image part" in text and "outcome=BLOCKED" in text, text
assert not visible(root)
text = run(root, "rename-fail-2")
assert "decrypted_image=PLACED" in text and b"".join(p.read_bytes() for p in placed(root)) == PLAIN, text
print("PASS a failed part move: BLOCKED with no visible image; next run completes the placement")

# 15. labels from the owner's key list cannot inject control characters into the report or the screen
root = fresh("label")
d = keys_txt(root, [KEY])
(d/"LAZARUS_KEYS.txt").write_text(f"{KEY.hex()} Evil\x1b[2J\x07Game\rnote=FAKE\n")
text = run(root, "label")
assert "label=Evil?[2J?Game?note=FAKE\n" in text and "decrypted_image=PLACED" in text, text
for p in (root/"dev_hdd0/LAZARUS").rglob("*"):
    if p.is_file() and p.name != "DECRYPT.LZU":          # the journal is binary (block hashes)
        assert b"\x1b" not in p.read_bytes() and b"\x07" not in p.read_bytes(), p
print("PASS control characters in an owner-supplied key label are neutralised in the report")
