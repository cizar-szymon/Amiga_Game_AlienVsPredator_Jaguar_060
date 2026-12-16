"""dis2asm - turn the AvP 68000 code without Rebellion source into assembler source (Motorola syntax, rmac/vasm).

Every instruction is written as text when rmac encodes it to the same bytes, else as dc.w/dc.l words
(still with symbols for program addresses), so the result is byte-identical with the build by construction.
Program addresses ($8000-$4C008: .text/.data/.bss) are written as symbols (label or label+offset), so the
code can later be linked at any address; hardware registers get their names from RDB.SYM.

usage: python tools/dis2asm.py OUTDIR        -> OUTDIR/<block>.s, OUTDIR/rdbsyms.inc, report on stdout
Check: every block is assembled by rmac (-fr, .org) and compared with private/extract/rdb_text.bin / rdb_data.bin.
"""
import os, re, struct, subprocess, sys
import capstone
from capstone import m68k as M
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dri_sym

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXT = os.path.join(ROOT, 'private', 'extract')
SYM = os.path.join(ROOT, 'source', 'rebellion', 'Atari Jaguar Alien vs. Predator Source', 'MAIN', 'RDB.SYM')
RMAC = r'C:\amiga-dev\rmac\bin\rmac.exe'
TEXT_BASE, DATA_BASE, BSS_END = 0x8000, 0x20300, 0x4C008

# blocks without source; inside code blocks, ranges that are not 68000 code (DSP program, GPU program)
CODE_BLOCKS = [('hw_sound_files', 0x8C28, 0xC148), ('menus', 0x1BBF0, 0x20198)]
NOT_68K = [(0x9E98, 0xBC18, 'DSP program (tables.dsp: TABLES_S, SYN_COPY)'),
           (0x1BBF0, 0x1BE00, 'GPU program (lzw, rgb2cry)')]
DATA_BLOCKS = [('data_keys_lists_sfx', 0x20368, 0x23E10), ('data_lists_jpeg', 0x2B828, 0x2EE58)]
NO_PTRS = [(0x2CA38, 0x2EE58)]      # GPU programs JAGPEG16/24, DQ tables, CHRSET: no pointers

text = open(os.path.join(EXT, 'rdb_text.bin'), 'rb').read()
data = open(os.path.join(EXT, 'rdb_data.bin'), 'rb').read()
syms = dri_sym.load(SYM)

RESERVED = {'tc', 'sr', 'ccr', 'usp', 'sp', 'pc', 'sfc', 'dfc', 'vbr', 'cacr', 'caar', 'msp', 'isp', 'mmusr',
            'urp', 'srp', 'tt0', 'tt1', 'itt0', 'itt1', 'dtt0', 'dtt1', 'crp', 'psr', 'pcsr', 'equ', 'set', 'reg'}

# one name per address; names made unique (RDB.SYM keeps 8 characters)
sym_at, sym_val, used = {}, {}, {}
for v, t, n in sorted(syms, key=lambda s: (s[0], s[2])):
    base = re.sub(r'[^A-Za-z0-9_]', '_', n)
    if base.lower() in RESERVED or base[0].isdigit():
        base = 'S_' + base
    nm = base
    k = 2
    while nm in used and used[nm] != v:
        nm = f'{base}_{k}'; k += 1
    used[nm] = v
    if v not in sym_at:
        sym_at[v] = nm
    sym_val[nm] = v
prog_labels = sorted(a for a in sym_at if TEXT_BASE <= a < BSS_END)


def mem(a, n):
    if TEXT_BASE <= a < TEXT_BASE + len(text): return text[a - TEXT_BASE:a - TEXT_BASE + n]
    if DATA_BASE <= a < DATA_BASE + len(data): return data[a - DATA_BASE:a - DATA_BASE + n]
    raise ValueError(hex(a))


def in_prog(v): return TEXT_BASE <= v < BSS_END


def sym_expr(v, local):
    """program address -> label or label+offset"""
    if v in local: return local[v]
    if v in sym_at: return sym_at[v]
    lo, hi = 0, len(prog_labels)
    while lo < hi:
        m = (lo + hi) // 2
        if prog_labels[m] <= v: lo = m + 1
        else: hi = m
    b = prog_labels[lo - 1]
    return f'{sym_at[b]}+{v - b}'


