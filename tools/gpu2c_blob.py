"""gpu2c_blob - translate one GPU program of AvP (as it sits in GPU RAM at a GPU start) to C.

For the programs outside the maze renderer (JagPeg decoder exp_jpeg, title / select screen programs).
Input: dumps in the layout of jagpc -dumpgo / Amiga DUMPGO= (RAM 2 MB, GPU RAM 4 KB, TOM) and the start pc.
Only code reached from the start pc (direct jumps, movei values inside GPU RAM, move pc + 10) is translated;
the bytes of every translated instruction are checked at run time (gpu_blob_find), so changed code or data
over it falls back to the interpreter.  Short polling loops (backward jr over a load, as the interpreter's
gpu_spin_yield) give the CPU back after 16 rounds: the program goes on later from that pc (gpu_blob_resume).
A jump to an address that was not translated hands over to the interpreter at that pc.

usage: python tools/gpu2c_blob.py OUT.c NAME=DUMP:PC [NAME=DUMP:PC ...]
"""
import struct, sys
sys.path.insert(0, __import__('os').path.dirname(__file__))
import gpu2c
from gpu2c import Region, Gen, GPU_RAM

LOADS = {39, 40, 41, 43, 44, 58, 59}

# label -> C lines inserted after it: the native routine, then the GPU state where the GPU code would be
NATIVE = {
    'J_t3_F030CA': [
        '\tif (gpu_native && (G_WR32(0x7FB4u, r20), gpu_t3_frame(r1, r2, r3, r5, r20, r4, r15, r16, r17))) {   /* GPUBUFD = level, as $F030CC */   /* native: the whole level of the picture (gpu_native.c) */',
        '\t\tu32 k = r2 & 1u, t = r15; r8 = r2; r23 = 0; r19 = 0xF033B6u; r10 = k ? r15 : r17; r6 = 0; r11 = r3; r7 = (r2 - 1u) << 16; r18 = 0xF033B6u;',
        '\t\tif (k) { r15 = r17; r17 = t; }',
        '\t\tif (gpu_native_yield) { pc = 0xF033C4u; goto yield; }   /* the rest (screen swap, clearing the VBlank flag) when the frame\'s GPU time is over */',
        '\t\tgoto J_t3_F033C4;',
        '\t}'],
}
NATIVE_DECL = ['extern int gpu_native, gpu_native_yield;', 'extern unsigned long gpu_native_longs;', 'int gpu_t3_frame(u32 width, u32 lines, u32 dst, u32 src, u32 level, u32 srcA, u32 b15, u32 b16, u32 b17);']


