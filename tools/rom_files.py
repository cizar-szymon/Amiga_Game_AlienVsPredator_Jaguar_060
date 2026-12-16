"""Extract the cart's file lists (rom_file, aaf_file) to private/assets/.

Each list entry: 4-byte type (JP80, JP90, GZIP, NONE), u32 length, data padded to 4.
GZIP is unpacked (zlib); JP80/JP90 (JagPeg) and NONE are written as they are.
Names: recon/files/filesym.inc + wallsyms.inc (numbers of rom_file), else the number.
usage: python tools/rom_files.py [ROM]       -> private/assets/{rom,aaf}/NNN_name.TYPE, index.txt
"""
import os, re, struct, sys, zlib
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROM = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'private', 'rom', 'Alien vs Predator (World).j64')
OUT = os.path.join(ROOT, 'private', 'assets')
r = open(ROM, 'rb').read()


def L(a):
    return struct.unpack('>I', r[a - 0x800000:a - 0x800000 + 4])[0]


def names():
    n = {}
    for f in ('filesym.inc', 'wallsyms.inc'):
        for m in re.finditer(r'^(\w+)\s+equ\s+\$([0-9A-F]+)', open(os.path.join(ROOT, 'recon', 'files', f)).read(), re.M):
            n.setdefault(int(m.group(2), 16), m.group(1))
    return n


def walk(ptr):
    a = L(ptr)
    out = []
    while L(a):
        typ, ln = r[a - 0x800000:a - 0x800000 + 4].decode('latin-1'), L(a + 4)
        out.append((a, typ, ln, r[a + 8 - 0x800000:a + 8 + ln - 0x800000]))
        a += 8 + ((ln + 3) & ~3)
    return out, a


def main():
    nm = names()
    for lst, ptr in (('rom', 0x815C0C), ('aaf', 0x815C08)):
        d = os.path.join(OUT, lst)
        os.makedirs(d, exist_ok=True)
        files, end = walk(ptr)
        idx = [f'# {lst}_file list at ${L(ptr):X}..${end:X}: {len(files)} files', '# num addr type packed unpacked name']
        for i, (a, typ, ln, data) in enumerate(files):
            if typ == 'GZIP':
                data = zlib.decompress(data, 16 + zlib.MAX_WBITS)
            name = nm.get(i, '') if lst == 'rom' else ''
            fn = f'{i:03d}' + (f'_{name}' if name else '') + '.' + typ.lower()
            open(os.path.join(d, fn), 'wb').write(data)
            idx.append(f'{i:3d} ${a:06X} {typ} {ln:7d} {len(data):7d} {name}')
        open(os.path.join(d, 'index.txt'), 'w').write('\n'.join(idx) + '\n')
        print(lst, len(files), 'files ->', d)


main()
