"""'Create a playable backup' picks the method by itself. MotorStorm case (BCES00006 on hardware, 2026-12-14): only the
launch executable comes back undecrypted and it is the only file with a known header in the game-data area, so the
disc is classed MIXED, not undecrypted. The key must be tried first; without a fitting key the logical copy goes on as
before. Fixture: the usual synthetic disc, but only EBOOT.BIN is encrypted (region table around it)."""
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import lzfixture as fx  # noqa: E402
from lzfixture import SECTOR, MIB, KEY, OTHERS, TITLE, stream, sfo  # noqa: E402

out = Path(sys.argv[1])
FILES = {
    "PS3_DISC.SFB": b".SFB" + stream(1532, 1),
    "PS3_GAME/PARAM.SFO": sfo(TITLE),
    "PS3_GAME/ICON0.PNG": b"\x89PNG" + stream(70000, 2),
    "PS3_GAME/USRDIR/EBOOT.BIN": b"SCE\0\0\0\0\x02" + stream(300001, 4),
    "PS3_GAME/USRDIR/data/big.dat": stream(2 * MIB + 12345, 7),
    "PS3_GAME/USRDIR/data/other.bin": stream(900000, 8),
}
fx.FILES.clear(); fx.FILES.update(FILES)
work = out/"playwork"; work.mkdir()
PLAIN, T, FIRST, LAST = fx.master(work)
(e0, z), = T["PS3_GAME/USRDIR/EBOOT.BIN"]
e1 = e0 + (z + SECTOR - 1) // SECTOR - 1
image = bytearray(PLAIN)
struct.pack_into(">IIII", image, 8, 0, e0 - 1, e1 + 1, LAST)          # only [e0, e1] is encrypted
PLAIN = bytes(image)
ENC = fx.encrypt(PLAIN, e0, e1 + 1, KEY)
VOLUME = len(PLAIN)


def run(root, name, extra=None):
    env = dict(os.environ, LZ_SIM_ROOT=str(root), LZ_SIM_RES="480", LZ_SIM_SCRIPT="W5 X R W5", LZ_SIM_WAIT_LIMIT="2",
               LZ_SIM_DEC_PART=str(MIB), **(extra or {}))
    with (out/("play_" + name + ".stderr")).open("wb") as err:
        assert subprocess.run([str(out/"lazsim")], env=env, stderr=err, timeout=600).returncode == 0, name
    reps = sorted((root/"dev_hdd0/LAZARUS").rglob("REPORT-*.txt"), key=lambda p: p.stat().st_mtime_ns)
    return reps[-1].read_text()


def fresh(name):
    root = out/("play_" + name)
    for d in ("dev_hdd0", "dev_usb001"):
        (root/d).mkdir(parents=True)
    fx.make_disc(root, ENC, T)
    return root


# 1. the key is available: a decrypted ISO in PS3ISO, no logical copy of the (encrypted) files
root = fresh("key")
d = root/"dev_usb001/LAZARUS/KEYS"; d.mkdir(parents=True)
(d/"LAZARUS_KEYS.txt").write_text("\n".join(f"{k.hex().upper()} Game {i}" for i, k in enumerate(OTHERS[:5] + [KEY])) + "\n")
text = run(root, "key")
assert "representation=MIXED_HEADERS" in text and "disc_key=MATCHED" in text and "action=RECOVER outcome=COMPLETE" in text, text
assert "decrypted_image=PLACED" in text and "eject=DONE" in text, text
parts = sorted((root/"dev_hdd0/PS3ISO").glob(f"{TITLE}-LAZARUS.iso.*"), key=lambda p: int(p.suffix[1:]))
assert b"".join(p.read_bytes() for p in parts) == PLAIN, "ISO differs from the plaintext master"
assert not (root/"dev_hdd0/LAZARUS/BLJM99998-0100/JB").exists(), "a logical copy was made before the key path"
assert not (root/"dev_hdd0/GAMES").exists()
print(f"PASS MIXED disc (only EBOOT.BIN undecrypted) with a key: ISO in {len(parts)} parts identical to the master, "
      "no logical copy of the files, disc ejected")

