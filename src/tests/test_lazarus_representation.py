"""Representation gate, re-insertion and owner-backup verification (LAZR00007) on the lv2 simulator.

Fixture: a plaintext PS3 game tree is mastered into an ISO 9660 + Joliet image (genisoimage) with
the PS3 sector-0 table marking [0, first USRDIR sector) unencrypted. The simulated *undecrypted*
disc returns the encrypted region transformed per sector (a test-only keyed XOR standing in for
"bytes not decrypted by the console"); its unencrypted region is returned unchanged. The owner
backup is the plaintext image, split into NAME.iso.0, .1, ... No real disc content is used.
"""
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import time

out = Path(sys.argv[1])
SECTOR = 2048
TITLE = "BLJM99999"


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


def plaintext_files():
    return {
        "PS3_DISC.SFB": b".SFB" + stream(1532, 1),
        "PS3_GAME/PARAM.SFO": sfo(TITLE),
        "PS3_GAME/ICON0.PNG": b"\x89PNG" + stream(70000, 2),
        "PS3_GAME/SND0.AT3": b"RIFF" + stream(40000, 3),
        "PS3_GAME/USRDIR/EBOOT.BIN": b"SCE\0" + stream(300001, 4),
        "PS3_GAME/USRDIR/data/sound/m0001.sgd": b"SGXD" + stream(90000, 5),
        "PS3_GAME/USRDIR/data/movie/op.pam": b"PAMF" + stream(400003, 6),
        "PS3_GAME/USRDIR/data/misc.dat": stream(65536 * 3 + 7, 7),
        "PS3_GAME/USRDIR/data/empty.bin": b"",
    }


def tree(iso):
    """Joliet tree of an image: {path: [(lba, size), ...]}."""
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


def master(files, work):
    src = work/"src"
    if src.exists():
        shutil.rmtree(src)
    for rel, data in files.items():
        (src/rel).parent.mkdir(parents=True, exist_ok=True)
        (src/rel).write_bytes(data)
    sort = work/"sort.txt"
    sort.write_text("".join(f"{src/rel} {0 if '/USRDIR/' in rel else 100}\n" for rel in files))
    iso = work/"image.iso"
    subprocess.run(["genisoimage", "-quiet", "-J", "-joliet-long", "-sort", str(sort), "-o", str(iso), str(src)], check=True)
    image = bytearray(iso.read_bytes())
    t = tree(bytes(image))
    first = min(lba for rel, ext in t.items() if "/USRDIR/" in rel for lba, _ in ext if _)
    volume = len(image) // SECTOR
    struct.pack_into(">II", image, 0, 1, 0)
    struct.pack_into(">II", image, 8, 0, first - 1)   # one unencrypted region: [0, first-1]
    return bytes(image), t, first, volume


