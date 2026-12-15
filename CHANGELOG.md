# Changelog

Format: [Keep a Changelog](https://keepachangelog.com/en/1.1.0/)-style, newest first. Dates are
when the decision/change was made, not a calendar release date — this project has not shipped a
public, versioned release yet.

## [Unreleased]

Private pre-1.0 snapshot, baseline commit `0c34e02`. Not yet hardware-validated: Preserve RAW,
Create ISO from RAW, automatic RAW fallback (not yet implemented), dual-layer discs.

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

### Hardware-validated
- *Hakuna Matata* (BCAS20062): keyed ISO acquisition complete; booted from the published GD.
- *Prince of Persia* (BLUS30214): keyed ISO acquisition complete. Independent Redump comparison
  of the resulting image is still an owner task, not yet performed.

### Known limitations at this snapshot
See the README's "Known limitations" section. In short: Preserve RAW and Create ISO from RAW are
PC-simulator-only so far; there is no automatic fallback into Preserve RAW yet when a direct ISO
acquisition hits a persistently unreadable sector with no key available; dual-layer PS3 discs are
untested on hardware; firmware/CFW/HEN compatibility beyond the one console this has run on is
unverified.

---

Earlier development (disc diagnostics without acquisition, a separate standalone PS3 Recovery
proof of concept, and the staged integration into one unified application) predates this
changelog and is not itemized here; it is preserved in the private development history.