class BlobGen(Gen):
    def __init__(self, gram, name):
        self.ram, self.syms = None, {}
        self.regions = [Region('J_' + name, 1, 0, GPU_RAM, 0x1000, gram)]
        self.fixes = set()
        self.initmaze = None
        self.all_entries = True
        self.follow_after_jump = False

    STORES = {47, 49, 50, 60, 61}

    def insn(self, rg, a, bank_swapped):
        c = super().insn(rg, a, bank_swapped)
        w, op, r1, r2, ln = self.decode(rg, a)
        R = (lambda n: 'a%d' % n) if bank_swapped else (lambda n: 'r%d' % n)
        d, sr = R(r2), R(r1)
        ZN = 'fz = (t == 0); fn = (int)(t >> 31);'
        if c is None:
            sat = {32: '255u', 33: '65535u', 62: '0xFFFFFFu'}
            if op in sat:
                c = f'{{ u32 t = (s32){d} < 0 ? 0u : (s32){d} > (s32){sat[op]} ? {sat[op]} : {d}; {d} = t; {ZN} }}'
            elif op == 63:
                if r1 & 1:
                    c = f'{d} = (({d} & 0xF000u) << 10) | (({d} & 0x0F00u) << 5) | ({d} & 0xFFu);'
                else:
                    c = f'{d} = (({d} >> 10) & 0xF000u) | (({d} >> 5) & 0x0F00u) | ({d} & 0xFFu);'
            elif op == 42:
                c = f'{{ u32 ad = {sr} & ~7u; gpu_hidata = G_RD32(ad); {d} = G_RD32(ad + 4); }}'
            elif op == 48:
                c = f'{{ u32 ad = {sr} & ~7u; G_WR32(ad, gpu_hidata); G_WR32(ad + 4, {d}); }}'
            return c
        if op in self.STORES:
            c += ' if (gpu_flags_wr) { gpu_flags_wr = 0; fz = gpu.z; fn = gpu.n; fc = gpu.c; if (gpu_bank_swap) { gpu_bank_swap = 0; SWAPB } }'
        if op == 41:
            c = f'{{ if (r{r1} == 0xF02100u) {{ gpu.z = fz; gpu.n = fn; gpu.c = fc; }} {c} }}'
        return c

    def jumped_through(self, rg, a, reg, depth=48):
        """a movei value is code if the register is used by `jump` (or copied / stored, then kept as code to be safe)
        before it is overwritten, following the code straight on"""
        for _ in range(depth):
            if not rg.inside(a + 1):
                return False
            w, op, r1, r2, ln = self.decode(rg, a)
            if op == 52 and r1 == reg:
                return True
            # moved or stored values (data pointers, return addresses) are not followed: a jump to one of them
            # falls back to the interpreter and the address is added as an entry (private/gpublob/iterate.sh)
            if op in (2, 3, 6, 7) and r2 == reg:         # addq / subq on it: still a code address
                a += ln
                continue
            writes = op not in (13, 30, 31, 45, 46, 47, 49, 50, 52, 53, 57, 60, 61, 18, 20)
            if writes and r2 == reg:
                return False
            if op == 53 and r2 == 0:
                a = a + 2 + 2 * gpu2c.sx5(r1)
                continue
            if op == 52 and r2 == 0:
                return False
            a += ln
        return False

    def blob_targets(self, rg, entry):
        """follow the code from the entry; movei values and pc + 10 inside GPU RAM become new entries"""
        seen, todo, ents = set(), [entry], {entry}
        while todo:
            a = todo.pop()
            while rg.inside(a) and rg.inside(a + 1) and a not in seen:
                w, op, r1, r2, ln = self.decode(rg, a)
                if op == 38 and not rg.inside(a + 5):
                    break
                seen.add(a)
                if op == 38:
                    v = rg.w(a + 2) | (rg.w(a + 4) << 16)
                    if rg.inside(v) and not v & 1 and v not in ents and self.jumped_through(rg, a + 6, r2):
                        ents.add(v); todo.append(v)
                if op == 51 and a + 10 not in ents:
                    ents.add(a + 10); todo.append(a + 10)
                if op in (52, 53):
                    if op == 53:
                        t = a + 2 + 2 * gpu2c.sx5(r1)
                        if t not in ents:
                            ents.add(t); todo.append(t)
                    if r2 == 0:                     # delay slot, then the chain ends
                        if rg.inside(a + 2) and (a + 2) not in seen:
                            seen.add(a + 2)
                            dw, dop, _, _, dln = self.decode(rg, a + 2)
                            if dop == 38:
                                seen.add(a + 2)
                        break
                a += ln
        return ents

    LOOP_OPS = {41, 34, 25, 9, 0, 4, 35}     # load, move, shrq, and, add, sub, moveq: the bodies of the picture loops

    def native_loop(self, rg, a):
        """a loop over long words (the title / intro picture effects), entered at a through `jump (rJ)`:
           body of load / move / shrq / and / add / sub / moveq, one `store rS,(rP)`, then `subq 1,rC; addqt 4,rP;
           jump ne,(rJ); addqt 4,rQ`.  Returns C for a plain loop doing the same, or None."""
        if not (rg.inside(a - 4) and rg.inside(a - 1)):
            return None
        _, pop, _, pcc, _ = self.decode(rg, a - 4)        # no falling in: the instruction before is the delay
        if not (pop in (52, 53) and pcc == 0):           # slot of an unconditional jump
            return None
        lines, b = [], a
        for _ in range(40):
            if not rg.inside(b + 1):
                return None
            w, op, r1, r2, ln = self.decode(rg, b)
            if op == 47:
                st = f'G_WR32(r{r1}, r{r2});'
                b += 2
                break
            if op not in self.LOOP_OPS:
                return None
            n1 = r1 if r1 else 32
            lines.append({41: f'r{r2} = G_RD32(r{r1});', 34: f'r{r2} = r{r1};',
                          25: (f'r{r2} >>= {n1};' if n1 < 32 else f'r{r2} = 0;'), 9: f'r{r2} &= r{r1};',
                          0: f'r{r2} += r{r1};', 4: f'r{r2} -= r{r1};', 35: f'r{r2} = {r1}u;'}[op])
            b += 2
        else:
            return None
        tail = [self.decode(rg, b + 2 * i) for i in range(4)]
        (_, o1, n_c, rc, _), (_, o2, n_p, rp, _), (_, o3, rj, cc, _), (_, o4, n_q, rq, _) = tail
        if not (o1 == 6 and n_c == 1 and o2 == 3 and n_p == 4 and o3 == 52 and cc == 1 and o4 == 3 and n_q == 4):
            return None
        if rc in (rp, rq, rj) or rj in (rp, rq):
            return None
        end = self.label(rg, b + 8)
        if self.label(rg, b + 8) + ':' not in self.body_now:
            return None
        lines.append(st)
        return ([f'\tif (gpu_native && r{rj} == 0x{a:X}u && r{rc}) {{   /* the whole loop at once (native_loop) */',
                 f'\t\tgpu_native_longs += r{rc};',
                 '\t\tdo { ' + ' '.join(lines) + f' r{rp} += 4u; r{rq} += 4u; }} while (--r{rc});',
                 '\t\tfz = 1; fn = 0; fc = 0;',
                 f'\t\tgoto {end};', '\t}'])

    def gen(self, entries_in):
        rg = self.regions[0]
        ents = set()
        for e in entries_in:
            ents |= self.blob_targets(rg, e)
        body = []
        entries = self.gen_region(rg, body, ents)
        # byte ranges of the translated instructions (with movei immediates)
        cover = set()
        for a in self.done:
            w, op, r1, r2, ln = self.decode(rg, a)
            cover.update(range(a, a + ln))
            if op in (52, 53) and rg.inside(a + 3):      # delay slot
                cover.update(range(a + 2, a + 2 + self.decode(rg, a + 2)[4]))
        # polling loops: backward conditional jr over a short body with a load
        spins = 0
        for i, line in enumerate(body):
            if not line.endswith(':'):
                continue
            a = int(line[:-1].split('_')[-1], 16)
            w, op, r1, r2, ln = self.decode(rg, a)
            if op != 53 or r2 == 0:
                continue
            t = a + 2 + 2 * gpu2c.sx5(r1)
            if not (t < a and a - t <= 16):
                continue
            if not any(self.decode(rg, b)[1] in LOADS for b in range(t, a, 2) if b in self.done):
                continue
            lab = f'goto {self.label(rg, t)};'
            if lab in body[i + 1]:
                body[i + 1] = body[i + 1].replace(lab, f'{{ if (++spins > 16) {{ pc = 0x{t:X}u; goto yield; }} {lab} }}')
                spins += 1
        return entries, body, sorted(cover), spins


