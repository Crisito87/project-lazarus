# Building Project Lazarus

Two separate builds: a **host regression suite** (no PS3 toolchain needed, runs on Linux/macOS)
and the **real PS3 package** (needs the pinned PSL1GHT toolchain, built once in a container).

Everything below was re-verified from this exact repository tree, with no other source present,
at commit `0c34e02` (SHA-256 of the resulting PS3 ELF: `375516842175e3b9c943917a2b51d77a4840dd44108f7c06a42ec71945022355`;
69/69 host-simulator scenarios passing). **This is the current production baseline, not the exact
binary every hardware result below was produced from** — this project's hardware results (see
[README.md](README.md#status-of-v10)) were gathered across several builds as the engine
developed, several of them predating this baseline. Each hardware result records its own build
where that is known; do not assume a result used this exact ELF unless it says so.

## 1. Host regression suite

Requirements: a C compiler (`clang` or `gcc`), `python3`, and the `cryptography` PyPI package
(only `test_lazarus_decrypt.py` and `test_lz_aes.py` need it — they exercise the AES path against
an independent reference implementation).

```sh
pip install cryptography   # once, if you don't already have it

cd src
make -f Makefile.lazarus.host OUT=/absolute/path/to/a/new/scratch/dir
```

This builds two host-simulated binaries (`lazsim`, the full app under a PC-side simulation of the
PS3 backend; `narmsim`, a standalone harness for the file-acquisition engine) and one unit-test
binary (`aes_test`), then runs the full suite:

- `test_lazarus_host.py` — menu, identification, basic acquisition
- `test_lazarus_representation.py` — on-screen number/size formatting
- `test_lz_aes.py` — AES-128-CBC against the `cryptography` package, byte for byte
- `test_lazarus_decrypt.py` — keyed ISO acquisition, resume, wrong/missing key handling
- `test_lazarus_raw.py` — Preserve RAW: bad sectors, resume, crash recovery, Create ISO from RAW
- `test_lazarus_playable.py` — the unplayable-copy confirmation prompt, elapsed-time reporting
- `test_lazarus_scenarios.py` — every disc/key/destination combination end to end

All 69 scenarios across these files must pass (`[exited with code 0]`). `OUT` must be a new,
empty, absolute path — the Makefile creates it and refuses to reuse an existing one.

Optional, not run by default (compares the current source against a pinned earlier commit for
read/byte/time regressions — needs `git` and that commit to be reachable, so it only works inside
a full clone with history, not a single-commit snapshot):

```sh
make -f Makefile.lazarus.host OUT=/absolute/path/to/a/new/scratch/dir perf
```

## 2. PS3 package

### 2.1 One-time: the toolchain container

Requirements: Docker, and the pinned upstream sources. Lazarus does not vendor the toolchain; pin
and fetch it yourself:

```sh
mkdir -p /path/to/a/build/area/src
git clone https://github.com/ps3dev/ps3toolchain /path/to/a/build/area/src/ps3toolchain
git -C /path/to/a/build/area/src/ps3toolchain checkout de85d7d5d11dc0a99d823ece3d440eea46c34d0f

git clone https://github.com/ps3dev/PSL1GHT /path/to/a/build/area/src/PSL1GHT
git -C /path/to/a/build/area/src/PSL1GHT checkout 48476fcde9e1baee0ac67382e7e172b5976f8934
```

Build the container image from `env/Dockerfile` (a thin Debian 13 base with the build
dependencies for ps3toolchain/PSL1GHT — see the file for exact packages), tag it `lazarus-env:0.1`,
then build the toolchain itself inside it, with the build area above mounted at `/work`:

```sh
docker build -t lazarus-env:0.1 env/
LZ_BUILD=/path/to/a/build/area env/lz-docker.sh bash env/build_toolchain.sh
```

This installs PPU/SPU binutils, GCC and newlib (no gdb, no ps3libraries) plus PSL1GHT into
`$LZ_BUILD/ps3dev`, which `env/lz-docker.sh` always mounts at `/opt/ps3dev` inside the container.
It takes a while; it only needs to be done once per `$LZ_BUILD`.

`env/lz-docker.sh` requires `LZ_BUILD` to be set explicitly (no default — pick a path with
several GiB free) and refuses to run if `/` itself has less than 5 GiB free. That floor is
intentional — adjust the script if your environment genuinely needs a different one, don't bypass
it blindly.

### 2.2 The package itself

From the repository root, with the same `LZ_BUILD` as in 2.1:

```sh
LZ_BUILD=/path/to/a/build/area env/lz-docker.sh bash -c "cd /project/src && make -f Makefile.lazarus pkg"
```

`env/lz-docker.sh` mounts the repository root at `/project` and runs unprivileged
(`--cap-drop ALL --security-opt no-new-privileges`, non-root `--user`), with the toolchain
mounted read-write at `/opt/ps3dev` only because PSL1GHT's own rules write a few generated files
there during a build.

Output: `src/build-ps3-unified-preview/out/lazarus_unified.pkg` (install this one; the release
asset `ProjectLazarus-v1.0.pkg` is this file renamed) and
`lazarus_unified.gnpdrm.pkg` (a GNPDRM-wrapped variant produced by the same toolchain step, not
needed for a normal install). The title ID is `LAZR00007`.

### 2.3 Verifying the syscall surface

Lazarus's execution boundaries (see `CONTRIBUTING.md`) forbid syscall 603 (storage write) and 864
(disc authentication) anywhere in the built binary. Check any build against that with:

```sh
LZ_BUILD=/path/to/a/build/area env/lz-docker.sh bash -c \
  "ppu-objdump -d /project/src/build-ps3-unified-preview/out/lazarus_unified.elf | python3 /project/tools/lz_syscall_inventory.py"
```

Expect `603 present: False | 864 present: False` and `CLEAN: no forbidden syscalls (603/864)` at
the end. The tool is offline and read-only: it only parses the disassembly text piped into it.

This proves the absence of exactly those two syscalls, nothing more general. The full printed
list will include others that are expected and fine — notably 616, the single, fixed, non-data
eject (`START STOP UNIT`) issued after "Create a playable backup" ends complete (see
`CONTRIBUTING.md`, rule 3). Seeing 616 in the list is normal, not a finding.

## 3. Generated assets (only if you need to regenerate them)

- `src/pkg/ICON0_LAZARUS.PNG` (the app's XMB cover) is produced by `tools/make_icon.py`. It draws
  original artwork and rasterizes text with a system-installed Lato font (SIL OFL) — the font
  itself is not bundled or redistributed, only pixels it produced are.
- `src/app/font/lz_font.h` (the in-app bitmap font) is a derived, Modified Version of Terminus
  Font (SIL OFL 1.1), generated by `tools/gen_font.py` from the `.psf.gz` consolefont as shipped
  by Debian/Ubuntu's `console-setup` package. See `src/app/font/OFL.txt` and `NOTICE.md`.

Neither needs to be regenerated to build the package — both outputs are already committed.
