#!/usr/bin/env python3
"""Syscall inventory for a Lazarus PPU ELF, from `ppu-objdump -d` text on stdin.

Matches each `sc` to the nearest preceding `li r11,N` within a small window, attributing it to the
enclosing function symbol. Flags the forbidden syscalls 603 (storage write) and 864 (disc auth).
Offline, read-only: parses the disassembly text piped in; touches nothing else.

Usage: ppu-objdump -d lazarus.elf | python3 lz_syscall_inventory.py
Exit: 0 clean, 1 if a forbidden syscall is present.
"""
import re
import sys

FUNC = re.compile(r"^[0-9a-f]+ <([^>]+)>:")
LI11 = re.compile(r"\bli\s+r11,(\d+)\b")
SC = re.compile(r"\bsc\b")
WINDOW = 12


def main():
    cur = "?"
    recent = []  # (num, idx)
    idx = 0
    sites = {}   # num -> set(func)
    for line in sys.stdin:
        m = FUNC.match(line)
        if m:
            cur = m.group(1)
            recent = []
            continue
        idx += 1
        li = LI11.search(line)
        if li:
            recent.append((int(li.group(1)), idx))
        if SC.search(line):
            num = None
            for n, i in reversed(recent):
                if idx - i <= WINDOW:
                    num = n
                    break
            if num is not None:
                sites.setdefault(num, set()).add(cur)
            else:
                sites.setdefault(-1, set()).add(cur + " (unresolved)")
    allnums = sorted(n for n in sites if n >= 0)
    print("all syscall numbers:", allnums)
    for n in allnums:
        print(f"  sc {n}: {sorted(sites[n])}")
    forbidden = [n for n in (603, 864) if n in sites]
    print(f"603 present: {603 in sites} | 864 present: {864 in sites}")
    if -1 in sites:
        print("unresolved sc sites:", sorted(sites[-1]))
    if forbidden:
        print("FORBIDDEN SYSCALL PRESENT:", forbidden)
        return 1
    print("CLEAN: no forbidden syscalls (603/864)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
