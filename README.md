# Project Lazarus

**Your discs deserve a second life.**

Project Lazarus is a native PS3 application for recovering and preserving original PlayStation 3
game discs that a console is failing to read or boot — most often with the generic **error
80010514** — into a verified, playable backup, without altering the console's firmware or
bypassing authentication.

This is a private, pre-1.0 snapshot (baseline commit `6a6a279`). It is shared for review and
feedback, not as a finished public release. See [Status](#status-of-this-snapshot) below.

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

1. **Identifies the disc** — reads its on-disc headers (no key needed) to tell a plain, logical
   PS3 disc from one with encrypted content, and to confirm it is a PS3 game disc at all.
2. **Picks the simplest path that will work, automatically:**
   - A **logical** disc (no encrypted content) is read and placed directly — no key is ever
     searched for or required.
   - A disc with encrypted content is first checked for one of the owner's own disc keys
     (see [Disc keys](#disc-keys-are-supplied-by-the-owner) below). If a fitting key is found, Lazarus
     decrypts during acquisition and produces a playable ISO directly.
   - If no fitting key is found, Lazarus falls back to a **logical** copy of the disc's own
     filesystem. If that copy would not be playable (because key content stays encrypted),
     **Lazarus says so before doing anything else** and asks the owner to confirm before
     continuing — it never silently hands back something that looks finished but will not boot.
3. **Verifies as it goes.** Every acquisition ends with a mandatory readback: Lazarus re-reads
   what it just wrote to the destination and compares it, block by block, against what it
   recorded while acquiring. A result is only ever reported as complete after that readback
   passes.

### Output formats

- **ISO** — a single logical image, split into FAT32-safe parts (under 4 GiB each) when the
  destination needs it. This is what "Create a playable backup" produces for an encrypted disc
  with a fitting key.
- **JB folder** — the disc's own file tree, placed directly under `GAMES` in the shape a PS3
  reads natively. This is what "Create a playable backup" produces for a plain, logical disc —
  no conversion, no intermediate format, one read and one placement.

### RAW preservation (no key required)

Not every disc can be decrypted at the time it is recovered — the owner's key library may not
have it yet, or the disc may turn out to need one being tracked down. **Preserve RAW** exists for
exactly this case: it keeps every readable sector of the disc, verified, with no key of any kind,
so the one chance to read a failing or aging disc is not lost while a key is still being found.

- Unreadable sectors are recorded in a persistent map rather than guessed at or filled in; a RAW
  preservation is never presented as a complete image until every sector in it has actually been
  read (or the owner explicitly accepts a documented gap).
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

## Status of this snapshot

**Implemented and exercised in the PC-side host-simulator regression suite (68/68 passing at this
commit):** disc identification; automatic logical/encrypted routing; ISO and JB-folder output;
owner-supplied key search (HDD and USB, de-duplicated); the unplayable-copy confirmation prompt;
Preserve RAW (adaptive retry, persistent bad-sector map, resumable, mandatory readback); Create ISO
from RAW; crash/cancel/resume handling across every path above; destination selection.

**Hardware-validated (2026-12-14), on the owner's own console and discs:**
- *Hakuna Matata* (BCAS20062) — encrypted disc, owner-supplied key, keyed ISO acquisition
  **COMPLETE**, booted from the published GD on the console.
- *Prince of Persia* (BLUS30214) — encrypted disc, owner-supplied key, keyed ISO acquisition
  **COMPLETE**. Independent Redump comparison of the resulting image is an outstanding owner task
  (see [Known limitations](#known-limitations)).
- An installation-assistant mechanism (three successive proofs of concept) for placing a
  recovered image so the console treats it as installed game data.

**Not yet hardware-validated:** Preserve RAW and Create ISO from RAW (host-simulator only so far);
the automatic RAW fallback for a persistently unreadable sector on a disc with no fitting key
(not yet implemented — a planned, not current, capability); DVD-9/dual-layer acquisition
specifically (acquisition does not special-case layer count, but no dual-layer disc has been
tested on hardware yet).

**Out of scope for this snapshot by design** (see [Known limitations](#known-limitations)):
experimental PS2 disc support and PS1/PS2 CD-ROM research both exist as separate, isolated
research branches and are intentionally **excluded from this repository**.

Lazarus 1.0 is not declared final until the hardware tests above are completed. This snapshot is
not that release.

## Supported firmware and hardware

- A PS3 capable of installing and running an unsigned/homebrew `.pkg` (custom firmware or HEN).
  Lazarus makes no firmware or kernel modification of its own, patches nothing, and installs no
  payload — it only uses PS3 storage syscalls already exposed to any signed or homebrew
  application (`sys_storage_open`/`close`/`read`/`get_device_info`, syscalls 600/601/602/609).
- Validated so far on one specific console and CFW/HEN configuration (the owner's own). Behavior
  on other PS3 models, firmware versions, or CFW/HEN variants is **not yet independently
  confirmed**.
- A FAT32-formatted USB drive, or the console's own hard drive, as destination and/or key
  storage.

## Known limitations

- **Independent verification (e.g. against Redump) is an owner task, performed outside Lazarus.**
  Lazarus verifies that what it wrote matches what it read from the disc; it does not ship or
  embed any third-party reference database, and a "verified" result from Lazarus is never a
  substitute for that external comparison.
- **Boot and gameplay are not tested by Lazarus.** See the milestones table above.
- Preserve RAW and Create ISO from RAW have not yet been exercised on real hardware.
- There is no automatic fallback from a direct ISO acquisition into Preserve RAW yet when a
  sector is persistently unreadable and no key is available; today that case stops the run with a
  clear message instead.
- Dual-layer (DVD-9-equivalent, BD-50) PS3 discs are not specially handled or specifically
  hardware-tested yet.
- Disc-key handling depends entirely on the owner already possessing a legitimately obtained key
  for their own disc; Lazarus has no mechanism, planned or otherwise, to obtain one on the
  owner's behalf.
- Firmware/CFW/HEN compatibility beyond the one console this has run on is unverified.
- PS1 and PS2 disc support (CD and DVD) is research-stage work on separate, excluded branches —
  not present in this repository and not part of Lazarus 1.0.

## Getting started

See [BUILD.md](BUILD.md) to build from source, and the sections above for what each menu item
does. There is no installer or binary release in this repository yet — see
[Status](#status-of-this-snapshot).

## Documentation

- [BUILD.md](BUILD.md) — build from source, reproduce the regression suite.
- [CHANGELOG.md](CHANGELOG.md) — what changed, release to release.
- [CONTRIBUTING.md](CONTRIBUTING.md) — how to propose a change.
- [README.pt-BR.md](README.pt-BR.md) — this document, in Brazilian Portuguese.
- [NOTICE.md](NOTICE.md) — third-party components and their licenses.

## License

GNU General Public License v3.0 or later — see [LICENSE](LICENSE). See [NOTICE.md](NOTICE.md) for
the dependency and licensing review behind that choice. This repository is private; being
licensed GPL-3.0 does not by itself make it public — that stays a separate decision (see
[Status](#status-of-this-snapshot)).
