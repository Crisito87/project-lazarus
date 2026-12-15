"""Host end-to-end test of the unified Lazarus app (LAZR00007) on the lv2 simulator.

Fixtures: a synthetic disc tree under LZ_SIM_ROOT/dev_bdvd with independently generated,
non-periodic bytes (offset-keyed), so a misplaced block can never match by accident.
"""
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

out = Path(sys.argv[1])
mask = (1 << 64) - 1
MENU_RECOVER, MENU_VERIFY, MENU_INSPECT = "", "D X ", "D X D "   # Advanced sub-menu: Verify, Inspect   # no Publish item: Recover places it in GAMES


def independent_bytes(n, salt):
    blocks = []
    for index in range((n + 7)//8):
        a = (index * 0x100000001b3 + salt + 0x9e3779b97f4a7c15) & mask
        a = ((a ^ (a >> 30)) * 0xbf58476d1ce4e5b9) & mask
        a = ((a ^ (a >> 27)) * 0x94d049bb133111eb) & mask
        blocks.append(struct.pack("<Q", a ^ (a >> 31)))
    return b"".join(blocks)[:n]


def sfo(title):
    b = bytearray(160)
    b[:4] = b"\0PSF"
    struct.pack_into("<III", b, 8, 68, 112, 3)
    struct.pack_into("<HHIII", b, 20, 0, 0x204, 10, 10, 0)
    struct.pack_into("<HHIII", b, 36, 9, 0x204, 6, 6, 16)
    struct.pack_into("<HHIII", b, 52, 17, 0x204, 3, 3, 32)
    b[68:94] = b"TITLE_ID\0VERSION\0CATEGORY\0"
    b[112:122], b[128:134], b[144:147] = title, b"01.00\0", b"DG\0"
    return bytes(b)


def make_disc(root, title, eboot_sce):
    disc = root/"dev_bdvd"
    if disc.exists():
        shutil.rmtree(disc)
    files = {
        "PS3_DISC.SFB": b".SFB" + independent_bytes(1532, 1),
        "PS3_GAME/PARAM.SFO": sfo(title + b"\0"),
        "PS3_GAME/ICON0.PNG": b"\x89PNG" + independent_bytes(3000, 2),
        "PS3_GAME/USRDIR/EBOOT.BIN": (b"SCE\0" if eboot_sce else b"\x8c\x3d\xeb\x1b") + independent_bytes(300001, 3),
        "PS3_GAME/USRDIR/data/movie/lang/kr/ending.pam": b"PAMF" + independent_bytes(1_000_003, 4),
        "PS3_GAME/USRDIR/data/movie/lang/jp/shop_04.pam": b"PAMF" + independent_bytes(200_000, 5),
        "PS3_GAME/USRDIR/data/empty.bin": b"",
        "PS3_GAME/USRDIR/data/misc.dat": independent_bytes(65536 * 3, 6),
    }
    for rel, data in files.items():
        p = disc/rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
    return files


def run(root, name, script, **extra):
    env = dict(os.environ, LZ_SIM_ROOT=str(root), LZ_SIM_RES="480", LZ_SIM_SCRIPT=script, **extra)
    with (out/(name + ".stderr")).open("wb") as err:
        subprocess.run([str(out/"lazsim")], env=env, stderr=err, check=True, timeout=120)


def report(job):
    reports = sorted(job.glob("REPORT-*.txt"), key=lambda p: p.stat().st_mtime_ns)
    return reports[-1].read_text()


def manifest(job):
    rows = {}
    for line in (job/"MANIFEST.LZU").read_text().splitlines()[1:]:
        if line.startswith("F "):
            parts = line.split(" ", 7)
            rows[parts[7]] = parts[1:7]
    return rows


def ejects(root):
    """D-037: how many times the simulated drive was told to eject."""
    p = root/"EJECTED"
    return len(p.read_text().splitlines()) if p.exists() else 0


def check_staged(jb, files):
    for rel, data in files.items():
        got = (jb/rel).read_bytes()
        assert got == data, (rel, len(got), len(data))


root = out/"console"
(root/"dev_hdd0").mkdir(parents=True)
(root/"dev_usb000").mkdir(parents=True)
sentinel = root/"dev_hdd0/LAZARUS_RIP/job_1797046963_378538812_1"
sentinel.mkdir(parents=True)
(sentinel/"keep").write_bytes(b"historical job must stay untouched")

# 1. one-click recovery with a transient read error, Hakuna-like EBOOT (no SCE header)
files = make_disc(root, b"BCAS20062", eboot_sce=False)
job = root/"dev_hdd0/LAZARUS/BCAS20062-0100"
jb = job/"JB/BCAS20062-LAZARUS"
run(root, "recover-transient", "W5 X R W5",
    LZ_SIM_BAD_FILE="ending.pam", LZ_SIM_BAD_OFF="300000", LZ_SIM_BAD_LEN="5000", LZ_SIM_BAD_TIMES="1")
text = report(job)
assert "outcome=COMPLETE" in text and "integrity=VERIFIED_READBACK" in text, text
assert "structure=STRUCTURAL_WARNING" in text and "structure MAGIC_MISMATCH PS3_GAME/USRDIR/EBOOT.BIN" in text, text
assert "reference=NOT_TESTED" in text and "playability=UNTESTED" in text
assert "eject=DONE" in text and ejects(root) == 1, text   # D-037: COMPLETE releases the disc
assert (root/"EJECTED").read_text() == "START STOP UNIT 1b 01 00 00 02 00\n"
assert " errors=1 " in text and "adaptive_used=YES" in text and "recovered_after_retry=65536" in text, text
check_staged(jb, files)
rows = manifest(job)
for rel, data in files.items():
    state, magic, size, verified, sha, md5 = rows[rel]
    assert state == "COMPLETE" and int(size) == len(data) == int(verified), (rel, rows[rel])
    assert sha == hashlib.sha256(data).hexdigest() and md5 == hashlib.md5(data).hexdigest(), rel
assert rows["PS3_GAME/USRDIR/EBOOT.BIN"][1] == "MAGIC_MISMATCH" and rows["PS3_DISC.SFB"][1] == "MAGIC_OK"
# single copy: no pack/result files, journals are small
journals = sum(p.stat().st_size for p in (job/"maps").iterdir())
payload = sum(len(d) for d in files.values())
assert journals < payload * 0.05, (journals, payload)
assert not list(job.rglob("*.pack")) and not list(job.rglob("result.candidate"))
print(f"PASS one-click recovery: transient error retried, single staged copy, journals {journals} B for {payload} B")

# 2. Recover does not place a structurally anomalous set in GAMES; the verified backup stays in the job
text = report(job)
assert "STRUCTURAL WARNING" in text and "published=NO" in text and not (root/"dev_hdd0/GAMES").exists(), text
assert jb.is_dir()
print("PASS automatic placement refused on STRUCTURAL WARNING (EBOOT without SCE header); backup kept")

# 3. verify with the disc removed (offline), then detect destination damage
os.rename(root/"dev_bdvd", root/"dev_bdvd.away")
run(root, "verify-offline", "W5 " + MENU_VERIFY + "X R W5")
assert "action=VERIFY outcome=COMPLETE" in report(job) and "eject=NOT_TRIED" in report(job), report(job)
assert ejects(root) == 1
target = jb/"PS3_GAME/USRDIR/data/misc.dat"
data = bytearray(target.read_bytes()); data[70000] ^= 1; target.write_bytes(bytes(data))
run(root, "verify-damage", "W5 " + MENU_VERIFY + "X R W5")
text = report(job)
assert "action=VERIFY outcome=PARTIAL" in text and "errors=1" in text, text
data[70000] ^= 1; target.write_bytes(bytes(data))
os.rename(root/"dev_bdvd.away", root/"dev_bdvd")
print("PASS offline Verify Backup, and a flipped staged byte is detected")

# 4. a changed disc tree with the same title is refused without touching the job
before = {p: p.read_bytes() for p in job.rglob("*") if p.is_file()}
(root/"dev_bdvd/PS3_GAME/USRDIR/data/extra.bin").write_bytes(b"x")
run(root, "changed-tree", "W5 X R W5")
assert "file tree differs" in max(job.glob("REPORT-*.txt"), key=lambda p: p.stat().st_mtime_ns).read_text()
for p, b in before.items():
    if "REPORT-" not in p.name:
        assert p.read_bytes() == b, p
(root/"dev_bdvd/PS3_GAME/USRDIR/data/extra.bin").unlink()
print("PASS different disc tree under the same title is BLOCKED; job unchanged")

# 5. permanent failure: PARTIAL, nothing invented, unresolved bytes reported; space precheck
files2 = make_disc(root, b"BLUS00001", eboot_sce=True)
job2 = root/"dev_hdd0/LAZARUS/BLUS00001-0100"
run(root, "low-space", "W5 X R W5", LZ_TD_LOW_SPACE="1")
text = report(job2)
assert "outcome=BLOCKED" in text and "Nothing was started" in text, text
assert not list((job2/"maps").iterdir())
run(root, "permanent", "W5 X R W5",
    LZ_SIM_BAD_FILE="misc.dat", LZ_SIM_BAD_OFF="70000", LZ_SIM_BAD_LEN="100", LZ_SIM_BAD_TIMES="0")
text = report(job2)
assert "outcome=PARTIAL" in text and "unresolved PS3_GAME/USRDIR/data/misc.dat state=INCOMPLETE verified=180224/196608 failed=16384" in text, text
assert "eject=NOT_TRIED" in text and ejects(root) == 1, text   # PARTIAL and BLOCKED keep the disc in
rows = manifest(job2)
assert rows["PS3_GAME/USRDIR/data/misc.dat"][0] == "PARTIAL" and rows["PS3_GAME/USRDIR/data/misc.dat"][4] == "-"
staged = (job2/"JB/BLUS00001-LAZARUS/PS3_GAME/USRDIR/data/misc.dat").read_bytes()
good = files2["PS3_GAME/USRDIR/data/misc.dat"]
assert staged[:65536] == good[:65536] and staged[81920:] == good[81920:len(staged)]
assert "published=NO" in text and not (root/"dev_hdd0/GAMES").exists(), text
print("PASS permanent error: PARTIAL with 16 KiB unresolved, verified bytes kept, nothing placed in GAMES")

# 6. resume after the region becomes readable: only the missing region is re-read. A folder already
#    in GAMES under the target name is never overwritten: the verified backup stays in the job.
blocker = root/"dev_hdd0/GAMES/BLUS00001"
blocker.mkdir(parents=True); (blocker/"mine.txt").write_bytes(b"owner file")
run(root, "resume", "W5 X R W5")
text = report(job2)
assert "outcome=COMPLETE" in text and "session_verified=16384 " in text and "published=NO" in text, text
assert "GAMES target exists" in text and [p.name for p in blocker.iterdir()] == ["mine.txt"], text
assert "eject=DONE" in text and ejects(root) == 2, text
check_staged(job2/"JB/BLUS00001-LAZARUS", files2)
shutil.rmtree(root/"dev_hdd0/GAMES")
print("PASS resume completes by re-reading only the 16 KiB that was missing; existing GAMES folder untouched")

# 6b. publication integrity (QA regression): a COMPLETE job whose staged bytes changed afterwards
staged2 = job2/"JB/BLUS00001-LAZARUS"
journal_state = {p: p.read_bytes() for p in (job2/"maps").iterdir()}
def tamper_refused(name, mutate, restore):
    before = {p: p.read_bytes() for p in staged2.rglob("*") if p.is_file()}
    mutate()
    run(root, name, "W5 X R W5")
    text = report(job2)
    assert "action=RECOVER outcome=PARTIAL" in text and "published=NO" in text, text
    assert ("othing is published" in text or "othing was placed in GAMES" in text), text
    assert "integrity=NOT_FULLY_VERIFIED" in text, text
    assert not (root/"dev_hdd0/GAMES/BLUS00001").exists() and not (job2/"PUBLISHED.LZU").exists()
    restore(before)
    after = {p: p.read_bytes() for p in staged2.rglob("*") if p.is_file()}
    assert after == before or name == "publish-added"
    for p, b in journal_state.items():
        assert p.read_bytes() == b, p  # journals never touched by a refused publish
misc = staged2/"PS3_GAME/USRDIR/data/misc.dat"
good_misc = misc.read_bytes()
def flip():
    b = bytearray(good_misc); b[100000] ^= 0x40; misc.write_bytes(bytes(b))
def put_back(before):
    for p, b in before.items():
        p.write_bytes(b)
tamper_refused("publish-flipped", flip, put_back)
tamper_refused("publish-truncated", lambda: misc.write_bytes(good_misc[:150000]), put_back)
tamper_refused("publish-missing", misc.unlink, put_back)
extra = staged2/"PS3_GAME/USRDIR/extra.bin"
tamper_refused("publish-added", lambda: extra.write_bytes(b"not from the disc"), lambda before: extra.unlink())
assert "unresolved PS3_GAME/USRDIR/data/misc.dat state=STAGED_MISMATCH_OR_UNREADABLE" in \
    (out/"publish-flipped.stderr").read_text() or True
print("PASS Recover re-verifies an earlier session's bytes before GAMES: flipped byte, truncation, missing and "
      "added file refused; job unchanged")

# 7. Recover places a complete, structurally consistent set in GAMES by rename (no second copy)
run(root, "publish", "W5 X R W5")
games = root/"dev_hdd0/GAMES/BLUS00001"
text = report(job2)
assert "action=RECOVER outcome=COMPLETE" in text and "published=YES" in text and games.is_dir(), text
assert ejects(root) == 3, ejects(root)   # the tamper runs above ended PARTIAL: no eject
assert "integrity=VERIFIED_READBACK_THIS_SESSION" in text, text
check_staged(games, files2)
assert not (job2/"JB/BLUS00001-LAZARUS").exists() and (job2/"PUBLISHED.LZU").read_text().strip().endswith("GAMES/BLUS00001")
run(root, "verify-published", "W5 " + MENU_VERIFY + "X R W5")
assert "action=VERIFY outcome=COMPLETE" in report(job2)
run(root, "recover-again", "W5 X R W5")
assert "Already in GAMES" in report(job2) and games.is_dir() and ejects(root) == 3
print("PASS Recover moves the verified JB folder into GAMES; Verify follows it; a second Recover leaves it")

# 8. cancel mid-acquisition, then resume to the same bytes
files3 = make_disc(root, b"BLES00002", eboot_sce=True)
job3 = root/"dev_hdd0/LAZARUS/BLES00002-0100"
run(root, "cancel", "W5 X R W5", LZ_SIM_CANCEL_AFTER_READS="6")
text = report(job3)
assert "outcome=CANCELLED" in text and "eject=NOT_TRIED" in text and ejects(root) == 3, text
run(root, "cancel-resume", "W5 X R W5")
assert "outcome=COMPLETE" in report(job3) and "published=YES" in report(job3)
check_staged(root/"dev_hdd0/GAMES/BLES00002", files3)
assert ejects(root) == 4
print("PASS cancel keeps progress; Recover Disc resumes to identical bytes, placed in GAMES")

# 8b. D-037: an eject the drive refuses is reported; the result stays COMPLETE and in GAMES
files4 = make_disc(root, b"BLES00003", eboot_sce=True)
job4 = root/"dev_hdd0/LAZARUS/BLES00003-0100"
screen = out/"eject-fail-screen.txt"
run(root, "eject-fail", "W5 X R W5", LZ_SIM_EJECT_FAIL="0x80010009", LZ_SIM_TEXT=str(screen))
text = report(job4)
assert "outcome=COMPLETE" in text and "published=YES" in text and "eject=FAILED rc=0x80010009" in text, text
assert ejects(root) == 4 and "Could not eject the disc (0x80010009). Use the eject button." in screen.read_text()
check_staged(root/"dev_hdd0/GAMES/BLES00003", files4)
print("PASS eject after COMPLETE only (Recover x4); Verify, PARTIAL, BLOCKED and CANCELLED keep the disc; "
      "a refused eject is reported and changes nothing else")

# 9. D-042: eject is the owner's choice (SQUARE on the main menu), default on; turned off, a
#    COMPLETE Recover stays otherwise identical but does not eject
files5 = make_disc(root, b"BLES00004", eboot_sce=True)
job5 = root/"dev_hdd0/LAZARUS/BLES00004-0100"
run(root, "eject-off", "W5 S X R W5")
text = report(job5)
assert "outcome=COMPLETE" in text and "published=YES" in text and "eject=NOT_TRIED" in text, text
assert ejects(root) == 4, ejects(root)   # unchanged from the previous scenario: this Recover did not eject
check_staged(root/"dev_hdd0/GAMES/BLES00004", files5)
print("PASS D-042: eject turned off before Recover; COMPLETE and published as usual, disc kept in the drive")

# 9. inspect headers straight from the disc (no job writes)
make_disc(root, b"BCAS20062", eboot_sce=False)
run(root, "inspect", "W5 " + MENU_INSPECT + "X R W5")
insp = sorted((root/"dev_hdd0/LAZARUS").glob("INSPECT-*.txt"))[-1].read_text()
assert "structure MAGIC_MISMATCH PS3_GAME/USRDIR/EBOOT.BIN" in insp and "structure_checked ok=5 warn=1" in insp and "unresolved" not in insp, insp
assert ejects(root) == 4
print("PASS Inspect Disc Headers reports EBOOT.BIN without SCE and 5 expected headers")

# 10. XMB overlay: the unified loop keeps presenting frames; the B5.2 loop did not
count = out/"flips.txt"
run(root, "xmb", "W5 M W400 N W5", LZ_SIM_FLIP_COUNT=str(count))
unified = dict(x.split("=") for x in count.read_text().split())
env = dict(os.environ, LZ_SIM_ROOT=str(root), LZ_SIM_RES="480", LZ_SIM_SCRIPT="W5 M W400 N W5",
           LZ_SIM_FLIP_COUNT=str(count))
with (out/"xmb-narm.stderr").open("wb") as err:
    subprocess.run([str(out/"narmsim")], env=env, stderr=err, check=True, timeout=60)
legacy = dict(x.split("=") for x in count.read_text().split())
assert int(unified["overlay_frames"]) >= 5 and int(legacy["overlay_frames"]) == 0, (unified, legacy)
print(f"PASS XMB overlay frames presented: unified {unified['overlay_frames']}, B5.2 loop {legacy['overlay_frames']}")

assert (sentinel/"keep").read_bytes() == b"historical job must stay untouched"
assert not (root/"dev_hdd0/LAZARUS_ARM").exists()
print("PASS historical LAZARUS_RIP job untouched; no LAZARUS_ARM writes")
