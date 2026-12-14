"""D-038: measure performance next to function. The healthy-disc Recover paths of the current sources must cost the
same as the baseline build (default bdaab6e): same drive sectors read, same bytes written to the destination, and
elapsed time within noise. Both are built here with -O2 and no sanitizers, from the same fixture.

usage: test_lazarus_perf.py <scratch dir> [baseline git rev]      (run from the repository root)
"""
import hashlib
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from lzfixture import *  # noqa: E402,F401,F403

out = Path(sys.argv[1])
BASE = sys.argv[2] if len(sys.argv) > 2 else "bdaab6e"
SRC = Path("src")
TOL = 1.25                       # elapsed time: current / baseline, best of RUNS (noise on a shared machine)
RUNS = 5
SOURCES = ["unified/main_lazarus.c", "unified/lzu.c", "unified/lzu_iso.c", "unified/lzu_bd.c", "core/lz_aes.c",
           "advanced/narm.c", "advanced/ps3_region_probe.c", "tests/hostsim_ps3.c", "app/ui.c", "core/lz_sha256.c",
           "core/lz_md5.c", "core/lz_parse.c"]
DEFS = ["-DLZ_UNIFIED_HOST", "-DLZ_NARM_HOST", "-DLZ_LAZARUS_HOST", "-DHS_NO_BACKEND"]
LOG_PATCH = ('    if (!g_f || !n || n > LZB_MAX || lba + n > g_n) return -1;\n',
             '    if (!g_f || !n || n > LZB_MAX || lba + n > g_n) return -1;\n'
             '    if (getenv("LZ_SIM_RAW_LOG")) { static FILE *lg; if (!lg) lg = fopen(getenv("LZ_SIM_RAW_LOG"),"a");\n'
             '        if (lg) { fprintf(lg,"%llu %u\\n",(unsigned long long)lba,n); fflush(lg); } }\n')


def build(tree, exe, patch_log):
    if patch_log:                                       # the baseline predates the read log: add the same two lines
        p = tree/"unified/lzu_bd.c"; s = p.read_text()
        assert LOG_PATCH[0] in s, "baseline lzu_bd.c layout changed"
        p.write_text(s.replace(LOG_PATCH[0], LOG_PATCH[1], 1))
    cmd = ["clang", "-std=gnu99", "-O2", "-w", f"-I{tree}/tests/host_stubs", f"-I{tree}/core", *DEFS, "-o", str(exe),
           *[str(tree/s) for s in SOURCES], "-lpthread"]
    subprocess.run(cmd, check=True)


base_tree = out/"base"
base_tree.mkdir(parents=True)
arch = subprocess.run(["git", "archive", BASE, "src"], check=True, capture_output=True).stdout
subprocess.run(["tar", "-x", "-C", str(base_tree)], input=arch, check=True)
build(base_tree/"src", out/"lazsim_base", True)
build(SRC, out/"lazsim_cur", False)
(out/"base_tree_ok").write_text(BASE)

work = out/"perfwork"
work.mkdir()
PLAIN, T, FIRST, LAST = master(work)
ENC = encrypt(PLAIN, FIRST, LAST, KEY)


def sizes(root):
    return sum(p.stat().st_size for p in (root/"dev_hdd0").rglob("*") if p.is_file())


def sizes_of_run(exe, name, disc, keys):
    root = out/name
    for d in ("dev_hdd0", "dev_usb001"):
        (root/d).mkdir(parents=True)
    make_disc(root, disc, T)
    if keys:
        k = root/"dev_usb001/LAZARUS/KEYS"; k.mkdir(parents=True)
        (k/"LAZARUS_KEYS.txt").write_text(KEY.hex().upper() + " Test (Japan)\n")
    log = out/(name + ".reads")
    env = dict(os.environ, LZ_SIM_ROOT=str(root), LZ_SIM_RES="480", LZ_SIM_SCRIPT="W5 X R W5", LZ_SIM_WAIT_LIMIT="2",
               LZ_SIM_DEC_PART=str(MIB), LZ_SIM_RAW_LOG=str(log))
    t0 = time.perf_counter()
    rc = subprocess.run([str(exe)], env=env, stderr=subprocess.DEVNULL, timeout=600).returncode
    dt = time.perf_counter() - t0
    assert rc == 0, (name, rc)
    reps = sorted((root/"dev_hdd0/LAZARUS").rglob("REPORT-*.txt"), key=lambda p: p.stat().st_mtime_ns)
    assert "outcome=COMPLETE" in reps[-1].read_text(), reps[-1].read_text()
    n = sum(int(l.split()[1]) for l in log.read_text().splitlines()) if log.exists() else 0
    written = sizes(root)
    digest = hashlib.sha256()
    outs = list((root/"dev_hdd0/PS3ISO").glob("*")) + [p for p in (root/"dev_hdd0/GAMES").rglob("*") if p.is_file()]
    for p in sorted(outs):
        if p.is_file():
            digest.update(str(p.relative_to(root)).encode()); digest.update(p.read_bytes())
    shutil.rmtree(root)
    return dt, n, written, digest.hexdigest()


for label, disc, keys in (("logical", PLAIN, False), ("keyed", ENC, True)):
    res = {}
    for tag, exe in (("base", out/"lazsim_base"), ("cur", out/"lazsim_cur")):
        runs = [sizes_of_run(exe, f"{label}_{tag}_{i}", disc, keys) for i in range(RUNS)]
        assert len({(r[1], r[3]) for r in runs}) == 1, (label, tag, "runs disagree", [r[1:3] for r in runs])
        res[tag] = (min(r[0] for r in runs), runs[0][1], max(r[2] for r in runs), runs[0][3])
    (bt, bn, bw, bh), (ct, cn, cw, ch) = res["base"], res["cur"]
    assert cn == bn, f"{label}: drive sectors read {cn} vs baseline {bn}"
    assert ch == bh, f"{label}: the recovered output differs from the baseline's"
    assert abs(cw - bw) <= bw // 200, f"{label}: destination bytes {cw} vs baseline {bw}"   # job records carry timestamps
    assert ct <= bt * TOL, f"{label}: elapsed {ct:.2f}s vs baseline {bt:.2f}s (limit x{TOL})"
    print(f"PASS perf {label}: drive sectors {cn} (= baseline), destination bytes {cw} (baseline {bw}), identical output, "
          f"elapsed {ct:.2f}s vs {bt:.2f}s baseline (x{ct / bt:.2f}, limit x{TOL})")