def hexv(v): return f'${v:X}'


md = capstone.Cs(capstone.CS_ARCH_M68K, capstone.CS_MODE_M68K_000 | capstone.CS_MODE_BIG_ENDIAN)
md.detail = True


class Ins:
    def __init__(self, addr, size, text_form, words, absrefs):
        self.addr, self.size, self.text, self.words, self.absrefs = addr, size, text_form, words, absrefs
        self.raw = False


def decode_range(lo, hi):
    """linear sweep from every label; returns list of Ins or ('data', addr, bytes)"""
    out, pc = [], lo
    stops = sorted(set([a for a in sym_at if lo < a < hi] + [hi]))
    while pc < hi:
        nxt = next(a for a in stops if a > pc)
        got = False
        for ins in md.disasm(mem(pc, nxt - pc + 10), pc):
            if ins.address + ins.size > nxt:      # capstone may read past the buffer
                break
            got = True
            out.append(ins)
            pc = ins.address + ins.size
            if pc >= nxt: break
        if pc < nxt:
            out.append(('data', pc, mem(pc, 2)))
            pc += 2
    return out


BLK = (0, 0)
BRANCHES = {}
DATA_PTRS, DATA_SUSPECT = [], []
SIZE_SUFFIX = {1: '.b', 2: '.w', 4: '.l'}


def render(ins, local, targets):
    """text form of an instruction + list of absolute program references (value, byte offset in instruction)"""
    mn = ins.mnemonic
    ops = ins.op_str
    absrefs = []
    raw = ins.bytes
    # branches: target label
    if ins.group(capstone.CS_GRP_JUMP) or mn.startswith(('bsr', 'dbra', 'db')) or mn.startswith('b') and len(ins.operands) and ins.operands[-1].type == M.M68K_OP_BR_DISP:
        pass
    new_ops = []
    for op in ins.operands:
        if op.type == M.M68K_OP_BR_DISP:
            tgt = ins.address + 2 + op.br_disp.disp
            targets.add(tgt)
            new_ops.append(('br', tgt))
        elif op.type == M.M68K_OP_IMM:
            new_ops.append(('imm', op.imm & 0xFFFFFFFF))
        elif op.type == M.M68K_OP_MEM and op.address_mode in (M.M68K_AM_ABSOLUTE_DATA_LONG, M.M68K_AM_ABSOLUTE_DATA_SHORT):
            new_ops.append(('abs', op.imm & 0xFFFFFFFF if op.imm else op.mem.disp & 0xFFFFFFFF))
        else:
            new_ops.append(('other', None))
    # textual operand rewrite on capstone's string
    parts = split_ops(ops)
    if len(parts) != len(new_ops):
        return None, absrefs
    res = []
    for p, (kind, v) in zip(parts, new_ops):
        if kind == 'br':
            if BLK[0] <= v < BLK[1]:
                res.append(local.get(v) or f'L_{v:X}')
            else:
                res.append(sym_expr(v, local))
        elif kind == 'abs':
            m = re.match(r'^\$([0-9a-fA-F]+)\.([wl])$', p.strip())
            if not m:
                return None, absrefs
            val = int(m.group(1), 16)
            if in_prog(val):
                res.append(f'{sym_expr(val, local)}.{m.group(2)}')
                absrefs.append(val)
            elif val in sym_at and val >= 0xF00000:
                res.append(f'{sym_at[val]}.{m.group(2)}')
            else:
                res.append(f'${val:X}.{m.group(2)}')
        elif kind == 'imm':
            m = re.match(r'^#\$?(-?[0-9a-fA-F]+)$', p.strip())
            if not m:
                return None, absrefs
            val = v
            if mn.endswith('.b') and 0x80 <= val <= 0xFF and len(raw) >= 4 and raw[2] == 0xFF and mn.split('.')[0] not in ('moveq',):      # Madmac wrote byte immediates sign-extended
                res.append(f'#-{0x100 - (val & 0xFF)}'); continue
            if in_prog(val) and val in sym_at and len(raw) >= 6:
                res.append('#' + sym_at[val]); absrefs.append(val)
            else:
                res.append(f'#${val:X}' if val > 9 else f'#{val}')
        else:
            q = p.strip()
            # absolute/pc-relative inside other forms: (d16,pc) -> label
            m = re.match(r'^\$([0-9a-fA-F]+)\(pc\)$', q)
            if m:
                tgt = int(m.group(1), 16)
                if BLK[0] <= tgt < BLK[1]:
                    targets.add(tgt)
                    q = f'{local.get(tgt) or ("L_%X" % tgt)}(pc)'
                else:
                    q = f'{sym_expr(tgt, local)}(pc)'
            res.append(q)
    mn2 = mn
    # rmac: bit ops on Dn have no size; capstone writes .b/.l
    if mn2.split('.')[0] in ('btst', 'bset', 'bclr', 'bchg') and len(parts) == 2 and re.match(r'^d[0-7]$', parts[1].strip()):
        mn2 = mn2.split('.')[0]
    return f'{mn2}\t{", ".join(res)}' if res else mn2, absrefs


