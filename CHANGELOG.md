# Changelog

Format: [Keep a Changelog](https://keepachangelog.com/en/1.1.0/)-style, newest first. Dates are
when the decision/change was made, not a calendar release date — this project has not shipped a
public, versioned release yet.

## [1.0] - 2026-12-15

Baseline commit `0c34e02`. This repository remains private until the owner explicitly authorizes
publication. Not yet hardware-validated: the automatic RAW fallback (not yet implemented),
recovery through permanently unreadable sectors on a physical disc, and dual-layer (BD-50) discs.

### Added
- **Create a playable backup**: the single main-menu action that automatically identifies a disc,
  tries the simplest acquisition path that will produce a playable result (logical straight to a
  JB folder, or keyed straight to an ISO), and falls back to a logical copy — with an explicit,
  owner-confirmed warning — when no fitting key is available.
- A confirmation prompt (`ask_unplayable`) before producing a known-unplayable logical copy; the
  time spent waiting on it is excluded from the run's reported elapsed time.
- Elapsed time shown on the result screen for every run.
- **Preserve RAW (No Key Required)**: sector-level preservation of a disc with no decryption, a
  persistent bad-sector map, resumable acquisition, and a mandatory destination readback before
  any result is reported as complete.
- **Create ISO from RAW**: converts a completed RAW preservation into a playable ISO once a
  fitting key is available, without reading the disc again.
- A two-level menu: the four advanced tools (Verify Backup, Inspect Disc Headers, Preserve RAW,
  Create ISO from RAW) moved into an "Advanced" submenu, off the main menu.
- An owner-supplied disc-key importer: plain hex-text or binary `.dkey`/`.key` files in a
  `LAZARUS/KEYS` folder on the HDD or any USB drive, de-duplicated across both.
- An eject of the disc after "Create a playable backup" ends complete, now an owner choice
  (toggled from the main menu), on by default.
- The published GAMES folder / PS3ISO file is now named `<game title> [<TITLE_ID>]`, reading the
  title from the disc's own PARAM.SFO; falls back to the bare TITLE_ID if none is readable. A
  title already published under the previous `<TITLE_ID>-LAZARUS` name keeps that name.
- Updated application icon/cover and title ("LAZARUS Disc Recovery").

### Investigated, not included, deferred
- A native installation-assistant mechanism (three successive proofs of concept) for placing a
  recovered image so the console treats it as installed game data, and a "Learn Mode" to derive
  its file-placement profile automatically from an existing install. Neither is included in this
  repository or part of 1.0; both are deferred to a future, separate development effort.

### Hardware results (2026-12-13 to 2026-12-15)
Owner's own console and discs; each run used the development build of its day, not necessarily
the baseline above. Acquisition/readback figures are from Lazarus's own reports; boot,
installation and gameplay are the owner's own confirmations, made after the report was written.
Redump comparisons were made afterwards, outside Lazarus: every CRC32, MD5, SHA-1, byte count and
sector count matched. A RAW preservation was hashed directly; a keyed ISO, which is stored
decrypted, was normalized in memory back to its on-disc form first. A Redump match establishes
data integrity only.
- *Hakuna Matata* (BCAS20062): image one — keyed ISO, readback match, **Redump 37220 match**, did
  not launch (`8002B603`). Image two — fresh keyed ISO, readback match, **Redump 37220 match**;
  launched after its game data was provisioned separately (a PC-assisted preparation, then
  natively by a title-specific prototype not included in this repository).
- *Prince of Persia* (BLUS30214): keyed ISO, 2 parts, 20:49, readback match, **Redump 10890
  match**. Owner: booted and the game's own installation started (video). Installation completion
  and gameplay are not confirmed.
- *MotorStorm* (BCES00006), second run: keyed ISO, 15,545,663,488 bytes in 1:00:07.593, zero read
  errors or retries, readback match, published, disc ejected, **Redump 7520 match**. Owner: booted
  (photograph). Gameplay is not confirmed. (The first run, an earlier build's logical copy, was
  structurally unplayable and deliberately not published.)
- *Ridge Racer 7* (BCES00009): Preserve RAW of all 4,030,432 sectors with no key, then Create ISO
  from RAW with no further disc read; readback match at both stages; **Redump 30699 match** for
  the RAW preservation and for the converted ISO, separately. Owner: launched and played, works
  normally.
- *Midway Arcade Origins* (BLUS31083): logical JB-folder recovery, 47 files, 193,299,161 bytes,
  readback match, published; not compared against an independent reference. Owner: launched and
  played.

### Known limitations at this snapshot
See the README's "Known limitations" section. In short: there is no automatic fallback into
Preserve RAW yet when a direct ISO acquisition hits a persistently unreadable sector with no key
available; recovery through permanently unreadable sectors is untested on a physical disc;
dual-layer (BD-50) PS3 discs are untested on hardware; firmware/CFW/HEN compatibility beyond the
one console this has run on is unverified. The physical cause of error 80010514 remains unproven.

---

Earlier development (disc diagnostics without acquisition, a separate standalone PS3 Recovery
proof of concept, and the staged integration into one unified application) predates this
changelog and is not itemized here.
