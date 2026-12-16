"""gpu2c - translate the Jaguar GPU code of AvP (base code MAZE0 + overlays 1..5) to C.

The code is taken from a BigPEmu RAM dump (pointers BASEC_PTR / OVERn_PTR at $7F60.., overlay sizes from the
x_oN movei in the base code).  Every instruction becomes C with the semantics of tools/jagemu/gpusim (which
draws frames identical to BigPEmu).  Delay slots are resolved here; movei values patched per level (FixOver:
*_fix, x_oN, base fixes) are read from GPU RAM when the code runs; jumps through registers go through a
dispatcher over all addresses that can be jumped to.

usage: python tools/gpu2c.py RAMDUMP OUT.c
"""
import os, struct, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SYMS = os.path.join(ROOT, 'private', 'extract', 'rdb_symbols.txt')
GPU_RAM, GPU_OVER = 0xF03000, 0xF03220


def load_syms():
    s = {}
    for line in open(SYMS):
        p = line.split()
        if len(p) >= 3:
            s[p[2]] = int(p[0], 16)
    return s


class Region:
    def __init__(self, name, idx, src, start, size, data):
        self.name, self.idx, self.src, self.start, self.size, self.data = name, idx, src, start, size, data

    def w(self, a):
        o = a - self.start
        return (self.data[o] << 8) | self.data[o + 1]

    def inside(self, a):
        return self.start <= a < self.start + self.size


COND_NAMES = {}


def cond_expr(cc):
    t = []
    if cc & 1: t.append('!fz')
    if cc & 2: t.append('fz')
    if cc & 0x10:
        if cc & 4: t.append('!fn')
        if cc & 8: t.append('fn')
    else:
        if cc & 4: t.append('!fc')
        if cc & 8: t.append('fc')
    return '(' + ' && '.join(t) + ')' if t else '1'


def sx5(v): return v - 32 if v & 16 else v


FZ, FN, FC = 1, 2, 4
ALLF = 7
ZNC_OPS = {0, 1, 2, 4, 5, 6, 8, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31}
ZN_OPS = {9, 10, 11, 12, 14, 15, 16, 17, 18, 19, 20}


def flag_def(op):
    if op in ZNC_OPS: return ALLF
    if op in ZN_OPS: return FZ | FN
    if op == 13: return FZ
    return 0


def flag_use(op, cc):
    if op in (1, 5): return FC
    if op in (52, 53):
        u = 0
        if cc & 3: u |= FZ
        if cc & 12: u |= FN if cc & 0x10 else FC
        return u
    return 0


import re
_FLAG_RE = re.compile(r'\bf([znc]) = [^;]*;')


def strip_flags(c, live):
    """remove assignments of flags that are not live after this instruction"""
    def rep(m):
        bit = {'z': FZ, 'n': FN, 'c': FC}[m.group(1)]
        return m.group(0) if live & bit else ''
    return _FLAG_RE.sub(rep, c)