def split_ops(s):
    out, depth, cur = [], 0, ''
    for ch in s:
        if ch == '(':
            depth += 1
        elif ch == ')':
            depth -= 1
        if ch == ',' and depth == 0:
            out.append(cur); cur = ''
        else:
            cur += ch
    if cur.strip():
        out.append(cur)
    return [p.strip() for p in out]


def raw_form(addr, b, absrefs, local):
    """dc.w words, absolute program longs as dc.l symbol"""
    out, i = [], 0
    want = {struct.pack('>I', v): v for v in absrefs}
    while i < len(b):
        if i >= 2 and i + 4 <= len(b) and b[i:i + 4] in want:
            out.append(f'dc.l\t{sym_expr(want[b[i:i + 4]], local)}'); i += 4
        else:
            out.append(f'dc.w\t${b[i] << 8 | b[i + 1]:04X}'); i += 2
    return out


def build_block(name, lo, hi, outdir, raw_addrs):
    global BLK
    BLK = (lo, hi)
    items = []
    targets = set()
    local = {}
    for a in sym_at:
        if lo <= a < hi:
            local[a] = sym_at[a]
    regions = [(lo, hi)]
    for s, e, why in NOT_68K:
        if lo <= s < hi:
            pass
    pc = lo
    segs = []
    cuts = sorted([(s, e, why) for s, e, why in NOT_68K if lo <= s < hi])
    for s, e, why in cuts:
        if pc < s: segs.append(('code', pc, s))
        segs.append(('data', s, e, why)); pc = e
    if pc < hi: segs.append(('code', pc, hi))
    lines = []           # (addr or None, text)
    for sg in segs:
        if sg[0] == 'data':
            _, s, e, why = sg
            lines.append((None, f'; {why}'))
            lines += data_lines(s, e, local, ptrs=False)
            continue
        _, s, e = sg
        for it in decode_range(s, e):
            if isinstance(it, tuple):
                lines.append((it[1], f'dc.w\t${it[2][0] << 8 | it[2][1]:04X}', 2, b''))
                continue
            tset = set()
            txt, absrefs = render(it, local, tset)
            if tset and it.address not in raw_addrs:
                BRANCHES[it.address] = tset
            targets |= tset if it.address not in raw_addrs else set()
            if txt is None or it.address in raw_addrs:
                if txt is None:
                    absrefs = [v for v in (getattr(o, 'imm', 0) for o in it.operands) if in_prog(v & 0xFFFFFFFF)]
                for k, r in enumerate(raw_form(it.address, bytes(it.bytes), absrefs, local)):
                    lines.append((it.address if k == 0 else None, r, it.size if k == 0 else 0, bytes(it.bytes) if k == 0 else b''))
                continue
            lines.append((it.address, txt, it.size, bytes(it.bytes)))
    # labels for local branch targets; a target inside an instruction (data read as code) -> that branch as words
    starts = {l[0] for l in lines if l[0] is not None}
    bad = {a for a, ts in BRANCHES.items() if lo <= a < hi and any(lo <= t < hi and t not in starts for t in ts)}
    for t in targets:
        if lo <= t < hi and t not in local and t in starts:
            local[t] = f'L_{t:X}'
    return lines, local, bad


