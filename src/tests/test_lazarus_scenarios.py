"""'Create a playable backup' across the situations the tool can meet: nothing surprising, nothing silent.
Every case runs the first menu item on the simulator and checks the outcome, the words on screen/report and that
nothing unwanted was written. Keys come from the HDD or a USB drive; destinations are chosen with LEFT/RIGHT."""
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import lzfixture as fx  # noqa: E402
from lzfixture import SECTOR, MIB, KEY, OTHERS, TITLE  # noqa: E402

out = Path(sys.argv[1])
work = out/"scnwork"; work.mkdir()
PLAIN, T, FIRST, LAST = fx.master(work)
ENC = fx.encrypt(PLAIN, FIRST, LAST, KEY)


def case(name, setup, script="W5 X R W5", extra=None, dest_root="dev_hdd0"):
    root = out/("scn_" + name)
    for d in ("dev_hdd0", "dev_usb001"):
        (root/d).mkdir(parents=True)
    setup(root)
    env = dict(os.environ, LZ_SIM_ROOT=str(root), LZ_SIM_RES="480", LZ_SIM_SCRIPT=script, LZ_SIM_WAIT_LIMIT="2",
               LZ_SIM_DEC_PART=str(MIB), **(extra or {}))
    with (out/("scn_" + name + ".stderr")).open("wb") as err:
        assert subprocess.run([str(out/"lazsim")], env=env, stderr=err, timeout=600).returncode == 0, name
    reps = sorted((root/dest_root).rglob("REPORT-*.txt"), key=lambda p: p.stat().st_mtime_ns)
    return root, (reps[-1].read_text() if reps else "")


def disc(img):
    return lambda r: fx.make_disc(r, img, T)


def keys(root, where, ks):
    d = root/where/"LAZARUS/KEYS"; d.mkdir(parents=True)
    (d/"LAZARUS_KEYS.txt").write_text("\n".join(f"{k.hex().upper()} Game {i}" for i, k in enumerate(ks)) + "\n")


def written(root):
    return sorted(str(p.relative_to(root)) for p in root.rglob("*") if p.is_file() and "REPORT" not in p.name
                  and p.name != "dev_bdvd.raw" and "dev_bdvd" not in p.parts and "KEYS" not in p.parts)


# --- the disc cannot be identified: say why, write nothing
root, t = case("nodisc", lambda r: None)
assert "outcome=BLOCKED" in t and "No disc found in the drive" in t and not written(root), t
root, t = case("nonps3", lambda r: ((r/"dev_bdvd").mkdir(), (r/"dev_bdvd/readme.txt").write_text("x")))
assert "outcome=BLOCKED" in t and "not a PS3 game disc" in t and not written(root), t


def nosfo(r):
    fx.make_disc(r, PLAIN, T); (r/"dev_bdvd/PS3_GAME/PARAM.SFO").unlink()
root, t = case("nosfo", nosfo)
assert "outcome=BLOCKED" in t and "PARAM.SFO cannot be read" in t and "Preserve RAW" in t and not written(root), t
print("PASS no disc / not a PS3 disc / unreadable PARAM.SFO: BLOCKED with a specific reason, nothing written")

# --- readable disc: JB folder in GAMES, no key needed, no key search
root, t = case("plain", disc(PLAIN))
assert "outcome=COMPLETE" in t and "published=YES" in t and "disc_key=" not in t.replace("disc_key=NOT_TRIED", ""), t
assert (root/f"dev_hdd0/GAMES/{TITLE}-LAZARUS/PS3_GAME/USRDIR/EBOOT.BIN").read_bytes()[:4] == b"SCE\0"
print("PASS readable disc: JB folder in GAMES, no key search")

# --- undecrypted disc: the key may sit on the HDD or on a USB drive
for where in ("dev_hdd0", "dev_usb001"):
    root, t = case("key_" + where, lambda r, w=where: (fx.make_disc(r, ENC, T), keys(r, w, OTHERS[:3] + [KEY])))
    parts = sorted((root/"dev_hdd0/PS3ISO").glob(f"{TITLE}-LAZARUS.iso.*"), key=lambda p: int(p.suffix[1:]))
    assert "outcome=COMPLETE" in t and "disc_key=MATCHED" in t and b"".join(p.read_bytes() for p in parts) == PLAIN, (where, t)
print("PASS undecrypted disc: the key is found on the HDD and on a USB drive; ISO identical to the master")

