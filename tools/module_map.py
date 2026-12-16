"""Which source file defines each code symbol of RDB.SYM -> map of .text with source / without.

usage: python tools/module_map.py > docs/module_map.txt
A symbol counts as 'in source' when some .S/.GAS file of Rebellion's tree defines a global label
(label: or label:: or equ) whose first 8 characters equal the (DRI-truncated) symbol name.
"""
import os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dri_sym

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'source', 'rebellion', 'Atari Jaguar Alien vs. Predator Source')
SKIP = ('SAFE', 'OLD')                      # old copies
defs = {}
lab = re.compile(r'^([A-Za-z_][\w]*)(?:::?|\s+equ\b|\s*=)', re.M | re.I)
for dp, dn, fn in os.walk(SRC):
    if any(s in dp.upper().split(os.sep) for s in SKIP):
        continue
    for f in fn:
        if f.upper().endswith(('.S', '.GAS')):
            rel = os.path.relpath(os.path.join(dp, f), SRC).replace('\\', '/')
            txt = open(os.path.join(dp, f), 'rb').read().decode('latin-1')
            for m in lab.finditer(txt):
                defs.setdefault(m.group(1)[:8], rel)

SECT = {'text': (0x0200, 0x8000, 0x20300), 'data': (0x0400, 0x20300, 0x2EE58),
        'bss': (0x0100, 0x2EE58, 0x4C008)}
allsyms = dri_sym.load(os.path.join(SRC, 'MAIN', 'RDB.SYM'))
for sect, (bit, lo, hi) in SECT.items():
    syms = sorted((v, n) for v, t, n in allsyms if t & bit and not t & 0x4000 and lo <= v < hi)
    runs = []
    for v, n in syms:
        f = defs.get(n)
        if not runs or runs[-1][1] != f:
            runs.append([v, f, []])
        runs[-1][2].append(n)
    runs.append([hi, 'END', []])
    tot = {True: 0, False: 0}
    print(f'== .{sect} ${lo:05X}-${hi:05X}')
    for (s0, f, ns), (e, _, _) in zip(runs, runs[1:]):
        tot[f is not None] += e - s0
        print(f'${s0:05X}-${e:05X} {e - s0:6d} B  {f or "-- NO SOURCE --":28} {" ".join(ns[:10])}{" ..." if len(ns) > 10 else ""}')
    print(f'with source: {tot[True]} B, without: {tot[False]} B of {hi - lo} B\n')
