"""Values of symbols used as bytes (dc.b x, cmp.b #x) that no file in the package defines.

rmac cannot leave an external in a byte field ("external byte reference"), so the uses cannot
be found from relocations. The module is assembled twice: all such names = 0, then each name
its own number 1..N. The bytes that differ are the uses; the original build (RDB.TXT / .DTA)
gives the value at each use. Every value must be the same at all uses of the name.

usage: python tools/derive_bytes.py MODULE [--base .text=HEX]   (e.g. MAZE/DOORS.S)
"""
import os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import asm_tree, elf32
sys.argv, args = sys.argv[:1], sys.argv[1:]
import cmp_module

mod = args[0]
force = {}
if '--base' in args:
    k = args.index('--base'); s, v = args[k + 1].split('='); force[s] = int(v, 16)

missing = set()
for l in open(os.path.join(asm_tree.ROOT, 'private', 'build', 'missing_defs.txt')):
    m = re.match(r'(\S+)\s', l)
    if m and not l.startswith('#'):
        missing.add(m.group(1))

asm_tree.make_tree()
ok, lines = asm_tree._assemble(mod, False, [])
mdir = os.path.dirname(os.path.join(asm_tree.TREE, mod))
srcs = {}
names = set()
for l in lines:
    m = re.match(r'(\S+) (\d+): Error: external byte reference', l)
    if m:
        f = os.path.normpath(os.path.join(mdir, m.group(1).replace('\\', '/')))
        if f not in srcs:
            srcs[f] = open(f, encoding='latin-1').read().splitlines()
        t = srcs[f][int(m.group(2)) - 1].split(';')[0]
        k = t.lower().find('dc.b')
        t = t[k + 4:] if k >= 0 else ' '.join(re.findall(r'#([^,]*)', t))
        for w in re.findall(r'[A-Za-z_][\w]*', t):
            names.add(w)
names = sorted(names)
# drop names that an include does define (find_missing_defs misses some forms)
while True:
    ok, lines = asm_tree._assemble(mod, False, [f'-d{n}=0' for n in names])
    drop = {m.group(1) for l in lines for m in [re.search(r"multiple equate to '(\w+)'", l)] if m}
    if not drop & set(names):
        break
    names = [n for n in names if n not in drop]
if len(names) > 254:
    sys.exit(f'{len(names)} names, more than one batch')
print(f'{len(names)} names')
out = asm_tree._out(mod, False)


def build(vals):
    ok, lines = asm_tree._assemble(mod, False, [f'-d{n}={v}' for n, v in vals.items()])
    if not ok:
        print('\n'.join(lines[:10]))
        sys.exit('assembly failed')
    e = elf32.Elf(out)
    return e, {s: e.section(s)[0] for s in ('.text', '.data')}


eA, a = build({n: 0 for n in names})
eB, b = build({n: i + 1 for i, n in enumerate(names)})
bs = cmp_module.bases(eB)
bs.update(force)
res = {}
for sec in ('.text', '.data'):
    if bs.get(sec) is None:
        continue
    ob, od = cmp_module.orig[sec]
    for i, (x, y) in enumerate(zip(a[sec], b[sec])):
        if x != y:
            res.setdefault(names[y - 1], []).append(od[bs[sec] - ob + i])
for n in names:
    v = res.get(n)
    if not v:
        print(f'{n:16} not found'); continue
    vs = sorted(set(v))
    print(f'{n:16} ' + ('$%02X' % vs[0] if len(vs) == 1 else 'CONFLICT ' + ' '.join('$%02X' % x for x in vs))
          + f'  x{len(v)}')