# --- the key is on both: one match, no ambiguity
root, t = case("key_both", lambda r: (fx.make_disc(r, ENC, T), keys(r, "dev_hdd0", [KEY]), keys(r, "dev_usb001", [KEY])))
assert "outcome=COMPLETE" in t and "disc_key=MATCHED" in t, t
print("PASS the same key on the HDD and a USB drive is not ambiguous")

# --- undecrypted, no key anywhere: nothing written, waits for a re-insertion check, says what to do
root, t = case("nokey", disc(ENC))
assert "outcome=BLOCKED" in t or "outcome=PARTIAL" in t or "outcome=CANCELLED" in t, t
assert "disc_key=NO_KEY_FOLDER" in t and not (root/"dev_hdd0/PS3ISO").exists() and not (root/"dev_hdd0/GAMES").exists(), t
print("PASS undecrypted disc without a key folder: nothing written, key problem reported")

# --- MIXED discs: executable undecrypted / game data does not match; with and without the key
def mixed_eboot(r):
    t0, z = T["PS3_GAME/USRDIR/EBOOT.BIN"][0]
    e1 = t0 + (z + SECTOR - 1) // SECTOR - 1
    img = bytearray(PLAIN); struct.pack_into(">IIII", img, 8, 0, t0 - 1, e1 + 1, LAST)
    fx.make_disc(r, fx.encrypt(bytes(img), t0, e1 + 1, KEY), T); keys(r, "dev_hdd0", [KEY])
root, t = case("mixed_eboot", mixed_eboot)
assert "outcome=COMPLETE" in t and "disc_key=MATCHED" in t and "decrypted_image=PLACED" in t, t
print("PASS only the executable undecrypted + key on the HDD: ISO made")


def mixed_data(r):   # executable fine, game data headers wrong, a key folder that does not fit this disc
    img = bytearray(PLAIN)
    for rel in ("PS3_GAME/USRDIR/data/sound/m0001.sgd", "PS3_GAME/USRDIR/data/movie/op.pam"):
        for lba, z in T[rel]:
            img[lba*SECTOR:lba*SECTOR + 4] = b"\xde\xad\xbe\xef"
    fx.make_disc(r, bytes(img), T); keys(r, "dev_usb001", OTHERS)
root, t = case("mixed_data", mixed_data)
assert "published=NO" in t and "disc_key=NO_MATCHING_KEY" in t and not (root/"dev_hdd0/PS3ISO").exists(), t
print("PASS game data with wrong headers and no fitting key: logical copy kept, never published, key search reported")

# --- destinations: absent USB, USB with the disc image; the HDD stays untouched
DEST_USB000 = "W5 D D G U U X R W5"        # Destination item, RIGHT once (/dev_usb000), back to the first item
DEST_USB001 = "W5 D D G G U U X R W5"
root, t = case("dest_absent", disc(PLAIN), DEST_USB000, dest_root="dev_hdd0")
assert not (root/"dev_hdd0/GAMES").exists() and not (root/"dev_usb000").exists(), written(root)
root, t = case("dest_usb", disc(ENC), DEST_USB001, dest_root="dev_usb001")
assert not (root/"dev_hdd0/PS3ISO").exists(), "wrote to the HDD although a USB drive was chosen"
print("PASS destination: an absent USB drive writes nothing anywhere; a chosen USB drive keeps the HDD untouched")

# --- menu: the main screen holds the essentials; the rest lives in Advanced and O only steps back
txt = out/"scn_menu.txt"
root, t = case("menu", disc(PLAIN), "W5 D X W5 D W5 U W5 O W5 U X R W5", extra={"LZ_SIM_TEXT": str(txt)})
frames = ["0|" + f for f in txt.read_text().split("\n0|") if f.strip()]
main = [f for f in frames if "Create a playable backup" in f and "Destination:" in f and "Advanced  >" in f]
adv = [f for f in frames if "Verify Backup" in f and "Create ISO from RAW" in f and "Preserve RAW (No Key Required) [SQUARE" in f]
assert main and adv, "main menu or Advanced sub-menu not drawn"
assert "Verify Backup" not in main[0] and "O back" in adv[0] and "Inspect Disc Headers" in adv[0], adv[0]
assert "outcome=COMPLETE" in t and "published=YES" in t, "O must only step back out of Advanced; Create still starts"
print("PASS menu: Create / Advanced > / Destination / Exit; the four advanced tools are inside Advanced; O steps back")
