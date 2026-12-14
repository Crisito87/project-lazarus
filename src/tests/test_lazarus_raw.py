"""Preserve RAW (no key needed) and Create ISO from RAW (LAZR00007) on the lv2 simulator.

Fixture: the same synthetic encrypted PS3 disc as test_lazarus_decrypt.py (random test key, no real disc or
game). Drive faults come from the simulator: permanent bad sectors, power cuts, unstable reads. Parts are
1 MiB here (LZ_SIM_RAW_PART) so a small disc covers the multi-part layout.
Acceptance criteria of docs/RAW_PRESERVATION_SPEC.md (A2-A9) and D-038 (one read per sector when healthy).
"""
import hashlib
import os
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from lzfixture import *  # noqa: E402,F401,F403

out = Path(sys.argv[1])

work = out/"rawwork"
work.mkdir()
PLAIN, T, FIRST, LAST = master(work)
ENC = encrypt(PLAIN, FIRST, LAST, KEY)
VOLUME = len(PLAIN)
SECTORS = VOLUME // SECTOR
NPARTS = (VOLUME + MIB - 1) // MIB
assert VOLUME > 3 * MIB and SECTORS > 1100, (VOLUME, SECTORS)
MENU_PRESERVE, MENU_RAWISO = "D X D D ", "D X D D D "   # Advanced sub-menu: Preserve RAW, Create ISO from RAW


def fresh(name, disc=True):
    root = out/f"raw_{name}"          # prefix: the scratch dir is shared with the other suites
    for d in ("dev_hdd0", "dev_usb001"):
        (root/d).mkdir(parents=True)
    if disc:
        make_disc(root, ENC, T)
    return root


def keys_txt(root, keys):
    d = root/"dev_usb001/LAZARUS/KEYS"
    d.mkdir(parents=True, exist_ok=True)
    (d/"LAZARUS_KEYS.txt").write_text("\n".join(f"{k.hex().upper()} Game {i} (Japan)" for i, k in enumerate(keys)) + "\n")


def run(root, name, script, extra=None, expect_rc=0, log=True):
    env = dict(os.environ, LZ_SIM_ROOT=str(root), LZ_SIM_RES="480", LZ_SIM_SCRIPT=script, LZ_SIM_WAIT_LIMIT="2",
               LZ_SIM_DEC_PART=str(MIB), LZ_SIM_RAW_PART=str(MIB), **(extra or {}))
    lp = out/("raw_" + name + ".reads")
    if log:
        lp.unlink(missing_ok=True)
        env["LZ_SIM_RAW_LOG"] = str(lp)
    before = {p for p in (root/"dev_hdd0/LAZARUS").glob("REPORT-*.txt")} if (root/"dev_hdd0/LAZARUS").exists() else set()
    with (out/("raw_" + name + ".stderr")).open("wb") as err:
        rc = subprocess.run([str(out/"lazsim")], env=env, stderr=err, timeout=600).returncode
    assert rc == expect_rc, (name, rc)
    if expect_rc:
        return None
    reps = sorted((p for p in (root/"dev_hdd0/LAZARUS").glob("REPORT-*.txt") if p not in before), key=lambda p: p.stat().st_mtime_ns)
    assert reps, name
    return reps[-1].read_text()


def reads(name):
    """Drive reads of one run (lba, count), without the identity samples taken first."""
    lp = out/("raw_" + name + ".reads")
    if not lp.exists():
        return []
    rows = [tuple(map(int, l.split())) for l in lp.read_text().splitlines()]
    i = 0
    while i < len(rows) and i < 6 and rows[i][1] == 1 and rows[i][0] in SAMPLES:
        i += 1
    return rows[i:]


def sectors_read(rows):
    got = set()
    for lba, n in rows:
        got.update(range(lba, lba + n))
    return got


def job(root, sub="unknown-unknown"):
    return root/f"dev_hdd0/LAZARUS/RAW/{sub}-{SECTORS}"


def image_of(j):
    parts = sorted(j.glob("image.raw.*"))
    return b"".join(p.read_bytes() for p in parts)


def folder_hash(j):
    return {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(j.iterdir())}


def kv(text, key):
    for tok in text.replace("\n", " ").split():
        if tok.startswith(key + "="):
            return tok.split("=", 1)[1]
    return None


