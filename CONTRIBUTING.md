# Contributing

This is a private repository at an early, pre-1.0 stage. If you have access to it, the notes below
explain how the project is run and what any change — including from the owner's own tooling — is
expected to respect.

## Execution boundaries (hard rules)

These apply to every change, without exception, and are not a style preference:

1. **No firmware modification.** No kernel/LV1/LV2 patches, no payloads.
2. **No authentication bypass, no key extraction, no key injection, no decryption without the
   owner's own key.** Disc decryption only happens with a key the owner already supplies, from
   their own `LAZARUS/KEYS` folder. Lazarus never derives, extracts or stores a key itself.
3. **No write operations against optical media or the drive.** No `WRITE*`, `FORMAT`,
   `MODE SELECT`, `WRITE BUFFER`, and never syscall 603. The one authorized exception is a single,
   fixed, non-data eject command (`START STOP UNIT` via syscall 616) after "Create a playable
   backup" ends complete, and only there — it carries no payload and performs no other operation.
4. **No automatic deployment to a console.** Builds are installed by hand.
5. **No disc-authentication syscall.** Never call syscall 864 or a vendor/key ATAPI command
   (`REPORT KEY`/`SEND KEY`, `0xA3`/`0xA4`, `0xE0`-`0xFF`).
6. **No proprietary game data and no cryptographic key material in the repository**, in any file,
   commit message, issue, or comment — not even a fragment, not even for a bug report. See the
   issue templates for how to describe a problem without attaching protected content.

Every PS3 build is checked against (1)-(5) mechanically: see `tools/lz_syscall_inventory.py` and
`BUILD.md` §2.3. That tool only flags syscalls 603 and 864 as forbidden; it also prints every other
syscall number it finds, including 616 (the eject above), for the reviewer to read, but a clean
run proves the absence of exactly those two syscalls — nothing more general about the binary's
behavior. A change that needs a new syscall should say so explicitly in its description, so the
reviewer knows to look.

## Recovery cost must be proportional to the difficulty of the disc

A healthy, fully readable disc should take the minimum possible path through the acquisition
engine: one source read, one destination write, one mandatory destination readback. Advanced
machinery (adaptive retry, journaling, Preserve RAW) exists for when a disc is *not* healthy, or
when the owner explicitly asks for it — it must never add cost to a disc that doesn't need it.

Any change that touches an existing acquisition path should be measured against the previous
build (sectors read from the source, bytes written to the destination, elapsed time on a healthy
disc), not just checked for correctness. `make -f Makefile.lazarus.host ... perf` exists for this.

## What a change should include

- **Host-simulator tests** for new behavior, in the style of the existing `tests/test_lazarus_*.py`
  files — these run without a PS3 or the toolchain and are what CI-equivalent review relies on.
- **No synthetic game content, no real disc key, no console identifier, in a test fixture, a log,
  or a commit.** Test fixtures build their own tiny synthetic discs; see `tests/lzfixture.py`.
- **A plain description of what the change does and does not establish** — this project
  distinguishes acquisition, integrity verification, boot, and gameplay testing on purpose (see
  the README), and a change description should not blur that distinction either.
- For anything that changes the acquisition, journal, or retry behavior: confirmation that the
  mandatory destination readback still runs, and still runs before any result is reported
  complete. This is treated as a correctness invariant, not an optional check.

## Hardware testing

Hardware results from anyone with a PS3 and their own legitimately owned discs are welcome and
useful — this project has one console's worth of hardware evidence, and more consoles, firmware
versions and discs are exactly what it needs next. A pull request or issue can propose a change
and show host-simulator evidence for it; a hardware result (yours or the owner's) is always
attributed to whoever actually ran it and is never asserted on someone else's behalf.

**Before sharing a hardware report, sanitize it.** Lazarus's own reports and logs do not contain
disc keys, but the *path* to your key file, its filename, or the disc's own license label can
still end up in a pasted log line, a screenshot, or a file path you copy in — and a file path can
contain your own system username. Check for and remove:
- The filename or path of any `.dkey`/`.key`/`.txt` key file (e.g. `/dev_hdd0/.../KEYS/mykeys.txt`).
- A disc's own internal label string, if it happens to include something you'd rather not publish.
- Your own OS username or home-directory path, if it appears in a path you're pasting from a PC.
- Anything else personally identifying that isn't needed to describe the result.

The issue templates below are written to avoid asking for any of this in the first place; fill
them in rather than attaching a raw log, a full report file, or a screenshot of one.

## Reporting a bug or a hardware result

Use the issue templates (`.github/ISSUE_TEMPLATE/`). They ask for exactly the information above
and exclude disc keys, dumps, and other protected content by construction — fill them in rather
than attaching raw logs or images.
