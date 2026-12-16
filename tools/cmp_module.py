"""Compare one rmac-assembled module (ELF) with the original build (RDB.TXT / RDB.DTA).

The module's section bases come from its global symbols (value in RDB.SYM minus offset in the
object); relocations are applied with RDB.SYM (externals, 8-char names) and those bases.

usage: python tools/cmp_module.py OBJ... [--show N] [--cart]
"""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dri_sym, elf32

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SYMF = os.path.join(ROOT, 'source', 'rebellion', 'Atari Jaguar Alien vs. Predator Source',
                    'MAIN', 'RDB.SYM')
EXT = os.path.join(ROOT, 'private', 'extract')
TEXT_BASE, DATA_BASE = 0x8000, 0x20300
MAINDIR = os.path.dirname(SYMF)
if '--cart' in sys.argv:          # compare with the retail cart (52 bytes differ from RDB.*)
    sys.argv.remove('--cart')
    orig = {'.text': (TEXT_BASE, open(os.path.join(EXT, 'rdb_text.bin'), 'rb').read()),
            '.data': (DATA_BASE, open(os.path.join(EXT, 'rdb_data.bin'), 'rb').read())}
else:                             # default: Rebellion's own build of these sources (9.9.1994)
    orig = {'.text': (TEXT_BASE, open(os.path.join(MAINDIR, 'RDB.TXT'), 'rb').read()),
            '.data': (DATA_BASE, open(os.path.join(MAINDIR, 'RDB.DTA'), 'rb').read())}
BIT = {'.text': 0x0200, '.data': 0x0400, '.bss': 0x0100}

rsym = {}
for v, t, n in dri_sym.load(SYMF):
    rsym.setdefault(n[:8], (v, t))


def bases(e):
    """section name -> base address (None if no global symbol tells it)."""
    out = {}
    for sec in ('.text', '.data', '.bss'):
        idx = e.by_name.get(sec)
        if idx is None:
            continue
        cand = {}
        for s in e.syms:
            if s['shndx'] == idx and s['bind'] == 1 and s['name'][:8] in rsym:
                v, t = rsym[s['name'][:8]]
                if t & BIT[sec]:
                    b = v - s['value']
                    cand[b] = cand.get(b, 0) + 1
        if not cand and sec in orig:
            # no global symbol: solve base from absolute relocations to this section
            # (original value at the site = base + addend)
            ob, od = orig[sec]
            for tsec in ('.text', '.data'):
                tb = out.get(tsec)
                if tb is None or tsec not in orig:
                    continue
                tob, tod = orig[tsec]
                for off, typ, sym, add in e.relocs(tsec):
                    if typ == 1 and sym['shndx'] == idx and sym['type'] == 3:
                        p = tb - tob + off
                        if 0 <= p <= len(tod) - 4:
                            b = struct.unpack('>I', tod[p:p + 4])[0] - (add or 0)
                            cand[b] = cand.get(b, 0) + 1
            if cand:
                best = max(cand, key=cand.get)
                cand = {best: cand[best]}
        if not cand and sec == '.bss':
            ob = 0
            for off, typ, sym, add in e.relocs('.text'):
                if typ == 1 and sym['shndx'] == idx and sym['type'] == 3 and out.get('.text'):
                    p = out['.text'] - TEXT_BASE + off
                    b = struct.unpack('>I', orig['.text'][1][p:p + 4])[0] - (add or 0)
                    cand[b] = cand.get(b, 0) + 1
            if cand:
                best = max(cand, key=cand.get)
                cand = {best: cand[best]}
        out[sec] = max(cand, key=cand.get) if cand else None
        if len(cand) > 1:
            print(f'  {sec}: conflicting bases {", ".join(f"${b:X}x{n}" for b, n in cand.items())}')
    return out


DERIVED = {}    # unresolved symbol -> {value: count}, read from the original at its use sites


