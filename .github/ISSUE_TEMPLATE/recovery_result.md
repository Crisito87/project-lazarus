---
name: Recovery result
about: Record a real-hardware recovery attempt (success or not) for a specific disc
title: "Recovery result: <game title / region, short>"
labels: hardware-result
---

**Do not paste:** a disc key, the image/dump itself, a console serial/IDPS/PSID, a raw log or
report file, or a screenshot of one. This template only asks for sizes, hashes, outcomes and
messages — never disc content. If you do quote a message verbatim, check it first for a key
file's path/filename or your own OS username in a path, and remove it.

## Disc
- Title, region (e.g. "Prince of Persia, US"):
- Title ID (e.g. BLUS30214):
- Why this disc was recovered (e.g. error 80010514 / did not boot / preventive):

## Console
- PS3 model (CECH-xxxx):
- CFW/HEN variant and version:
- Destination used (HDD / which USB):

## What was run
- [ ] Create a playable backup
- [ ] Preserve RAW
- [ ] Create ISO from RAW
- [ ] Verify Backup
- [ ] Inspect Disc Headers
- Build/commit used:

## Outcome Lazarus reported
- Result screen outcome (COMPLETE / PARTIAL / BLOCKED / CANCELLED) and its message, verbatim:
- Elapsed time shown:
- Output location and format (ISO parts in `PS3ISO`, or a JB folder in `GAMES`):

## What you independently confirmed (fill in only what you actually did)
- [ ] Integrity readback passed (Lazarus reports this itself — just confirm it did)
- [ ] The resulting backup **booted** on this console
- [ ] You **played** it, not just started it
- [ ] You compared the image against an independent reference (e.g. Redump) — result:

## Anything unexpected