def ranges(cover):
    out, s, p = [], None, None
    for a in cover:
        if s is None: s = p = a
        elif a == p + 1: p = a
        else: out.append((s, p + 1)); s = p = a
    if s is not None: out.append((s, p + 1))
    return out


def main():
    out_path = sys.argv[1]
    progs = []
    for arg in sys.argv[2:]:
        name, rest = arg.split('=', 1)
        dump, pcs = rest.rsplit(':', 1)
        d = open(dump, 'rb').read()
        pcs = [int(x, 16) for x in pcs.split('+')]
        progs.append((name, d[0x200000:0x201000], pcs))
    out = ['/* Generated by tools/gpu2c_blob.py (GPU programs outside the maze renderer) - do not edit. */',
           '#include "jag_gpu.h"', '#include "gpu_blob.h"'] + NATIVE_DECL + ['',
           '#define SWAPB { u32 t; ' + ' '.join(f't = r{i}; r{i} = a{i}; a{i} = t;' for i in range(32)) + ' }', '']
    table = []
    for name, gram, entry in progs:
        g = BlobGen(gram, name)
        entries, body, cover, spins = g.gen(entry)
        rs = ranges(cover)
        out.append(f'static const unsigned short rg_{name}[][2] = {{ ' + ', '.join(f'{{ 0x{s - GPU_RAM:X}, 0x{e - s:X} }}' for s, e in rs) + ' };')
        out.append(f'static const u8 code_{name}[] = {{')
        bs = b''.join(bytes(gram[s - GPU_RAM:e - GPU_RAM]) for s, e in rs)
        for i in range(0, len(bs), 24):
            out.append('\t' + ', '.join(f'0x{b:02X}' for b in bs[i:i + 24]) + ',')
        out.append('};')
        out.append(f'static int run_{name}(u32 pc)')
        out.append('{')
        out.append('\t' + 'u32 ' + ', '.join(f'r{i} = gpu.r[{i}]' for i in range(32)) + ';')
        out.append('\t' + 'u32 ' + ', '.join(f'a{i} = gpu.a[{i}]' for i in range(32)) + ';')
        out += ['\tint fz = gpu.z, fn = gpu.n, fc = gpu.c, spins = 0, ret = 1;', '\tu32 acc = gpu.acc, remain = gpu.remain, tgt;',
                '\t(void)tgt; (void)remain; (void)spins;', '\tgpu.stop = 0;', 'dispatch:',
                '\tif (gpu_yield_req) { gpu_yield_req = 0; goto yield; }   /* the platform wants the 68k to run (a VBlank came in) */',
                '\tswitch (pc) {']
        for t in entries:
            out.append(f'\tcase 0x{t:X}: goto {g.label(g.regions[0], t)};')
        out += ['\tdefault: gpu_blob_pc = pc; ret = -1; goto stop;   /* not translated: interpreter from here */', '\t}']
        body = [l.replace('gpu_fail("no code at", pc);', '') for l in body]
        g.body_now = body
        nloops = 0
        for e in sorted(entries):
            code = g.native_loop(g.regions[0], e)
            lab = g.label(g.regions[0], e) + ':'
            if code and lab in body:
                i = body.index(lab) + 1
                body[i:i] = code
                nloops += 1
        for lab, code in NATIVE.items():           # native versions of the heavy parts (port/src/gpu_native.c)
            if lab + ':' in body:
                body[body.index(lab + ':') + 1:body.index(lab + ':') + 1] = code
        out += body
        out += ['yield:', '\tgpu_blob_pc = pc; ret = 0;', 'stop:']
        out += [f'\tgpu.r[{i}] = r{i}; gpu.a[{i}] = a{i};' for i in range(32)]
        out += ['\tgpu.z = fz; gpu.n = fn; gpu.c = fc; gpu.acc = acc; gpu.remain = remain;', '\treturn ret;', '}', '']
        table.append((name, len(rs), len(bs)))
        print(f'{name}: entries {"+".join("%06X" % e for e in entry)}, {len(g.done)} instructions, {len(entries)} entries, {len(rs)} ranges, {len(bs)} bytes, {spins} polling loops, {nloops} loops native')
    out.append('const GpuBlob gpu_blobs[] = {')
    for name, nr, nb in table:
        out.append(f'\t{{ "{name}", rg_{name}, {nr}, code_{name}, run_{name} }},')
    out += ['\t{ 0, 0, 0, 0, 0 }', '};', '']
    open(out_path, 'w', newline='\n').write('\n'.join(out))


if __name__ == '__main__':
    main()
