"""Disassemble a range of the AvP game code (cart .text unpacked to RAM $8000) with RDB.SYM labels.

usage: python tools/disasm.py START END [OUT]     (hex addresses, e.g. 875C 9798)
       python tools/disasm.py --missing OUTDIR    (all modules without Rebellion source)

Input: private/extract/rdb_text.bin, rdb_data.bin (tools/rom_vs_source.py), RDB.SYM.
Output: listing "address  bytes  label:  instruction" for reading; not yet re-assemblable.
"""
import os, sys
import capstone
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dri_sym

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXT = os.path.join(ROOT, 'private', 'extract')
SYM = os.path.join(ROOT, 'source', 'rebellion', 'Atari Jaguar Alien vs. Predator Source',
                   'MAIN', 'RDB.SYM')
TEXT_BASE, DATA_BASE = 0x8000, 0x20300

# modules without source (from ALN.RSP order + RDB.SYM), see docs/PORTING.md
MISSING = [
    ('hw_sound_files', 0x8C28, 0xC148),        # blitter, joypad, jaguar, objects, joyed, music, DSP, files, sprites
    ('gpu_lzw_r2c_menus', 0x1BBF0, 0x20198),   # GPU lzw/rgb2cry, MJP, fame, intro, lists, select, title, win
]

text = open(os.path.join(EXT, 'rdb_text.bin'), 'rb').read()
data = open(os.path.join(EXT, 'rdb_data.bin'), 'rb').read()
syms = dri_sym.load(SYM)
labels = {}
names = {}
for v, t, n in syms:
    names.setdefault(v, n)
    if t & 0x0700:
        labels.setdefault(v, []).append(n)


def mem(addr, n):
    if TEXT_BASE <= addr < TEXT_BASE + len(text):
        return text[addr - TEXT_BASE:addr - TEXT_BASE + n]
    if DATA_BASE <= addr < DATA_BASE + len(data):
        return data[addr - DATA_BASE:addr - DATA_BASE + n]
    return b''


def annotate(op):
    """Replace $xxxx absolute addresses that have a symbol by the name."""
    out = op
    for tok in set(w.strip('(),#.lw') for w in op.replace(',', ' ').split()):
        if tok.startswith('$'):
            try:
                v = int(tok[1:], 16)
            except ValueError:
                continue
            if v in names and v >= 0x100:
                out = out.replace(tok, f'{names[v]}', 1) if '#' not in op.split(tok)[0][-1:] \
                    else out
    return out


def disasm(start, end, f):
    md = capstone.Cs(capstone.CS_ARCH_M68K, capstone.CS_MODE_M68K_000 | capstone.CS_MODE_BIG_ENDIAN)
    pc = start
    while pc < end:
        for n in labels.get(pc, []):
            f.write(f'\n{n}:\n')
        code = mem(pc, end - pc)
        # stop at the next label so data between labels is re-synced
        nxt = min([a for a in labels if pc < a < end] + [end])
        ok = False
        for ins in md.disasm(code[:nxt - pc], pc):
            ok = True
            b = ins.bytes.hex()
            f.write(f'{ins.address:06X}  {b:<20} {ins.mnemonic:<8} {annotate(ins.op_str)}\n')
            pc = ins.address + ins.size
            if pc >= nxt:
                break
        if not ok or pc < nxt and not any(True for _ in []):
            # undecodable word: emit as data up to the next label or 2 bytes
            if pc < nxt:
                w = mem(pc, 2).hex()
                f.write(f'{pc:06X}  {w:<20} dc.w     ${w}\n')
                pc += 2


if __name__ == '__main__':
    if sys.argv[1] == '--missing':
        od = sys.argv[2]
        os.makedirs(od, exist_ok=True)
        for name, s, e in MISSING:
            with open(os.path.join(od, f'{s:05X}_{name}.lst'), 'w') as f:
                f.write(f'; {name} ${s:X}-${e:X} ({e - s} B), from cart .text, labels RDB.SYM\n')
                disasm(s, e, f)
            print(name, hex(s), hex(e))
    else:
        s, e = int(sys.argv[1], 16), int(sys.argv[2], 16)
        f = open(sys.argv[3], 'w') if len(sys.argv) > 3 else sys.stdout
        disasm(s, e, f)
