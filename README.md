# Project Lazarus

**Your discs deserve a second life.**

Project Lazarus is a native PS3 application for recovering and preserving original PlayStation 3
game discs that a console is failing to read or boot — most often with the generic **error
80010514** — into a verified, playable backup, without altering the console's firmware or
bypassing authentication.

**Download:** [Project Lazarus v1.0](https://github.com/Crisito87/project-lazarus/releases/tag/v1.0)
— `ProjectLazarus-v1.0.pkg`, with its `SHA256SUMS`. PS3 only. See
[Getting started](#getting-started) before installing, and [Status](#status-of-v10) for
exactly what has, and has not, been hardware-validated.

## Why Lazarus exists

Older PS3 discs — bought new more than a decade ago — are starting to fail on otherwise healthy
consoles, usually with no on-screen explanation beyond **error 80010514**. Sony has never
published an authoritative definition of that code; the console simply refuses to continue
past a certain point in startup.

Investigating one such disc (and two others that followed) under this project showed the data on
the disc itself was often still physically intact: a sector-level read of the disc, taken outside
the console's own authentication path, could succeed even when the console's own boot attempt
could not. That gap — a disc that still *reads* but no longer *boots* on this hardware — is the
problem Lazarus exists to address: give the owner of a disc that no longer boots a way to recover
a verified, playable copy of it, on their own PS3, from their own disc, using only keys they
already own.

Lazarus does not explain *why* a disc stops booting, and does not claim to. A failed boot and
error 80010514 are evidence of a read or authentication problem on *this* console with *this*
disc on *this* day — not proof of disc rot, console damage, or any other specific cause. Lazarus's
job starts after that question, not before it: recover what can still be read, verify it
honestly, and say plainly what is and is not established.

## What Lazarus does

**Create a playable backup** is the one action most owners need. Insert the disc, choose a
destination, press X. Lazarus:

1. **Identifies the disc** — reads the headers of the files the console's normal disc mount
   exposes (no key needed) to tell whether that mount presents the game's content as usable
   plaintext (a **logical** disc, in this document) or still encrypted, and to confirm it is a PS3
   game disc at all. "Logical" describes what GameOS exposes through its mount; it does not mean
   the physical disc itself is unencrypted.
2. **Picks the simplest path that will work, automatically:**
   - A **logical** disc is copied file by file from the mount and placed directly — no key is
     ever searched for or required.
   - A disc whose content the mount still presents encrypted is first checked for one of the
     owner's own disc keys (see [Disc keys](#disc-keys-are-supplied-by-the-owner) below). If a
     fitting key is found, Lazarus reads the disc's sectors and decrypts them during acquisition
     with its own AES-128 implementation and that key, producing a playable ISO directly.
   - If no fitting key is found, Lazarus falls back to a **logical** copy of what the mount
     exposes. Whatever the mount still presents encrypted stays encrypted in that copy; Lazarus
     does not request any decryption beyond the console's ordinary mount. If that copy would not
     be playable, **Lazarus says so before doing anything else** and asks the owner to confirm
     before continuing — it never silently hands back something that looks finished but will not
     boot.
3. **Verifies as it goes.** Every acquisition ends with a mandatory readback: Lazarus re-reads
   what it just wrote to the destination and compares it, block by block, against what it
   recorded while acquiring. A result is only ever reported as complete after that readback
   passes.

### Output formats

- **ISO** — a single logical image, split into FAT32-safe parts (under 4 GiB each) when the
  destination needs it. This is what "Create a playable backup" produces for an encrypted disc
  with a fitting key.
- **JB folder** — the disc's own file tree, placed directly under `GAMES` in the shape a PS3
  reads natively. This is what "Create a playable backup" produces for a logical disc —
  no conversion, no intermediate format, one read and one placement.

### RAW preservation (no key required)

Not every disc can be decrypted at the time it is recovered — the owner's key library may not
have it yet, or the disc may turn out to need one being tracked down. **Preserve RAW** exists for
exactly this case: it keeps every readable sector of the disc, verified, with no key of any kind,
so the one chance to read a failing or aging disc is not lost while a key is still being found.

- Unreadable sectors are recorded in a persistent map rather than guessed at or filled in; a RAW
  preservation is never presented as a complete image until every sector in it has actually been
  read. An incomplete preservation stays marked incomplete, and Create ISO from RAW refuses it.
- A later **Create ISO from RAW** step converts a completed RAW preservation into a playable ISO
  once a fitting key is available — without ever touching the disc again.
- Preservation can be interrupted and resumed; nothing already verified is re-read.

### Adaptive recovery, resume and integrity

The same acquisition engine backs every path above:
- A sector that fails to read is retried with backoff, then isolated and retried individually,
  before the run gives up on it.
- Every run is journaled. A crash, a cancel, or a disc swap does not corrupt what was already
  verified — it is detected and refused, or resumed from exactly where it left off, never
  silently restarted from zero and never silently papered over.
- A sector that still cannot be read after retries stops that part of the run rather than
  substituting guessed bytes — except inside Preserve RAW, whose entire purpose is to keep what
  *can* be read while tracking, explicitly, what could not.
- A healthy, fully readable disc takes the minimum possible path: one source read, one
  destination write, one mandatory destination readback. The adaptive retry, journaling and RAW
  machinery exist for when a disc is *not* healthy — they add no cost to a disc that is.

### Disc keys are supplied by the owner

Lazarus never extracts, derives, or bypasses a disc's key. For a disc with encrypted content, the
owner supplies the key themselves — as a plain text file or a binary `.dkey`/`.key` file, in a
`LAZARUS/KEYS` folder on the console's hard drive or on any attached USB drive — exactly as they
would already need to for any other tool that works with their own legitimately obtained keys.
Lazarus only ever reads a key the owner already placed there; it never writes, exports, or
displays one.

### What "recovered" does and does not mean

These are deliberately kept distinct, and a report never claims one for another:

| Milestone | What it means | Established by |
|---|---|---|
| **Acquisition succeeded** | The bytes were read from the disc and written to the destination | Lazarus, every run |
| **Integrity verified** | What was written matches what was read, byte for byte | Lazarus's mandatory readback, every run |
| **Initialization / boot verified** | The resulting backup starts on a PS3 | The owner, by trying it — Lazarus does not boot anything |
| **Gameplay tested** | The game has been played, not just started | The owner, separately |
| **Independently verified (e.g. against Redump)** | The image matches a trusted, independent reference | The owner, with an external tool — Lazarus does not ship or embed reference hashes |

A disc that reaches "integrity verified" has not necessarily been shown to boot, and a disc that
boots has not necessarily been played through. Say which one you mean.

## Status of v1.0

**Implemented and exercised in the PC-side host-simulator regression suite (69/69 passing at this
commit):** disc identification; automatic logical/encrypted routing; ISO and JB-folder output
named `<game title> [<TITLE_ID>]`; owner-supplied key search (HDD and USB, de-duplicated); the
unplayable-copy confirmation prompt; Preserve RAW (adaptive retry, persistent bad-sector map,
resumable, mandatory readback); Create ISO from RAW; an eject-after-recovery toggle (on by
default); crash/cancel/resume handling across every path above; destination selection.

**Hardware results (2026-12-13 to 2026-12-15), on the owner's own console and discs.** Each run
used the development build of its day, not necessarily the `0c34e02` baseline (see
[BUILD.md](BUILD.md)). Acquisition and readback come from Lazarus's own reports; **boot and
gameplay are the owner's own confirmations**, made on the console after the report was written
(a report's `playability=UNTESTED` describes the state at the end of the run, not afterwards).
Independent reference comparisons were made afterwards, outside Lazarus, against Redump: every
CRC32, MD5, SHA-1, byte count and sector count matched (see the notes below the table for how an
ISO is compared).

| Title | What Lazarus did | Lazarus's own verification | Independent reference | Boot / gameplay (owner) |
|---|---|---|---|---|
| *Hakuna Matata* (BCAS20062), image one | Keyed ISO acquisition, 5 parts | Readback match | **Redump 37220: match** | Did not launch (`8002B603`) |
| *Hakuna Matata* (BCAS20062), image two | Fresh keyed ISO acquisition, 5 parts | Readback match | **Redump 37220: match** | Launched once its game data had been provisioned separately (see below) |
| *Prince of Persia* (BLUS30214) | Keyed ISO acquisition, 2 parts, 20:49 | Readback match | **Redump 10890: match** | Booted; the game's own installation started (owner's video). Installation completion and gameplay not confirmed |
| *MotorStorm* (BCES00006), second run | Keyed ISO acquisition, 15,545,663,488 bytes, 1:00:07.593, zero read errors or retries; published and disc ejected automatically | Readback match | **Redump 7520: match** | Booted (owner's photograph). Gameplay not confirmed |
| *Ridge Racer 7* (BCES00009) | Preserve RAW (all 4,030,432 sectors, no key), then Create ISO from RAW with no further disc read | Readback match at both stages | **Redump 30699: match**, for the RAW preservation and for the converted ISO, separately | Launched and played; works normally |
| *Midway Arcade Origins* (BLUS31083) | Logical JB-folder recovery, 47 files, 193,299,161 bytes, published | Readback match | Not compared | Launched and played |

Notes on the table:
- **How the comparisons were made.** Redump records a PS3 disc in its on-disc form. The RAW
  preservation is in that form already and was hashed directly. A keyed ISO is stored decrypted,
  so its own file hashes differ from Redump's by design; each ISO was normalized in memory back to
  the on-disc form (the disc's plaintext regions left as they are) and that stream was hashed.
  Five comparisons, 56,916,115,456 bytes in total, all matching. A match establishes data
  integrity against an independent reference — not boot, installation or gameplay, which the
  last column covers separately.
- **Hakuna Matata** is why integrity and launch are kept apart. Both images match Redump, and
  image one still did not launch, because the game's first-launch installation of its own game
  data failed. Image two launched only after that game data was provisioned separately: first
  with a PC-assisted preparation, then natively on the PS3 by a title-specific prototype that is
  **not included in this repository** (see **No automatic installation assistant**, below).
  Neither image's launch is something this repository does by itself.
- **MotorStorm**'s *first* attempt, an earlier build's logical copy, verified every byte it
  copied but was structurally unplayable and was deliberately not published; that run is the
  reason the current engine checks structure and routes such discs to a keyed ISO. The result in
  the table is the second run.

**Not yet hardware-validated:** the automatic RAW fallback for a persistently unreadable sector on
a disc with no fitting key (not yet implemented — a planned, not current, capability); recovery
through permanently unreadable sectors on a physical disc; dual-layer (BD-50) PS3 disc
acquisition specifically (acquisition does not special-case layer count, but no BD-50 disc has
been tested on hardware yet). *Midway Arcade Origins* has not been compared against an
independent reference.

Lazarus 1.0 targets the PS3 only, on one console's worth of hardware evidence so far, as listed
above. No general success rate follows from these results, and none of them establishes the
physical cause of error 80010514, which remains unproven. See
[Known limitations](#known-limitations) for everything still outstanding.

## Supported firmware and hardware

- A PS3 that can install and run a homebrew `.pkg`. Lazarus makes no firmware or kernel
  modification of its own, patches nothing, and installs no payload — it only uses PS3 storage
  syscalls already exposed to homebrew applications
  (`sys_storage_open`/`close`/`read`/`get_device_info`, syscalls 600/601/602/609, plus 616 for the
  optional eject).
- Tested so far on one console only, the owner's own, running custom firmware. **Lazarus has not
  been tested on PS3HEN**, nor on other PS3 models, firmware versions or CFW variants.
- A FAT32-formatted USB drive, or the console's own hard drive, as destination and/or key
  storage.

## Known limitations

- **Independent verification (e.g. against Redump) is an owner task, performed outside Lazarus.**
  Lazarus verifies that what it wrote matches what it read from the disc; it does not ship or
  embed any third-party reference database, and a "verified" result from Lazarus is never a
  substitute for that external comparison.
- **Boot and gameplay are not tested by Lazarus.** See the milestones table above.
- There is no automatic fallback from a direct ISO acquisition into Preserve RAW yet when a
  sector is persistently unreadable and no key is available; today that case stops the run with a
  clear message instead.
- Dual-layer (BD-50) PS3 discs are not specially handled or specifically hardware-tested yet.
- Disc-key handling depends entirely on the owner already possessing a legitimately obtained key
  for their own disc; Lazarus has no mechanism, planned or otherwise, to obtain one on the
  owner's behalf.
- Compatibility with PS3HEN, and with any firmware or CFW beyond the one console this has run
  on, is untested.
- **No automatic installation assistant.** A native mechanism for placing a recovered image so
  the console treats it as installed game data was prototyped as a set of separate proofs of
  concept, not included in this repository, and is deferred to a future, separate development
  effort — not a blocker for 1.0, and not part of it. Where a game needs its own first-launch
  install, Lazarus does not guarantee that install succeeds: it hands the owner a verified backup
  and otherwise stays out of the console's own installation path, which is a separate mechanism
  Lazarus does not control.

## Getting started

Download `ProjectLazarus-v1.0.pkg` from the
[v1.0 release](https://github.com/Crisito87/project-lazarus/releases/tag/v1.0) and check it against
the release's `SHA256SUMS` (`sha256sum -c SHA256SUMS`). To build the same package yourself from
source, see [BUILD.md](BUILD.md).

### Installing Lazarus

- Copy the `.pkg` to a FAT32 USB drive (or the console's hard drive) and install it with the
  XMB's package installer: "Install Package Files" / Package Manager on custom firmware. PS3HEN
  provides its own Package Manager in the XMB, which can install it the same way — but Lazarus
  itself **has not been tested on HEN**.
- Lazarus then appears in the XMB as *LAZARUS Disc Recovery* and launches like any other
  application. It is self-contained: it makes no firmware change and installs no payload (see
  [Execution boundaries](CONTRIBUTING.md) for the exact rules it is held to).

### Playing a recovered backup is a separate step

Installing Lazarus and launching what it recovers are two different things. Lazarus writes a
verified backup — an ISO under `PS3ISO`, or a JB folder under `GAMES` — and stops there. Mounting
and launching that backup is done with a backup manager you already use (for example webMAN MOD,
multiMAN or IRISMAN); Lazarus does not mount, launch or install games. A game that performs its own
first-launch installation does so through the console's normal path, which Lazarus does not
control (see [Known limitations](#known-limitations)).

### Choosing a destination

- Lazarus writes to either the console's own internal hard drive or an attached USB drive,
  whichever you pick at the start of a run — it does not require a specific one.
- A USB destination must be FAT32-formatted (the PS3's own requirement for external storage, not
  something Lazarus adds), which is also why ISO output is split into under-4-GiB parts.
- Either destination needs enough free space for the disc's full size up front — Preserve RAW and
  a logical/keyed ISO acquisition are both roughly disc-sized; there is no partial-space mode.
- A disc key, if the disc needs one, is read from a `LAZARUS/KEYS` folder on whichever
  destination (HDD or USB) you have it on — see [Disc keys](#disc-keys-are-supplied-by-the-owner).

### The limits of what Lazarus's own verification tells you

Lazarus's mandatory readback (see the milestones table above) tells you the bytes it wrote match
the bytes it read from your disc — nothing more. It is not a substitute for comparing the result
against an independent, trusted reference such as Redump, and it says nothing about whether the
backup will boot or play correctly; both of those are for the owner to confirm separately, on
their own console, as described in that table.

## Documentation

- [BUILD.md](BUILD.md) — build from source, reproduce the regression suite.
- [CHANGELOG.md](CHANGELOG.md) — what changed, release to release.
- [CONTRIBUTING.md](CONTRIBUTING.md) — how to propose a change.
- [README.pt-BR.md](README.pt-BR.md) — this document, in Brazilian Portuguese.
- [NOTICE.md](NOTICE.md) — third-party components and their licenses.

## License

GNU General Public License v3.0 or later — see [LICENSE](LICENSE). See [NOTICE.md](NOTICE.md) for
the dependency and licensing review behind that choice. The installable package carries the same
license text and third-party notices in `USRDIR/LICENSES/`.
