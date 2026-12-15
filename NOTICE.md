# NOTICE — third-party components

Copyright (C) 2026 Project Lazarus (Crisito87)

This program is free software: you can redistribute it and/or modify it under the terms of the GNU
General Public License as published by the Free Software Foundation, either version 3 of the
License, or (at your option) any later version. It is distributed in the hope that it will be
useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

Project Lazarus's own source code (everything under `src/unified/`, `src/app/ui.c`, `src/core/`,
`src/advanced/`, `src/recovery/`) is written from scratch against documented PS3 interfaces. No
code is copied into this repository from any third-party project. The license for Lazarus's own
code is the owner's choice, recorded in `LICENSE`; see the review below.

## What is linked or bundled, and under what license

| Component | License | How it is used | Obligation met by |
|---|---|---|---|
| [PSL1GHT](https://github.com/ps3dev/PSL1GHT) (commit `48476fcde9e1baee0ac67382e7e172b5976f8934`) | MIT | SDK/toolchain Lazarus is built against and links its runtime libraries against | `src/pkg/files/USRDIR/LICENSES/PSL1GHT.txt`, bundled in the installed package |
| [ps3toolchain](https://github.com/ps3dev/ps3toolchain) (commit `de85d7d5d11dc0a99d823ece3d440eea46c34d0f`) | BSD-2-Clause | Build-time cross-compiler only; produces no linked runtime code of its own | Not redistributed; a build-time tool only |
| Terminus Font glyphs, © 2010 Dimitar Toshkov Zhekov | SIL OFL 1.1 | `tools/gen_font.py` extracts glyph bitmaps from the `.psf.gz` console font (as shipped by Debian/Ubuntu's `console-setup`) into `src/app/font/lz_font.h`, compiled into the app as its on-screen bitmap font. This is a Modified Version under the OFL; it does not use the Reserved Font Name. | `src/app/font/OFL.txt`, also bundled in the installed package at `src/pkg/files/USRDIR/LICENSES/OFL.txt` |
| Lato | SIL OFL | `tools/make_icon.py` uses a system-installed Lato font only to **rasterize** text into pixels for the app's icon/cover image (`src/pkg/ICON0_LAZARUS.PNG`). The font file itself is not bundled, embedded, or redistributed — only the resulting raster image is. | No OFL obligation is triggered: nothing of the font is distributed, only an image it helped render |

## Reference-only sources (nothing copied, nothing bundled)

These were read for interface/behavior facts during development — e.g. confirming a disc layout
convention, or comparing a reported syscall. None of their code is in this repository:

- `13xforever/ps3-disc-dumper` (MIT) — PC-side dump/verification tool, read for format reference.
- `aldostools/Mamba`, `PS3Xploit/PS3HEN`, `aldostools/webMAN-MOD` (all GPL-3.0) — read for
  documented disc-handling interfaces only. **No code from any of these is copied.** Copying code
  from a GPL-3.0 project into this repository would require relicensing under GPL-3.0; Lazarus
  does not do this, by design.
- `FlexBy420/pyird` (MIT) — read as a reference IRD validator.
- Projects read but explicitly **not used as a mechanism** in this repository: `Zarh/ManaGunZ` and
  `RobbedColek/ManaGunZ` (no license file — all rights reserved by default), `bjornwiberg/psx-ripper`
  (GPL-3.0, and in any case requires an LV1 patch this project's boundaries forbid).

## What is never in this repository

- No cryptographic disc keys, key catalogs, or key-derivation constants, in source, tests, issues,
  or commit messages.
- No copyrighted game data (no disc images, no extracted game files) in source or test fixtures.
  Test fixtures build small synthetic discs (`tests/lzfixture.py`) with no real game content.
- No console identifiers (serial, IDPS, PSID) in source, tests, or reports Lazarus generates.

## Licensing this repository's own code

**GNU General Public License v3.0 or later**, chosen by the owner — see `LICENSE`. Every
dependency in the table above is permissive (MIT, BSD-2-Clause,
SIL OFL) and GPL-3.0-compatible, so this choice places no restriction on anything Lazarus links
against — none of PSL1GHT, ps3toolchain, Terminus Font, or Lato require or forbid any particular
license for code that merely links against or is rendered by them.
