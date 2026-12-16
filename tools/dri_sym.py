"""Read DRI/Alcyon symbol tables (RDB.SYM, ROM.SYM) of the AvP Jaguar build.

Format: 36-byte header ($601B, sizes, long at +14 = symbol table size, then
text/data/bss start addresses),
then 14-byte entries: 8-byte name, u16 type, u32 value (big endian).

usage: python tools/dri_sym.py SYMFILE [ADDR ...]   (hex addresses: nearest symbol)
       python tools/dri_sym.py SYMFILE --dump > list.txt
"""
import struct, sys


def load(path):
    d = open(path, 'rb').read()
    assert d[:2] == b'\x60\x1b', 'not a DRI file'
    ssize = struct.unpack('>I', d[14:18])[0]
    syms = []
    for o in range(36, 36 + ssize, 14):
        name = d[o:o + 8].rstrip(b'\0').decode('latin-1')
        typ, val = struct.unpack('>HI', d[o + 8:o + 14])
        syms.append((val, typ, name))
    return syms


def kind(t):
    k = []
    if t & 0x0200: k.append('text')
    if t & 0x0400: k.append('data')
    if t & 0x0100: k.append('bss')
    if t & 0x4000: k.append('equ')
    if t & 0x2000: k.append('glob')
    return ','.join(k) or hex(t)


if __name__ == '__main__':
    syms = load(sys.argv[1])
    if len(sys.argv) > 2 and sys.argv[2] == '--dump':
        for v, t, n in sorted(syms):
            print(f'{v:08X} {kind(t):14} {n}')
        sys.exit()
    code = sorted(s for s in syms if s[1] & 0x0700)
    for a in sys.argv[2:]:
        a = int(a, 16)
        best = None
        for s in code:
            if s[0] <= a:
                best = s
        print(f'{a:06X}: {best[2]}+{a - best[0]:X} ({kind(best[1])})' if best else f'{a:06X}: ?')
