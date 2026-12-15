# Changelog

Format: [Keep a Changelog](https://keepachangelog.com/en/1.1.0/)-style, newest first. Dates are
when the decision/change was made, not a calendar release date — this project has not shipped a
public, versioned release yet.

## [1.0] - 2026-12-15

Baseline commit `0c34e02`. This repository remains private until the owner explicitly authorizes
publication. Not yet hardware-validated: the automatic RAW fallback (not yet implemented),
dual-layer (BD-50) discs, and boot/gameplay for anything beyond Hakuna Matata's boot — which used
a separate, not-included GD-provisioning prototype, not this engine alone.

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

### Hardware-validated (2026-12-14 to 2026-12-15)
- *Hakuna Matata* (BCAS20062): keyed ISO acquisition complete and independently readback-verified
  by this engine. Booting it used a second, separate step: a not-included GD-provisioning
  prototype (see [Investigated, not included, deferred](#investigated-not-included-deferred)
  above) published that image as console game data, and it is that published copy which booted —
  not an acquisition result from this repository's own code alone.
- *Prince of Persia* (BLUS30214): keyed ISO acquisition complete. Independent Redump comparison
  of the resulting image is still an owner task, not yet performed. Boot/gameplay not yet
  confirmed.
- *Ridge Racer 7* (BCES00009): Preserve RAW complete (every sector read, readback-verified), then
  Create ISO from RAW complete from that preservation with no further disc read, matching key,
  readback-verified. Boot/gameplay not yet confirmed.

### Known limitations at this snapshot
See the README's "Known limitations" section. In short: there is no automatic fallback into
Preserve RAW yet when a direct ISO acquisition hits a persistently unreadable sector with no key
available; dual-layer (BD-50) PS3 discs are untested on hardware; firmware/CFW/HEN compatibility
beyond the one console this has run on is unverified; boot/gameplay is unconfirmed for every
title above except Hakuna Matata, whose boot used the separate prototype noted above.

---

Earlier development (disc diagnostics without acquisition, a separate standalone PS3 Recovery
proof of concept, and the staged integration into one unified application) predates this
changelog and is not itemized here.
