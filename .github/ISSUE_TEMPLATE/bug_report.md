---
name: Bug report
about: Something in Lazarus itself (build, menu, a run) did not behave as documented
title: ""
labels: bug
---

**Do not paste:** a disc key, a dump/image/file from a game disc, a console serial/IDPS/PSID, or
any part of `LAZARUS/KEYS`. Describe what happened in words; a `LAZARUS_*.txt` run report with
hashes/sizes only (no file content) is fine to attach, but check it first — the report's
`key_file=` line is a path, not a key, but it can still contain your key file's own filename and,
if the key lives on HDD/USB under a personal folder name, part of that path too. Redact anything
there you wouldn't want public.

## Where
- [ ] Host regression suite (`make -f Makefile.lazarus.host ...`)
- [ ] PS3 cross-build (`make -f Makefile.lazarus pkg`)
- [ ] Running on a real PS3

## What happened
A plain description of the behavior, and what you expected instead.

## Commit / build
- Commit or tag: 
- If a PS3 build: PKG/ELF SHA-256 if you have it (`sha256sum` on the build output)

## Host suite output, if relevant
Paste the failing test name and its assertion message (not the whole log) — e.g. the line starting
`AssertionError: (...)` or the scenario line right before a traceback.

## PS3 run, if relevant
- Console/firmware: CFW or HEN variant, PS3 model (CECH-xxxx) — no serial, no IDPS/PSID
- Menu path taken (e.g. "Create a playable backup" → confirmation prompt → X)
- What the result screen said (outcome + message), or how it froze/crashed
- Was the disc affected still in the drive / destination still attached when it happened?

## Anything else