def data_lines(s, e, local, ptrs=True):
    out = []
    a = s
    while a < e:
        if a in local and a != s:
            out.append((a, None))
        if ptrs and a % 2 == 0 and a + 4 <= e and not any(s0 <= a < e0 for s0, e0 in NO_PTRS):
            v = struct.unpack('>I', mem(a, 4))[0]
            if in_prog(v) and v in sym_at:
                out.append((a, f'dc.l\t{sym_at[v]}', 4, b'')); a += 4; DATA_PTRS.append((a - 4, v)); continue
            if in_prog(v):
                DATA_SUSPECT.append((a, v))
        n = min(16, e - a)
        nl = [x for x in local if a < x < a + n]
        if nl: n = min(nl) - a
        b = mem(a, n)
        out.append((a, 'dc.b\t' + ','.join(f'${x:02X}' for x in b), n, b''))
        a += n
    return out


def write_block(name, lo, hi, lines, local, path):
    f = open(path, 'w', newline='\n')
    f.write(f'; {name}: ${lo:X}-${hi:X} - generated by tools/dis2asm.py from the AvP build (no Rebellion source)\n')
    f.write(f'\tinclude\t"syms_{name}.inc"\n\n')
    emitted = set()
    for ln in lines:
        a = ln[0]
        if a is not None and a in local and a not in emitted:
            f.write(f'{local[a]}:\n'); emitted.add(a)
        if ln[1] is None:
            continue
        f.write(f'\t{ln[1]}\n')
    f.close()
    return emitted


def write_syms(path, exclude):
    f = open(path, 'w', newline='\n')
    f.write('; symbols of the AvP build (RDB.SYM), as equates - generated by tools/dis2asm.py\n')
    for nm, v in sorted(sym_val.items(), key=lambda x: x[1]):
        if nm in exclude: continue
        f.write(f'{nm}\tequ\t${v:X}\n')
    f.close()


def assemble(src, org, outbin, check_labels=()):
    tmp = src + '.tmp.s'
    body = open(src).read()
    # label table at the end: the assembled address of every label (to find where sizes went wrong)
    tail = ''.join(f'\tdc.l\t{n}\n' for n in check_labels)
    open(tmp, 'w', newline='\n').write(f'\t.68000\n\torg\t${org:X}\n' + body + tail)
    r = subprocess.run([RMAC, '-fr', '~oall', '-l*' + outbin + '.lst', '-i' + os.path.dirname(src), '-o', outbin, tmp],
                       capture_output=True, text=True)
    return r