# 2. no key: unchanged behaviour (logical copy, structural warning, nothing published), cost = one key search
root = fresh("nokey")
text = run(root, "nokey")
assert "action=RECOVER outcome=COMPLETE" in text and "published=NO" in text and "STRUCTURAL" in text.upper(), text
assert not (root/"dev_hdd0/PS3ISO").exists() and not (root/"dev_hdd0/GAMES").exists()
print("PASS MIXED disc without a key: logical copy continues as before, not published (structural warning)")

# 3. a key folder that has no fitting key: same, and no key is written anywhere
root = fresh("wrongkey")
d = root/"dev_usb001/LAZARUS/KEYS"; d.mkdir(parents=True)
(d/"LAZARUS_KEYS.txt").write_text("\n".join(f"{k.hex().upper()} Game {i}" for i, k in enumerate(OTHERS)) + "\n")
text = run(root, "wrongkey")
assert "published=NO" in text and "disc_key=NO_MATCHING_KEY" in text and not (root/"dev_hdd0/PS3ISO").exists(), text
print("PASS MIXED disc with only non-fitting keys: tested, refused, logical copy continues, nothing placed")

# 4. no fitting key and an undecrypted executable: the owner is asked before hours of copying (LZ_SIM_ASK=1 = real prompt)
def run_script(root, name, script, extra=None):
    env = dict(os.environ, LZ_SIM_ROOT=str(root), LZ_SIM_RES="480", LZ_SIM_SCRIPT=script, LZ_SIM_WAIT_LIMIT="2",
               LZ_SIM_DEC_PART=str(MIB), LZ_SIM_ASK="1", LZ_SIM_TEXT=str(out/("play_" + name + ".txt")), **(extra or {}))
    with (out/("play_" + name + ".stderr")).open("wb") as err:
        assert subprocess.run([str(out/"lazsim")], env=env, stderr=err, timeout=600).returncode == 0, name
    reps = sorted((root/"dev_hdd0/LAZARUS").rglob("REPORT-*.txt"), key=lambda p: p.stat().st_mtime_ns)
    return reps[-1].read_text(), (out/("play_" + name + ".txt")).read_text()


root = fresh("ask_no")
text, screen = run_script(root, "ask_no", "W5 X W80 O R W5")
assert "WILL NOT BE PLAYABLE" in screen and "X Continue anyway" in screen and "Cancel (nothing is written)" in screen, screen[-900:]
assert "outcome=CANCELLED" in text and "owner_confirmed" not in text, text
assert not (root/"dev_hdd0/GAMES").exists() and not (root/"dev_hdd0/PS3ISO").exists()
assert not list((root/"dev_hdd0/LAZARUS").glob("BLJM99998-0100/JB")), "a copy was started although the owner cancelled"
print("PASS no fitting key + undecrypted executable: the prompt shows why; O cancels before anything is copied")

root = fresh("ask_yes")
import time
t_wall = time.time()
text, screen = run_script(root, "ask_yes", "W5 X W6000 X R W5")
wall = time.time() - t_wall
m = __import__("re").search(r"session_elapsed=(\d+)", text)
assert m and wall - int(m.group(1)) / 1e6 > 4, (wall, m and m.group(1))   # the ~8 s wait at the prompt is not counted
assert "RESULT: COMPLETE | took 00:00:0" in screen, screen[-600:]
assert "WILL NOT BE PLAYABLE" in screen, screen[-900:]
assert "action=RECOVER outcome=COMPLETE" in text and "owner_confirmed_unplayable_copy=YES" in text and "published=NO" in text, text
assert not (root/"dev_hdd0/GAMES").exists()
print("PASS the owner presses X: the logical copy continues as before, recorded in the report, still not published")

# 5. with a fitting key the prompt never appears
root = fresh("ask_key")
d = root/"dev_usb001/LAZARUS/KEYS"; d.mkdir(parents=True)
(d/"LAZARUS_KEYS.txt").write_text(KEY.hex().upper() + " Game\n")
text, screen = run_script(root, "ask_key", "W5 X R W5")
assert "WILL NOT BE PLAYABLE" not in screen and "decrypted_image=PLACED" in text, text
print("PASS with a fitting key there is no prompt: the ISO is made straight away")