def undecrypted(image, first):
    """Disc-side representation: encrypted-region sectors transformed, unencrypted ones unchanged."""
    out_b = bytearray(image)
    for s in range(first, len(image) // SECTOR):
        k = stream(SECTOR, 100000 + s)
        blk = out_b[s * SECTOR:(s + 1) * SECTOR]
        out_b[s * SECTOR:(s + 1) * SECTOR] = bytes(a ^ b for a, b in zip(blk, k))
    return bytes(out_b)


def disc_from(image, t, root):
    disc = root/"dev_bdvd"
    if disc.exists():
        shutil.rmtree(disc)
    for rel, ext in t.items():
        (disc/rel).parent.mkdir(parents=True, exist_ok=True)
        (disc/rel).write_bytes(b"".join(image[l * SECTOR:l * SECTOR + z] for l, z in ext))
    return disc


def put_backup(image, root, name, part, keep_below=None):
    d = root/"dev_usb001/PS3ISO"
    if d.exists():
        shutil.rmtree(d)
    d.mkdir(parents=True)
    parts = [image[i:i + part] for i in range(0, len(image), part)]
    if keep_below is not None:  # the copy ends before this byte: later parts are missing
        parts = parts[:(keep_below + part - 1) // part]
    for i, b in enumerate(parts):
        (d/f"{name}.iso.{i}").write_bytes(b)
    return d, len(parts)


def run(root, name, script, **extra):
    env = dict(os.environ, LZ_SIM_ROOT=str(root), LZ_SIM_RES="480", LZ_SIM_SCRIPT=script, **extra)
    with (out/(name + ".stderr")).open("wb") as err:
        subprocess.run([str(out/"lazsim")], env=env, stderr=err, check=True, timeout=300)


def last_report(root):
    reps = sorted((root/"dev_hdd0/LAZARUS").glob("**/REPORT-*.txt"), key=lambda p: p.stat().st_mtime_ns)
    return reps[-1].read_text()


def field(text, key):
    for tok in text.split():
        if tok.startswith(key + "="):
            return tok.split("=", 1)[1]
    raise AssertionError((key, text))


work = out/"rep"
root = out/"rep-console"
(root/"dev_hdd0").mkdir(parents=True)
work.mkdir()
files = plaintext_files()
image, t, first, volume = master(files, work)
assert len(image) % SECTOR == 0 and first > 20
disc_bytes = undecrypted(image, first)
plain_tree = disc_from(image, t, work/"plain-disc")  # what a decrypting console would return
disc_from(disc_bytes, t, root)              # what this console returns
job = root/f"dev_hdd0/LAZARUS/{TITLE}-0100"

# 1. undecrypted disc, no backup: nothing stored, waits for re-insertion
run(root, "undecrypted-nobackup", "W5 X R W5", LZ_SIM_WAIT_LIMIT="20")
text = last_report(root)
assert "outcome=CANCELLED" in text and "representation=SYSTEMATIC_HEADER_MISMATCH" in text, text
assert "eboot_sce=NO" in text and "owner_backup=NONE_FOUND" in text, text
assert field(text, "top_level_headers_ok") == "4/4" and field(text, "game_data_headers_ok") == "0/3", text
assert not job.exists() or not any((job/"maps").glob("*")), "undecrypted bytes must never be stored as a backup"
print("PASS undecrypted game data detected from headers; nothing acquired; waits for re-insertion")

# 2. incomplete owner backup (last part missing): reported precisely, not used
part = 64 * SECTOR
cut = t["PS3_GAME/USRDIR/data/movie/op.pam"][0][0] * SECTOR + 1
bdir, nparts = put_backup(image, root, "MY GAME", part, keep_below=cut)
before = {p: (p.stat().st_mtime_ns, hashlib.sha256(p.read_bytes()).hexdigest()) for p in bdir.iterdir()}
run(root, "backup-incomplete", "W5 X R W5", LZ_SIM_WAIT_LIMIT="5")
text = last_report(root)
total_parts = (len(image) + part - 1) // part
assert "owner_backup=INCOMPLETE" in text and f"parts={nparts}/{total_parts}" in text, text
assert "missing_in_backup 400007 PS3_GAME/USRDIR/data/movie/op.pam" in text and "outcome=CANCELLED" in text, text
assert "unresolved" not in text and field(text, "files") == "9", text
print(f"PASS incomplete owner backup reported ({nparts}/{total_parts} parts), not used")

# 3. complete backup that matches the disc: READY, mount path given, every file hashed
bdir, nparts = put_backup(image, root, "MY GAME", part)
before = {p: (p.stat().st_mtime_ns, hashlib.sha256(p.read_bytes()).hexdigest()) for p in bdir.iterdir()}
run(root, "backup-ready", "W5 X R W5")
text = last_report(root)
assert "action=RECOVER outcome=COMPLETE" in text and "owner_backup=READY" in text, text
assert "path=/dev_usb001/PS3ISO/MY GAME.iso.0" in text and "sfo_identical=YES" in text, text
assert field(text, "unencrypted_files_equal") == "4" and field(text, "different") == "0", text
for rel, data in files.items():
    line = f"B {hashlib.sha256(data).hexdigest()} {hashlib.md5(data).hexdigest()} {len(data)} {rel}"
    assert line in text, line
assert "reference=NOT_TESTED" in text
after = {p: (p.stat().st_mtime_ns, hashlib.sha256(p.read_bytes()).hexdigest()) for p in bdir.iterdir()}
assert after == before, "the owner backup must never be modified"
assert not job.exists() or not any((job/"maps").glob("*"))
print("PASS matching owner backup verified (layout, unencrypted files vs disc, headers, SHA-256/MD5); untouched")

# 4. reference MD5 list from the owner: MATCHED, then a wrong entry is a MISMATCH
refdir = root/"dev_hdd0/LAZARUS/REFERENCE"
refdir.mkdir(parents=True, exist_ok=True)
ref = refdir/f"{TITLE}-0100.md5"
ref.write_text(f"{hashlib.md5(files['PS3_DISC.SFB']).hexdigest()}  PS3_DISC.SFB\n" * len(files))
run(root, "duplicate-reference", "W5 X R W5", LZ_SIM_WAIT_LIMIT="2")
assert "reference=MISMATCH" in last_report(root)
ref.write_text("".join(f"{hashlib.md5(d).hexdigest()}  {r}\n" for r, d in files.items()))
run(root, "reference-matched", "W5 X R W5")
text = last_report(root)
assert "owner_backup=READY" in text and "reference=MATCHED" in text, text
ref.write_text(ref.read_text().replace(hashlib.md5(files["PS3_GAME/USRDIR/EBOOT.BIN"]).hexdigest(), "0" * 32))
run(root, "reference-mismatch", "W5 X R W5", LZ_SIM_WAIT_LIMIT="5")
text = last_report(root)
assert "owner_backup=MISMATCH" in text and "reference=MISMATCH" in text and "outcome=CANCELLED" in text, text
ref.unlink()
print("PASS owner-supplied MD5 reference: MATCHED, and one wrong hash makes the backup MISMATCH")

# 5. a backup whose unencrypted region differs from this disc is rejected
bad = bytearray(image)
icon = t["PS3_GAME/ICON0.PNG"][0][0] * SECTOR + 1000
bad[icon] ^= 1
put_backup(bytes(bad), root, "MY GAME", part)
run(root, "backup-mismatch", "W5 X R W5", LZ_SIM_WAIT_LIMIT="5")
text = last_report(root)
assert "owner_backup=MISMATCH" in text and field(text, "different") == "1", text
print("PASS backup differing from the disc in an unencrypted file is rejected")
bad[:4] = bytes(4)
put_backup(bytes(bad), root, "MY GAME", part)
run(root, "no-regions", "W5 X R W5", LZ_SIM_WAIT_LIMIT="2")
assert "owner_backup=MISMATCH" in last_report(root)

# F1/G1: update directory exists but mounted file is hidden. Never waive ISO coverage.
update = "PS3_UPDATE/PS3UPDAT.PUP"
with_update, _, _, _ = master({**files, update: b"SCEUF" + bytes(9000)}, work)
(root/"dev_bdvd/PS3_UPDATE").mkdir()
(plain_tree/"PS3_UPDATE").mkdir()
bdir, n = put_backup(with_update, root, "UPDATE", part)
run(root, "iso-only-update", "W5 X R W5", LZ_SIM_WAIT_LIMIT="2")
text = last_report(root)
assert "iso_only_update=YES" in text and "owner_backup=READY" in text and "hashed=10" in text, text
tail = bdir/f"UPDATE.iso.{n-1}"
tail.write_bytes(tail.read_bytes()[:-1])
run(root, "short-tail", "W5 X R W5", LZ_SIM_WAIT_LIMIT="2")
assert "owner_backup=INCOMPLETE" in last_report(root)
print("PASS missing region table refused; ISO-only update hashed; one-byte-short final part refused")
shutil.rmtree(root/"dev_usb001")

# 6. re-insertion: the console authenticates on insertion; once it decrypts, recovery proceeds
env = dict(os.environ, LZ_SIM_ROOT=str(root), LZ_SIM_RES="480", LZ_SIM_SCRIPT="W5 X R W5")
with (out/"reinsert.stderr").open("wb") as err:
    proc = subprocess.Popen([str(out/"lazsim")], env=env, stderr=err)
    time.sleep(4)
    os.rename(root/"dev_bdvd", work/"undecrypted-disc")      # eject
    time.sleep(2)
    mixed = work/"mixed"
    shutil.copytree(plain_tree, mixed)
    boot = "PS3_GAME/USRDIR/EBOOT.BIN"
    shutil.copyfile(work/"undecrypted-disc"/boot, mixed/boot)
    os.rename(mixed, root/"dev_bdvd")
    time.sleep(3)
    assert not (job/"JOB.LZU").exists(), "mixed re-insertion must not start recovery"
    os.rename(root/"dev_bdvd", mixed)
    time.sleep(2)
    os.rename(plain_tree, root/"dev_bdvd")
    assert proc.wait(timeout=300) == 0
text = last_report(root)
assert "action=RECOVER outcome=COMPLETE" in text and "representation=EXPECTED_HEADERS" in text, text
assert int(field(text, "reinsertions")) >= 1 and "integrity=VERIFIED_READBACK_THIS_SESSION" in text, text
assert "published=YES" in text, text
for rel, data in files.items():
    assert (root/"dev_hdd0/GAMES"/f"{TITLE}-LAZARUS"/rel).read_bytes() == data, rel
print("PASS after re-insertion the console decrypts; Recover Disc continues automatically to verified bytes")

for name, fixture in [
    ("single", {r: d for r, d in files.items() if not r.endswith((".pam", ".sgd"))}),
    ("custom", {**files, "PS3_GAME/USRDIR/custom.sgd": b"OTHER"}),
]:
    case = out/name
    (case/"dev_hdd0").mkdir(parents=True)
    if name == "single":
        fixture[boot] = b"OTHER"
    for rel, data in fixture.items():
        path = case/"dev_bdvd"/rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    if name == "custom":   # a folder already in GAMES keeps the first Recover from placing it
        (case/f"dev_hdd0/GAMES/{TITLE}-LAZARUS").mkdir(parents=True)
    run(case, name, "W5 X R W5", LZ_SIM_WAIT_LIMIT="2")
    assert "outcome=COMPLETE" in last_report(case) and "representation=MIXED_HEADERS" in last_report(case)
    assert "published=NO" in last_report(case)
    if name == "custom":
        (case/f"dev_hdd0/GAMES/{TITLE}-LAZARUS").rmdir()
        staged = case/f"dev_hdd0/LAZARUS/{TITLE}-0100"
        (staged/"PUBLISHED.LZU").write_text(f"/dev_hdd0/GAMES/{TITLE}-LAZARUS\n")   # cut short before rename
        asset = staged/f"JB/{TITLE}-LAZARUS/PS3_GAME/USRDIR/custom.sgd"
        asset.write_bytes(b"FLIP!")
        run(case, "intent-corrupt", "W5 X R W5")
        assert "outcome=PARTIAL" in last_report(case) and "published=NO" in last_report(case) and asset.exists()
        asset.write_bytes(b"OTHER")
    run(case, name+"-publish", "W5 X R W5")
    if name == "single":   # unrecognized boot executable: never placed in GAMES
        assert "published=NO" in last_report(case) and not (case/"dev_hdd0/GAMES").exists()
    else:
        assert "published=YES" in last_report(case) and (case/f"dev_hdd0/GAMES/{TITLE}-LAZARUS").is_dir()
print("PASS single anomaly recoverable; unrecognized boot never placed; interrupted placement rechecks bytes, "
      "rejects tamper, then places with the custom asset")