def no_key_written(root):
    needles = [k.hex().encode() for k in [KEY] + OTHERS] + [k.hex().upper().encode() for k in [KEY] + OTHERS] + [KEY]
    for p in root.rglob("*"):
        if p.is_file() and "KEYS" not in p.parts and p.name != "dev_bdvd.raw":
            data = p.read_bytes()
            assert not any(n in data for n in needles), f"key material in {p}"


# 1. healthy disc, no readable file system, no key: one read per sector (D-038), verified, parts named by state
root = fresh("healthy")
shutil.rmtree(root/"dev_bdvd")                               # the console cannot mount the volume
text = run(root, "healthy", "W5 " + MENU_PRESERVE + "X R W5")
assert "action=PRESERVE_RAW outcome=COMPLETE raw_state=VERIFIED" in text, text
j = job(root)
assert j.is_dir(), list((root/"dev_hdd0/LAZARUS").iterdir())
assert image_of(j) == ENC, "preserved bytes differ from the disc"
assert [p.name for p in sorted(j.glob("image.raw.*"))] == [f"image.raw.{i:03d}" for i in range(NPARTS)], list(j.iterdir())
assert all(p.stat().st_size <= MIB for p in j.glob("image.raw.*"))                  # FAT32: parts far below 4 GiB
rows = reads("healthy")
assert sum(n for _, n in rows) == SECTORS and len(sectors_read(rows)) == SECTORS, (sum(n for _, n in rows), SECTORS)
assert max(n for _, n in rows) <= 32
man = (j/"MANIFEST.TXT").read_text()
assert "state=VERIFIED" in man and "readback=EQUAL" in man and "block_hash_fingerprint_sha256=" in man, man
assert "title=unknown" in man and "reference=NOT_TESTED playability=UNTESTED decrypted=NO" in man, man
assert kv(text, "readback") == "EQUAL", text
assert "eject=NOT_TRIED" in text and not (root/"EJECTED").exists()
assert (root/"dev_bdvd.raw").read_bytes() == ENC
print(f"PASS healthy disc without a readable volume or key: {SECTORS} sectors read once each, {NPARTS} parts, "
      "readback equal, manifest VERIFIED, no eject")

# 2. permanent bad sectors: finishes INCOMPLETE, exact bytes elsewhere, state in file names, never shown as whole
BAD = {700, 1000, 1001, 1002, SECTORS - 2, SECTORS - 1}
BADSPEC = "700,1000:3," + f"{SECTORS - 2}:2"
HOLE = (1300, 300)                                            # a 300-sector hole
BADSPEC += f",{HOLE[0]}:{HOLE[1]}"
BAD |= set(range(HOLE[0], HOLE[0] + HOLE[1]))
root = fresh("bad")
text = run(root, "bad1", "W5 " + MENU_PRESERVE + "X R W5", {"LZ_SIM_RAW_BAD": BADSPEC})
assert "action=PRESERVE_RAW outcome=PARTIAL raw_state=INCOMPLETE" in text, text
j = job(root, "BLJM99998-0100")
assert j.is_dir(), list((root/"dev_hdd0/LAZARUS/RAW").iterdir())
failed = int(kv(text, "failed"))
assert failed >= len(BAD) and failed < len(BAD) + 64, (failed, len(BAD))    # unit mates after a skip stay for the retry
img = image_of(j)
assert len(img) == VOLUME, (len(img), VOLUME)
man = (j/"MANIFEST.TXT").read_text()
assert "state=INCOMPLETE" in man and "range state=FAILED lba=700 sectors=1" in man and "affected_files=" in man, man
for s in range(SECTORS):
    if s not in BAD and img[s*SECTOR:(s+1)*SECTOR] != ENC[s*SECTOR:(s+1)*SECTOR]:
        # a unit mate skipped after 8 failures is a zero placeholder, never other data
        assert img[s*SECTOR:(s+1)*SECTOR] == bytes(SECTOR), s