class Gen:
    def __init__(self, ram, syms):
        self.ram, self.syms = ram, syms
        be = lambda a: struct.unpack('>I', ram[a:a + 4])[0]
        base_src = be(0x7F60)
        base = Region('B', 0, base_src, GPU_RAM, 0x220, ram[base_src:base_src + 0x220])
        self.regions = [base]
        for k in range(1, 6):
            src = be(0x7F60 + 4 * k)
            xo = syms['x_o%d' % k]
            size = base.w(xo + 2) | (base.w(xo + 4) << 16)
            size *= 4                                   # movei #size in longs (LoadOver: PIXEL32 count)
            self.regions.append(Region('O%d' % k, k, src, GPU_OVER, size, ram[src:src + size]))
        # movei instructions whose value is patched at run time
        self.fixes = set()
        for n, v in syms.items():
            if 0xF03000 <= v < 0xF04000 and ('fix' in n.lower() or n.startswith('x_')):
                self.fixes.add(v)
        # the 68k's own lists (GOVERS.S FixOver: fixes_o1..o5 = movei address, variable; -1 ends): RDB.SYM keeps
        # 8 characters of a name, so floor_fix, flbits_fix and rescl_fix are not found by name
        for k in range(1, 6):
            t = syms['fixes_o%d' % k]
            while be(t) != 0xFFFFFFFF:
                self.fixes.add(be(t))
                t += 8
        self.initmaze = syms['InitMaze']

    def decode(self, rg, a):
        w = rg.w(a)
        op = w >> 10
        ln = 6 if op == 38 else 2
        return w, op, (w >> 5) & 31, w & 31, ln

    # ---- C for one instruction (not jumps) --------------------------------------------------
    def insn(self, rg, a, bank_swapped):
        w, op, r1, r2, ln = self.decode(rg, a)
        R = (lambda n: 'a%d' % n) if bank_swapped else (lambda n: 'r%d' % n)
        A = (lambda n: 'r%d' % n) if bank_swapped else (lambda n: 'a%d' % n)
        s, d = R(r1), R(r2)
        n1 = r1 if r1 else 32
        ZN = 'fz = (t == 0); fn = (int)(t >> 31);'
        c = None
        if op == 0: c = f'{{ u32 t = {d} + {s}; fc = t < {d}; {d} = t; {ZN} }}'
        elif op == 1: c = f'{{ u32 o = {d}, t = o + {s} + (u32)fc; fc = (t < o) || (fc && t == o); {d} = t; {ZN} }}'
        elif op == 2: c = f'{{ u32 t = {d} + {n1}u; fc = t < {d}; {d} = t; {ZN} }}'
        elif op == 3: c = f'{d} += {n1}u;'
        elif op == 4: c = f'{{ u32 t = {d} - {s}; fc = {s} > {d}; {d} = t; {ZN} }}'
        elif op == 5: c = f'{{ u32 o = {d}, sub = {s}, t = o - sub - (u32)fc; fc = (sub > o) || (fc && sub == o); {d} = t; {ZN} }}'
        elif op == 6: c = f'{{ u32 t = {d} - {n1}u; fc = {n1}u > {d}; {d} = t; {ZN} }}'
        elif op == 7: c = f'{d} -= {n1}u;'
        elif op == 8: c = f'{{ u32 t = 0u - {d}; fc = {d} != 0; {d} = t; {ZN} }}'
        elif op == 9: c = f'{{ u32 t = {d} & {s}; {d} = t; {ZN} }}'
        elif op == 10: c = f'{{ u32 t = {d} | {s}; {d} = t; {ZN} }}'
        elif op == 11: c = f'{{ u32 t = {d} ^ {s}; {d} = t; {ZN} }}'
        elif op == 12: c = f'{{ u32 t = ~{d}; {d} = t; {ZN} }}'
        elif op == 13: c = f'fz = (({d} >> {r1}) & 1) == 0;'
        elif op == 14: c = f'{{ u32 t = {d} | (1u << {r1}); {d} = t; {ZN} }}'
        elif op == 15: c = f'{{ u32 t = {d} & ~(1u << {r1}); {d} = t; {ZN} }}'
        elif op == 16: c = f'{{ u32 t = ({d} & 0xFFFF) * ({s} & 0xFFFF); {d} = t; {ZN} }}'
        elif op == 17: c = f'{{ u32 t = (u32)((s32)(s16){d} * (s32)(s16){s}); {d} = t; {ZN} }}'
        elif op == 18: c = f'{{ u32 t = (u32)((s32)(s16){d} * (s32)(s16){s}); acc = t; {ZN} }}'
        elif op == 19: c = f'{{ u32 t = acc; {d} = t; {ZN} }}'
        elif op == 20: c = f'{{ u32 t = acc + (u32)((s32)(s16){d} * (s32)(s16){s}); acc = t; {ZN} }}'
        elif op == 21: c = f'if ({s} && !gpu_divoff) {{ remain = {d} % {s}; {d} = {d} / {s}; }} else {d} = gpu_divide({d}, {s}, &remain);'
        elif op == 22: c = f'{{ u32 t = ({d} & 0x80000000u) ? 0u - {d} : {d}; fc = (int)({d} >> 31); {d} = t; {ZN} }}'
        elif op == 23: c = f'{{ s32 sh = (s32){s}; u32 t; if (sh >= 0) {{ fc = (int)({d} & 1); t = sh >= 32 ? 0 : {d} >> sh; }} else {{ fc = (int)({d} >> 31); t = -sh >= 32 ? 0 : {d} << -sh; }} {d} = t; {ZN} }}'
        elif op == 24: c = f'{{ u32 t = {d} << {32 - n1}; fc = (int)({d} >> 31); {d} = t; {ZN} }}' if n1 != 32 else f'{{ u32 t = {d}; fc = (int)({d} >> 31); {ZN} }}'
        elif op == 25: c = (f'{{ u32 t = {d} >> {n1}; fc = (int)({d} & 1); {d} = t; {ZN} }}' if n1 < 32 else f'{{ u32 t = 0; fc = (int)({d} & 1); {d} = t; {ZN} }}')
        elif op == 26: c = f'{{ s32 sh = (s32){s}; u32 t; if (sh >= 0) {{ fc = (int)({d} & 1); t = (u32)((s32){d} >> (sh > 31 ? 31 : sh)); }} else {{ fc = (int)({d} >> 31); t = -sh >= 32 ? 0 : {d} << -sh; }} {d} = t; {ZN} }}'
        elif op == 27: c = f'{{ u32 t = (u32)((s32){d} >> {min(n1, 31)}); fc = (int)({d} & 1); {d} = t; {ZN} }}'
        elif op == 28: c = f'{{ int sh = (int)({s} & 31); u32 t = sh ? ({d} >> sh) | ({d} << (32 - sh)) : {d}; fc = (int)({d} >> 31); {d} = t; {ZN} }}'
        elif op == 29: c = (f'{{ u32 t = ({d} >> {r1}) | ({d} << {32 - r1}); fc = (int)({d} >> 31); {d} = t; {ZN} }}' if r1 else f'{{ u32 t = {d}; fc = (int)({d} >> 31); {ZN} }}')
        elif op == 30: c = f'{{ u32 t = {d} - {s}; fc = {s} > {d}; {ZN} }}'
        elif op == 31:
            imm = sx5(r1) & 0xFFFFFFFF
            c = f'{{ u32 t = {d} - 0x{imm:X}u; fc = 0x{imm:X}u > {d}; {ZN} }}'
        elif op == 34: c = f'{d} = {s};'
        elif op == 35: c = f'{d} = {r1}u;'
        elif op == 36: c = f'{A(r2)} = {s};'
        elif op == 37: c = f'{d} = {A(r1)};'
        elif op == 38:
            if a in self.fixes:
                c = f'{d} = (u32)g_rd16(0x{a + 2:X}u) | ((u32)g_rd16(0x{a + 4:X}u) << 16);   /* patched per level */'
            else:
                v = rg.w(a + 2) | (rg.w(a + 4) << 16)
                c = f'{d} = 0x{v:X}u;'
        elif op == 39: c = f'{d} = G_RD8({s});'
        elif op == 40: c = f'{d} = G_RD16({s});'
        elif op == 41: c = f'{d} = G_RD32({s});'
        elif op == 43: c = f'{d} = G_RD32({R(14)} + {4 * n1}u);'
        elif op == 44: c = f'{d} = G_RD32({R(15)} + {4 * n1}u);'
        elif op == 45: c = f'g_wr8({s}, (u8){d});'
        elif op == 46: c = f'G_WR16({s}, {d});'
        elif op == 47: c = f'G_WR32({s}, {d}); if (gpu.stop) goto stop;'
        elif op == 49: c = f'G_WR32({R(14)} + {4 * n1}u, {d}); if (gpu.stop) goto stop;'
        elif op == 50: c = f'G_WR32({R(15)} + {4 * n1}u, {d}); if (gpu.stop) goto stop;'
        elif op == 51: c = f'{d} = 0x{a:X}u;'
        elif op == 57: c = ';'
        elif op == 58: c = f'{d} = G_RD32({R(14)} + {s});'
        elif op == 59: c = f'{d} = G_RD32({R(15)} + {s});'
        elif op == 60: c = f'G_WR32({R(14)} + {s}, {d}); if (gpu.stop) goto stop;'
        elif op == 61: c = f'G_WR32({R(15)} + {s}, {d}); if (gpu.stop) goto stop;'
        return c

    def label(self, rg, a): return f'{rg.name}_{a:06X}'

    def gen_region(self, rg, out, targets):
        """Decode chains from every target; emit labelled C."""
        done = {}
        order = []
        todo = sorted(t for t in targets if rg.inside(t))
        bank_on, bank_off = None, None
        if rg.idx == 0:
            # InitMaze runs in REGPAGE 1 between the two stores to G_FLAGS
            a = self.initmaze
            stores = []
            while a < rg.start + rg.size and len(stores) < 2:
                w, op, r1, r2, ln = self.decode(rg, a)
                if op == 47 and r1 == 31:
                    stores.append(a)
                a += ln
            bank_on, bank_off = stores[0], stores[1]
        while todo:
            a = todo.pop(0)
            if a in done:
                continue
            chain = []
            while rg.inside(a) and a not in done:
                w, op, r1, r2, ln = self.decode(rg, a)
                done[a] = True
                chain.append(a)
                if op in (52, 53):
                    tgt = (a + 2 + 2 * sx5(r1)) if op == 53 else None
                    if op == 53 and rg.inside(tgt) and tgt not in done:
                        todo.append(tgt)
                    if r2 == 0 and not getattr(self, 'follow_after_jump', True):
                        break                         # (the delay slot is emitted with the jump)
                    if r2 == 0:                       # unconditional: chain ends after the delay slot
                        for nx in (a + 2, a + 2 + self.decode(rg, a + 2)[4] if rg.inside(a + 2) else a + 4):
                            if rg.inside(nx) and nx not in done:
                                todo.append(nx)      # code after a jump is usually a label reached by computed jumps
                        break
                a += ln
            order.append(chain)
            todo.sort()
        self.done = done
        # ---- liveness of the flags (backwards, to a fixed point) ----
        live_in = {a: 0 for a in done}
        def lin(t):
            return live_in.get(t, ALLF) if rg.inside(t) and t in done else ALLF
        self.lo_normal, self.lo_inline = {}, {}
        changed = True
        while changed:
            changed = False
            for a in sorted(done, reverse=True):
                w, op, r1, r2, ln = self.decode(rg, a)
                if op in (52, 53):
                    da = a + 2
                    dop = self.decode(rg, da)[1]
                    t_live = ALLF if op == 52 else lin(a + 2 + 2 * sx5(r1))
                    taken = flag_use(dop, 0) | (t_live & ~flag_def(dop))
                    self.lo_inline[a] = t_live
                    after = taken | (lin(da) if r2 != 0 else 0)
                    new = flag_use(op, r2) | after
                else:
                    lo = lin(a + ln)
                    self.lo_normal[a] = lo
                    new = flag_use(op, 0) | (lo & ~flag_def(op))
                if new != live_in[a]:
                    live_in[a] = new; changed = True
        self.flags_cut = getattr(self, 'flags_cut', 0)
        for chain in order:
            for a in chain:
                w, op, r1, r2, ln = self.decode(rg, a)
                swapped = bank_on is not None and bank_on < a <= bank_off
                out.append(f'{self.label(rg, a)}:')
                if op in (52, 53):
                    cond = cond_expr(r2)
                    if op == 52:
                        reg = ('a%d' if swapped else 'r%d') % r1
                        go = f'tgt = {reg}; '
                    else:
                        go = ''
                    da = a + 2
                    dw, dop, _, _, dln = self.decode(rg, da)
                    if dop in (52, 53):
                        out.append(f'\tgpu_fail("jump in delay slot", 0x{a:X}u);')
                        continue
                    dc = self.insn(rg, da, swapped)
                    dc = strip_flags(dc, self.lo_inline[a]) if dc else f'gpu_fail("opcode", 0x{da:X}u);'
                    if op == 53:
                        tgt = a + 2 + 2 * sx5(r1)
                        jump = (f'goto {self.label(rg, tgt)};' if rg.inside(tgt) and tgt in self.done
                                else f'pc = 0x{tgt:X}u; goto dispatch;')
                    else:
                        jump = 'pc = tgt; goto dispatch;'
                    if r2 == 0:
                        out.append(f'\t{{ {go}{dc} {jump} }}')
                    else:
                        out.append(f'\tif ({cond}) {{ {go}{dc} {jump} }}')
                    continue
                c = self.insn(rg, a, swapped)
                if c is not None:
                    c2 = strip_flags(c, self.lo_normal[a])
                    self.flags_cut += c.count(' = ') - c2.count(' = ')
                    c = c2
                if c is None:
                    out.append(f'\tgpu_fail("opcode", 0x{a:X}u);')
                else:
                    out.append('\t' + c)
                nxt = a + ln
                if not (rg.inside(nxt) and nxt in self.done):
                    out.append(f'\tpc = 0x{nxt:X}u; goto dispatch;')
                elif chain[-1] == a:
                    out.append(f'\tgoto {self.label(rg, nxt)};')
            # end of chain falls into the next label only by explicit goto (added above)
        if self.all_entries:
            return sorted(done)               # every decoded instruction can be a jump target (slow, safe)
        return sorted(t for t in targets if rg.inside(t) and t in done)

    def targets(self, rg):
        """addresses that can be reached by a jump through a register: entries, movei values, longs, move pc + 10"""
        t = set()
        a = rg.start
        while a < rg.start + rg.size - 1:
            w, op, r1, r2, ln = self.decode(rg, a)
            if op == 38 and a + 6 <= rg.start + rg.size:
                v = rg.w(a + 2) | (rg.w(a + 4) << 16)
                if any(r.inside(v) for r in self.regions) and not v & 1:
                    t.add(v)
                    # code address in a register, moved on by addq/subq before a jump through it
                    cur, b = v, a + 6
                    for _ in range(12):
                        if not rg.inside(b + 1): break
                        _, bop, br1, br2, bln = self.decode(rg, b)
                        if br2 == r2 and bop in (2, 3, 6, 7):
                            cur += (br1 or 32) * (1 if bop in (2, 3) else -1)
                            t.add(cur)
                        elif br2 == r2 and bop not in (13, 30, 31, 45, 46, 47, 49, 50, 52, 53, 57, 60, 61):
                            break
                        b += bln
            if op == 51:
                t.add(a + 10)
            a += 2
        # longs (jump tables) on any even address
        for o in range(0, rg.size - 3, 2):
            v = struct.unpack('>I', bytes(rg.data[o:o + 4]))[0]
            for r in self.regions:
                if r.inside(v) and not v & 1:
                    t.add(v)
        return t

    def run(self, out_path):
        alltargets = {GPU_RAM, self.initmaze, self.syms['GetOver5']}
        # labels of the sources (RDB.SYM) are possible targets of computed jumps in any region
        alltargets |= {v for v in self.syms.values() if GPU_RAM <= v < GPU_RAM + 0x1000}
        for rg in self.regions:
            alltargets |= self.targets(rg)
        out = ['/* Generated by tools/gpu2c.py from the GPU code of AvP (Jaguar) - do not edit. */',
               '#include "jag_gpu.h"', '',
               'void gpu_run(u32 pc)', '{',
               '\tu32 ' + ', '.join(f'r{i} = gpu.r[{i}]' for i in range(32)) + ';',
               '\tu32 ' + ', '.join(f'a{i} = gpu.a[{i}]' for i in range(32)) + ';',
               '\tint fz = gpu.z, fn = gpu.n, fc = gpu.c;', '\tu32 acc = gpu.acc, remain = gpu.remain, tgt;',
               '\t(void)tgt; (void)remain;', '\tgpu.stop = 0;', 'dispatch:']
        body = []
        cases = {}
        for rg in self.regions:
            cases[rg.idx] = self.gen_region(rg, body, alltargets)
        # routines written directly in C (maze_fast.c) and test probes: gpu_native_fn(pc) != 0 = done, return like rts
        flush = '\t\t' + ' '.join(f'gpu.r[{i}] = r{i}; gpu.a[{i}] = a{i};' for i in range(32)) + \
                ' gpu.z = fz; gpu.n = fn; gpu.c = fc; gpu.acc = acc; gpu.remain = remain;'
        reload = '\t\t' + ' '.join(f'r{i} = gpu.r[{i}]; a{i} = gpu.a[{i}];' for i in range(32)) + \
                 ' fz = gpu.z; fn = gpu.n; fc = gpu.c; acc = gpu.acc; remain = gpu.remain;'
        out += ['\tif ((pc == gpu_native_pc || pc == gpu_native_pc2 || pc == gpu_probe_pc) && gpu_native_fn) {', flush,
                '\t\tif (gpu_native_fn(pc)) {', reload,
                '\t\t\tr29 = G_RD32(r31); { u32 t = r31 + 4u; fc = t < r31; r31 = t; fz = (t == 0); fn = (int)(t >> 31); }',
                '\t\t\tpc = r29; goto dispatch;', '\t\t}', reload, '\t}']
        out.append('\tif (pc < 0x%X) switch (pc) {' % GPU_OVER)
        for t in cases[0]:
            out.append(f'\tcase 0x{t:X}: goto B_{t:06X};')
        out.append('\tdefault: gpu_fail("no code at", pc);\n\t}')
        out.append('\tswitch (gpu_overlay) {')
        for rg in self.regions[1:]:
            out.append(f'\tcase {rg.idx}: switch (pc) {{')
            for t in cases[rg.idx]:
                out.append(f'\t\tcase 0x{t:X}: goto {rg.name}_{t:06X};')
            out.append(f'\t\tdefault: gpu_fail("no code in overlay {rg.idx} at", pc);\n\t\t}}')
        out.append('\tdefault: gpu_fail("no overlay loaded, pc", pc);\n\t}')
        out += body
        out += ['stop:']
        out += [f'\tgpu.r[{i}] = r{i}; gpu.a[{i}] = a{i};' for i in range(32)]
        out += ['\tgpu.z = fz; gpu.n = fn; gpu.c = fc; gpu.acc = acc; gpu.remain = remain;', '}', '']
        # overlay table for the runtime
        out += ['void gpu_code_overlays(void)', '{']
        for rg in self.regions:
            out.append(f'\tgpu_overlay_src[{rg.idx}] = 0x{rg.src:X}u;   /* {rg.name}: {rg.size} bytes at ${rg.start:X} */')
        out += ['}', '']
        open(out_path, 'w', newline='\n').write('\n'.join(out))
        n = sum(len(c) for c in cases.values())
        print(f'flag assignments removed: {self.flags_cut}')
        print(f'{out_path}: {len(self.done)} instructions in the last region, {n} dispatch entries, '
              f'regions: ' + ', '.join(f'{r.name} {r.size} B' for r in self.regions))


if __name__ == '__main__':
    ram = open(sys.argv[1], 'rb').read()
    g = Gen(ram, load_syms())
    g.all_entries = '--few-entries' not in sys.argv     # all entries: safe and faster on the 68060 (-Os)
    g.run(sys.argv[2])