def main():
    outdir = sys.argv[1]
    os.makedirs(outdir, exist_ok=True)
    for name, lo, hi in CODE_BLOCKS:
        raw = set()
        for rnd in range(400):
            BRANCHES.clear()
            lines, local, badbr = build_block(name, lo, hi, outdir, raw)
            if badbr - raw:
                print(f'{name}: round {rnd}: {len(badbr - raw)} branches into the middle of an instruction -> words')
                raw |= badbr
                continue
            path = os.path.join(outdir, f'{name}.s')
            names = set(local.values())
            write_block(name, lo, hi, lines, local, path)
            write_syms(os.path.join(outdir, f'syms_{name}.inc'), names)
            outbin = os.path.join(outdir, name + '.bin')
            lab_list = sorted((a, n) for a, n in local.items() if lo <= a < hi)
            r = assemble(path, lo, outbin, [n for a, n in lab_list])
            if r.returncode != 0 or not os.path.exists(outbin):
                errs = re.findall(r'\.tmp\.s (\d+): Error', r.stdout + r.stderr)
                if not errs:
                    print(r.stdout[-2000:], r.stderr[-2000:]); return 1
                # map error line -> instruction address
                src_lines = open(path + '.tmp.s').read().split('\n')
                addr_of = line_addrs(path + '.tmp.s', lines, local)
                bad = {addr_of.get(int(e)) for e in errs} - {None}
                print(f'{name}: round {rnd}: {len(errs)} assembler errors -> {len(bad)} instructions as words')
                if not bad:
                    print((r.stdout + r.stderr)[:3000]); return 1
                raw |= bad
                continue
            full = open(outbin, 'rb').read()
            want = mem(lo, hi - lo)
            nl = len(lab_list)
            got = full[:len(full) - 4 * nl]
            labaddr = [struct.unpack('>I', full[len(got) + 4 * i:len(got) + 4 * i + 4])[0] for i in range(nl)]
            shifted = next((i for i in range(nl) if labaddr[i] != lab_list[i][0]), None)
            if shifted is not None:
                # some instruction between the previous label and this one has a different size: all of them as words
                a0 = lab_list[shifted - 1][0] if shifted else lo
                a1 = lab_list[shifted][0]
                bad = {l[0] for l in lines if l[0] is not None and a0 <= l[0] < a1 and len(l) >= 4 and l[3]} - raw
                print(f'{name}: round {rnd}: label {lab_list[shifted][1]} at ${labaddr[shifted]:X} instead of ${a1:X}: '
                      f'{len(bad)} instructions ${a0:X}-${a1:X} as words')
                if not bad:
                    print('  nothing left to convert'); return 1
                raw |= bad
                continue
            if got == want:
                print(f'{name}: ${lo:X}-${hi:X} {hi - lo} B identical, {len(raw)} instructions as words, '
                      f'{sum(1 for l in lines if l[0] is not None and l[1] and not l[1].startswith("dc"))} as text')
                break
            # find instructions whose bytes differ
            bad = set()
            for l in lines:             # the first instruction that differs (later ones may only be shifted)
                a = l[0]
                if a is None or len(l) < 4 or not l[3]: continue
                o = a - lo
                if got[o:o + l[2]] != l[3]:
                    if a not in raw:
                        bad.add(a); print(f'  ${a:X}: {l[1]}  want {l[3].hex()} got {got[o:o + l[2]].hex()}')
                    break
            if not bad:
                o = next((i for i in range(min(len(got), len(want))) if got[i] != want[i]), None)
                print(f'first difference at {o if o is None else hex(lo + o)}, size {len(got)} vs {len(want)}'); return 1
            raw |= bad
        else:
            print(f'{name}: not converged'); return 1
    for name, lo, hi in DATA_BLOCKS:
        local = {a: n for a, n in sym_at.items() if lo <= a < hi}
        DATA_PTRS.clear(); DATA_SUSPECT.clear()
        lines = data_lines(lo, hi, local, ptrs=True)
        path = os.path.join(outdir, f'{name}.s')
        write_block(name, lo, hi, lines, local, path)
        write_syms(os.path.join(outdir, f'syms_{name}.inc'), set(local.values()))
        outbin = os.path.join(outdir, name + '.bin')
        r = assemble(path, lo, outbin)
        got = open(outbin, 'rb').read() if os.path.exists(outbin) else b''
        if r.returncode or got != mem(lo, hi - lo):
            print(f'{name}: DIFFERENT ({len(got)} B)', (r.stdout + r.stderr)[-1500:]); return 1
        print(f'{name}: ${lo:X}-${hi:X} {hi - lo} B identical, {len(DATA_PTRS)} pointers as symbols, '
              f'{len(DATA_SUSPECT)} longs in the program range left as numbers')
        open(os.path.join(outdir, name + '_suspects.txt'), 'w').write(
            ''.join(f'${a:X}: ${v:X} ({sym_expr(v, local)})\n' for a, v in DATA_SUSPECT))
    # all equates (also the names defined in the blocks are excluded only per block - rdbsyms.inc keeps all others)
    return 0


def line_addrs(tmp, lines, local):
    """source line number in the .tmp.s file -> instruction address"""
    m = {}
    n = 3   # 2 header lines in tmp + 1-based
    # header of block file: comment + include + blank -> 3 lines
    n += 3
    emitted = set()
    for ln in lines:
        a = ln[0]
        if a is not None and a in local and a not in emitted:
            n += 1; emitted.add(a)
        if ln[1] is None: continue
        m[n] = a
        n += 1
    return m


if __name__ == '__main__':
    sys.exit(main())