inc = sorted(p.name for p in j.glob("image.raw.*.incomplete"))
done = sorted(p.name for p in j.glob("image.raw.???"))
bad_parts = {s * SECTOR // MIB for s in BAD}
assert inc == [f"image.raw.{i:03d}.incomplete" for i in sorted(bad_parts)], (inc, bad_parts)
assert len(done) == NPARTS - len(bad_parts), (done, inc)
for p in done:
    i = int(p.split(".")[2]); assert (j/p).read_bytes() == ENC[i*MIB:(i+1)*MIB]
assert not (root/"dev_hdd0/PS3ISO").exists() and not (root/"EJECTED").exists()
print(f"PASS bad sectors {sorted(bad_parts)}: INCOMPLETE, {failed} failed sectors listed, all other sectors byte-identical, "
      "affected parts keep .incomplete, nothing published, disc not ejected")

# 3. selective retry: a second run reads only what is missing; a transient fault in it is recovered
rows1 = sectors_read(reads("bad1"))
text = run(root, "bad2", "W5 " + MENU_PRESERVE + "X R W5", {"LZ_SIM_RAW_BAD": BADSPEC, "LZ_SIM_RAW_FAIL": "1305:2"})
assert "outcome=PARTIAL raw_state=INCOMPLETE" in text and "resumed=YES" in text, text
missing = {s for s in range(SECTORS) if img[s*SECTOR:(s+1)*SECTOR] != ENC[s*SECTOR:(s+1)*SECTOR]}
r2 = sectors_read(reads("bad2"))
assert r2 <= missing | BAD, sorted(r2 - (missing | BAD))[:10]
assert int(kv(text, "failed")) == len(BAD), (kv(text, "failed"), len(BAD))     # exact now: every unit mate was read
print(f"PASS selective retry: second run read {len(r2)} sectors (all of them among the {len(missing | BAD)} missing), "
      f"failed list now exact ({len(BAD)})")

# 3b. the disc is cleaned: the gaps are filled, no whole second acquisition, then verified
text = run(root, "bad3", "W5 " + MENU_PRESERVE + "X R W5")
assert "outcome=COMPLETE raw_state=VERIFIED" in text and "resumed=YES" in text, text
r3 = sectors_read(reads("bad3"))
assert r3 == BAD, (len(r3), len(BAD), sorted(r3 ^ BAD)[:10])
assert image_of(j) == ENC and not list(j.glob("*.incomplete"))
print(f"PASS gaps filled: the third run read exactly the {len(BAD)} unrecovered sectors; image identical to the disc; no .incomplete left")

# 4. interruption at every checkpoint: power cut, torn journal tail, resume re-reads at most one window
root = fresh("crash")
run(root, "crash1", "W5 " + MENU_PRESERVE + "X R W5", {"LZ_SIM_RAW_CKPT": "1", "LZ_SIM_RAW_CRASH_AFTER": str(6 + 16 * 2 + 5)}, expect_rc=9)
j = job(root, "BLJM99998-0100")
mp = j/"RAW.MAP"
n_rec = mp.stat().st_size // 64
assert n_rec >= 2, n_rec
with mp.open("ab") as f:
    f.write(os.urandom(37))                                    # a torn record after the power cut
text = run(root, "crash2", "W5 " + MENU_PRESERVE + "X R W5", {"LZ_SIM_RAW_CKPT": "1"})
assert "outcome=COMPLETE raw_state=VERIFIED" in text and "resumed=YES" in text, text
assert image_of(j) == ENC
rows = reads("crash2")
assert rows[0][0] == 1024, rows[:3]                            # blocks 0 and 1 were durable; only the window after them again
print("PASS power cut after 2 durable blocks + torn journal tail: resumed from block 2, image identical, verified")

# 4b. a truncated last record
root = fresh("crash_trunc")
run(root, "crash3", "W5 " + MENU_PRESERVE + "X R W5", {"LZ_SIM_RAW_CKPT": "1", "LZ_SIM_RAW_CRASH_AFTER": str(6 + 16 * 3 + 2)}, expect_rc=9)
j = job(root, "BLJM99998-0100")
mp = j/"RAW.MAP"; data = mp.read_bytes(); mp.write_bytes(data[:-10])
text = run(root, "crash4", "W5 " + MENU_PRESERVE + "X R W5", {"LZ_SIM_RAW_CKPT": "1"})
assert "outcome=COMPLETE raw_state=VERIFIED" in text and image_of(j) == ENC, text
print("PASS journal cut inside its last record: replay stops at the last good record, completes identical")

# 4c. a damaged record in the middle is never guessed around
root = fresh("crash_mid")
run(root, "crash5", "W5 " + MENU_PRESERVE + "X R W5", {"LZ_SIM_RAW_CKPT": "1", "LZ_SIM_RAW_CRASH_AFTER": str(6 + 16 * 3 + 2)}, expect_rc=9)
j = job(root, "BLJM99998-0100")
mp = j/"RAW.MAP"; data = bytearray(mp.read_bytes()); data[64 + 9] ^= 0x40; mp.write_bytes(bytes(data))
before = folder_hash(j)
text = run(root, "crash6", "W5 " + MENU_PRESERVE + "X R W5")
assert "outcome=BLOCKED" in text and "damaged" in text, text
assert folder_hash(j) == before, "a blocked run changed the preserved files"
print("PASS a damaged journal record with valid records after it: BLOCKED, nothing in the job changed")

# 4d. another disc of the same capacity is refused
root = fresh("otherdisc")
run(root, "other1", "W5 " + MENU_PRESERVE + "X R W5", {"LZ_SIM_RAW_CKPT": "1", "LZ_SIM_RAW_CRASH_AFTER": str(6 + 16 * 2 + 2)}, expect_rc=9)
j = job(root, "BLJM99998-0100")
before = folder_hash(j)
other = bytearray(ENC); other[16 * SECTOR + 40:16 * SECTOR + 48] = b"DIFFDISC"
(root/"dev_bdvd.raw").write_bytes(bytes(other))
text = run(root, "other2", "W5 " + MENU_PRESERVE + "X R W5")
assert "outcome=BLOCKED" in text and "not the one preserved" in text, text
assert folder_hash(j) == before
print("PASS a different disc of the same capacity is refused; the preserved job is untouched")

# 5. the readback catches a changed byte, names the part and returns that block to UNREAD; the disc fills it again
root = fresh("tamper")
run(root, "tamper1", "W5 " + MENU_PRESERVE + "X R W5")
j = job(root, "BLJM99998-0100")
p1 = j/"image.raw.001"; d = bytearray(p1.read_bytes()); d[777] ^= 1; p1.write_bytes(bytes(d))
text = run(root, "tamper2", "W5 " + MENU_PRESERVE + "X R W5")
assert "raw_state=INCOMPLETE" in text and "readback=DIFFERS" in text and "first_differing_part=1 (image.raw.001)" in text, text
assert (j/"image.raw.001.incomplete").exists() and not (j/"image.raw.001").exists()
text = run(root, "tamper3", "W5 " + MENU_PRESERVE + "X R W5")
assert "outcome=COMPLETE raw_state=VERIFIED" in text and image_of(j) == ENC, text
assert sum(n for _, n in reads("tamper3")) == 512, reads("tamper3")[:3]               # one 1 MiB block, not the disc
print("PASS one flipped byte: readback DIFFERS, part 001 named and marked .incomplete, only that 1 MiB re-read, VERIFIED again")

# 6. the optional second read: off by default (no extra reads), on it flags a sector the drive answers differently
root = fresh("confirm")
run(root, "confirm1", "W5 " + MENU_PRESERVE + "X R W5", {"LZ_SIM_RAW_UNSTABLE": "500"})
assert sum(n for _, n in reads("confirm1")) == SECTORS                                  # off: not one extra read
root = fresh("confirm_on")
text = run(root, "confirm2", "W5 " + MENU_PRESERVE + "S X R W5", {"LZ_SIM_RAW_UNSTABLE": "500"})
assert "second_read_confirmation=ON" in text and "raw_state=INCOMPLETE" in text and "uncertain=1 " in text, text
assert sum(n for _, n in reads("confirm2")) == 2 * SECTORS, sum(n for _, n in reads("confirm2"))
print("PASS second read off by default (no extra reads); on, a drive that answers differently makes the sector UNCERTAIN")

# 7. space: refused before anything is created
root = fresh("space")
text = run(root, "space", "W5 " + MENU_PRESERVE + "X R W5", {"LZ_TD_LOW_SPACE": "1"})
assert "outcome=BLOCKED" in text, text
assert not (root/"dev_hdd0/LAZARUS/RAW").exists(), "something was created before the space check"
print("PASS not enough space: BLOCKED before any folder or file is created")

# 8. Create ISO from RAW: no drive, key + map + hashes validated, identical to the direct keyed rip
root = fresh("iso")
run(root, "iso1", "W5 " + MENU_PRESERVE + "X R W5")
j = job(root, "BLJM99998-0100")
keys_txt(root, OTHERS[:5] + [KEY] + OTHERS[5:])
(root/"dev_bdvd.raw").unlink(); shutil.rmtree(root/"dev_bdvd")                           # the drive is empty
(out/"raw_iso2.reads").unlink(missing_ok=True)
text = run(root, "iso2", "W5 " + MENU_RAWISO + "X R W5")
assert "action=RAW_TO_ISO outcome=COMPLETE" in text and "disc_key=MATCHED" in text and "decrypted_image=PLACED" in text, text
assert "eject=NOT_TRIED" in text and not (root/"EJECTED").exists(), text
assert reads("iso2") == [] and not (out/"raw_iso2.reads").exists(), "the drive was read"
parts = sorted((root/"dev_hdd0/PS3ISO").glob(f"{TITLE}-LAZARUS.iso.*"), key=lambda p: int(p.suffix[1:]))
assert len(parts) == NPARTS and b"".join(p.read_bytes() for p in parts) == PLAIN, "ISO differs from the plaintext master"
assert (j/"image.raw.000").exists()                                                      # the preservation is kept
no_key_written(root)
print(f"PASS Create ISO from RAW with the drive empty: key found among 21, {NPARTS} parts identical to the plaintext master, "
      "zero drive reads, RAW kept, key never written")

# 8b. no key / wrong keys: nothing written, RAW kept
root = fresh("iso_nokey")
run(root, "isok1", "W5 " + MENU_PRESERVE + "X R W5")
j = job(root, "BLJM99998-0100"); before = folder_hash(j)
text = run(root, "isok2", "W5 " + MENU_RAWISO + "X R W5")
assert "outcome=BLOCKED" in text and not (root/"dev_hdd0/PS3ISO").exists(), text
keys_txt(root, OTHERS)
text = run(root, "isok3", "W5 " + MENU_RAWISO + "X R W5")
assert "outcome=BLOCKED" in text and "disc_key=NO_MATCHING_KEY" in text and not (root/"dev_hdd0/PS3ISO").exists(), text
assert folder_hash(j) == before
print("PASS Create ISO from RAW without a fitting key: BLOCKED, no ISO, preserved RAW untouched")

# 8c. an incomplete RAW never becomes an ISO
root = fresh("iso_incomplete")
run(root, "isoi1", "W5 " + MENU_PRESERVE + "X R W5", {"LZ_SIM_RAW_BAD": "3000:1" if SECTORS > 3001 else "1500:1"})
keys_txt(root, [KEY])
text = run(root, "isoi2", "W5 " + MENU_RAWISO + "X R W5")
assert "outcome=BLOCKED" in text and "incomplete" in text.lower() and not (root/"dev_hdd0/PS3ISO").exists(), text
assert not list((root/"dev_hdd0/LAZARUS").glob("*-ISO")), "an ISO job folder was started from an incomplete RAW"
print("PASS an incomplete RAW is never turned into an ISO (BLOCKED, nothing started, nothing in PS3ISO)")

# 8d. a RAW part that changed after verification is caught by the block hashes, not decrypted
root = fresh("iso_tamper")
run(root, "isot1", "W5 " + MENU_PRESERVE + "X R W5")
j = job(root, "BLJM99998-0100")
last = j/f"image.raw.{NPARTS - 2:03d}"; d = bytearray(last.read_bytes()); d[4000] ^= 0x10; last.write_bytes(bytes(d))
keys_txt(root, [KEY])
text = run(root, "isot2", "W5 " + MENU_RAWISO + "X R W5")
assert "outcome=BLOCKED" in text and "no longer matches" in text, text
assert not (root/"dev_hdd0/PS3ISO").exists()
print("PASS a RAW block changed after verification: Create ISO stops on the block hash, nothing placed")