def relocated(e, sec, base, bs):
    data, size = e.section(sec)
    b = bytearray(data)
    unres = set()
    ob, od = orig.get(sec, (0, b''))
    for off, typ, sym, add in e.relocs(sec):
        if sym['type'] == 3 or (sym['name'] == '' and sym['shndx']):   # section symbol
            sname = e.sh[sym['shndx']]['name']
            tgt = (bs.get(sname) or 0) + (add or 0)
        elif sym['shndx'] not in (0, 0xFFF1) and sym['shndx'] < len(e.sh):
            sname = e.sh[sym['shndx']]['name']
            tgt = (bs.get(sname) or 0) + sym['value'] + (add or 0)
        elif sym['shndx'] == 0xFFF1:
            tgt = sym['value'] + (add or 0)
        else:
            r = rsym.get(sym['name'][:8])
            if r is None:
                unres.add(sym['name'])
                p = base - ob + off
                if typ in (1, 2) and 0 <= p < len(od) - 4:
                    v = (struct.unpack('>I', od[p:p + 4])[0] if typ == 1 else
                         struct.unpack('>H', od[p:p + 2])[0]) - (add or 0)
                    d = DERIVED.setdefault(sym['name'], {})
                    d[(v, typ)] = d.get((v, typ), 0) + 1
                continue
            # rmac 2.7.3 -fe bug: for PC16 references to externals the addend field holds the
            # neighbouring opcode word (bsr.w ext: $6100, ...) instead of 0 - ignore it
            tgt = r[0] + (0 if typ == 5 else (add or 0))
        if typ == 1:
            b[off:off + 4] = struct.pack('>I', tgt & 0xFFFFFFFF)
        elif typ == 2:
            b[off:off + 2] = struct.pack('>H', tgt & 0xFFFF)
        elif typ == 4:
            b[off:off + 4] = struct.pack('>I', (tgt - (base + off)) & 0xFFFFFFFF)
        elif typ == 5:
            b[off:off + 2] = struct.pack('>H', (tgt - (base + off)) & 0xFFFF)
        else:
            print(f'  reloc type {typ} at +{off:X} not handled')
    return bytes(b), unres


FORCE = {}


def compare(path, show=10):
    e = elf32.Elf(path)
    bs = bases(e)
    bs.update(FORCE)
    print(os.path.basename(path), ' '.join(f'{k}=${v:X}' if v is not None else f'{k}=?'
                                           for k, v in bs.items()),
          ' '.join(f'{k}:{e.section(k)[1]}B' for k in bs))
    total = 0
    for sec in ('.text', '.data'):
        if sec not in bs or bs[sec] is None:
            continue
        mine, unres = relocated(e, sec, bs[sec], bs)
        ob, od = orig[sec]
        theirs = od[bs[sec] - ob:bs[sec] - ob + len(mine)]
        # Madmac writes byte immediates sign-extended (and.b #~7 -> $FFF8), rmac with a zero high
        # byte ($00F8); same instruction on the 68000 - counted apart
        eq = [i for i in range(0, len(mine) - 1, 2) if mine[i] == 0 and theirs[i] == 0xFF
              and mine[i + 1] == theirs[i + 1] and mine[i + 1] & 0x80]
        theirs = bytearray(theirs)
        for i in eq:
            theirs[i] = 0
        theirs = bytes(theirs)
        if eq:
            print(f'  {sec}: {len(eq)} byte immediates sign-extended by Madmac (equivalent)')
        nd = sum(1 for x, y in zip(mine, theirs) if x != y)
        total += nd
        print(f'  {sec}: {len(mine)} B, {nd} differing bytes'
              + (f', unresolved: {" ".join(sorted(unres))}' if unres else ''))
        i, shown = 0, 0
        while i < len(mine) and shown < show:
            if mine[i] != theirs[i]:
                j = i
                while j < len(mine) and (mine[j] != theirs[j] or j - i < 4 and j + 1 < len(mine)
                                         and mine[j + 1] != theirs[j + 1]):
                    j += 1
                j = max(j, i + 1)
                print(f'    ${bs[sec] + i:06X} (+{i:X}): mine {mine[i:j][:12].hex()} orig {theirs[i:j][:12].hex()}')
                shown += 1
                i = j
            else:
                i += 1
    return total


if __name__ == '__main__':
    show = 10
    args = sys.argv[1:]
    while '--base' in args:          # --base .text=C788
        k = args.index('--base'); sec, v = args[k + 1].split('='); FORCE[sec] = int(v, 16)
        del args[k:k + 2]
    if '--show' in args:
        k = args.index('--show'); show = int(args[k + 1]); del args[k:k + 2]
    derive = '--derive' in args
    if derive:
        args.remove('--derive')
    for p in args:
        compare(p, show)
    if derive:      # values of unresolved symbols as the original has them (check by hand!)
        for n in sorted(DERIVED):
            d = DERIVED[n]
            print(f'  {n:16} ' + ', '.join(f'${v & 0xFFFFFFFF:X}{"(w)" if t == 2 else ""} x{c}'
                                         for (v, t), c in sorted(d.items())))
