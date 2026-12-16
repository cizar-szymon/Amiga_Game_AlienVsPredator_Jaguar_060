"""Compare the AvP Jaguar cartridge ROM with Rebellion's build outputs.

The cart boots a small loader (ROM.TXT at $802000) that inflates two gzip
streams (rdbtxt.z = .text, rdbdta.z = .data) into RAM at $8000.  Rebellion's
source tree contains the linked RDB.TXT / RDB.DTA of a build from 9.9.1994,
so we can compare them with what the retail cart unpacks.

usage: python tools/rom_vs_source.py [ROM] [OUTDIR]
"""
import os, sys, zlib, hashlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'source', 'rebellion',
                   'Atari Jaguar Alien vs. Predator Source', 'MAIN')
rom_path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
    ROOT, 'private', 'rom', 'Alien vs Predator (World).j64')
out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, 'private', 'extract')
os.makedirs(out, exist_ok=True)

rom = open(rom_path, 'rb').read()
BASE = 0x800000


def gunzip_at(off):
    d = zlib.decompressobj(16 + zlib.MAX_WBITS)
    data = d.decompress(rom[off:])
    used = len(rom) - off - len(d.unused_data)
    return data, used


def diff(name, a, b, maxshow=12):
    n = min(len(a), len(b))
    nd = sum(1 for i in range(n) if a[i] != b[i])
    print(f'  {name}: cart {len(a)} B, source {len(b)} B, '
          f'{nd} differing bytes in common part')
    shown = 0
    i = 0
    while i < n and shown < maxshow:
        if a[i] != b[i]:
            j = i
            while j < n and a[j] != b[j]:
                j += 1
            print(f'    +{i:05X}..{j:05X}: cart {a[i:j][:16].hex()} src {b[i:j][:16].hex()}')
            shown += 1
            i = j
        else:
            i += 1
    return nd


print('ROM', os.path.basename(rom_path), len(rom), 'B, sha256',
      hashlib.sha256(rom).hexdigest())

loader = open(os.path.join(SRC, 'ROM.TXT'), 'rb').read()
diff('loader ROM.TXT @ $802000', rom[0x2000:0x2000 + len(loader)], loader)

# the loader's .data starts after .text; find the two gzip streams
starts = []
off = 0x2000
while len(starts) < 2:
    off = rom.index(b'\x1f\x8b\x08', off)
    starts.append(off)
    _, used = gunzip_at(off)
    off += used

names = ['text', 'data']
srcfiles = ['RDB.TXT', 'RDB.DTA']
for nm, so, sf in zip(names, starts, srcfiles):
    data, used = gunzip_at(so)
    open(os.path.join(out, f'rdb_{nm}.bin'), 'wb').write(data)
    print(f'gzip .{nm} at ROM ${BASE + so:06X} (file 0x{so:X}), {used} B packed -> {len(data)} B')
    diff(f'.{nm} vs {sf}', data, open(os.path.join(SRC, sf), 'rb').read())

end = starts[1] + gunzip_at(starts[1])[1]
print(f'loader+code end at ROM ${BASE + end:06X}; rest of cart = data files '
      f'(0x{end:X}..0x{len(rom):X}, {len(rom) - end} B)')
tail = rom.rstrip(b'\xff')
print(f'last non-FF byte at file 0x{len(tail) - 1:X}')
