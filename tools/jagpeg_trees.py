"""Dump the Huffman decode trees of DEHUFF ($8010-$8580 in RDB.TXT): nodes are two longs,
an address ($8000..$8580) = child, anything else = leaf value."""
import os, struct, sys
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
t = open(os.path.join(ROOT, 'source', 'rebellion', 'Atari Jaguar Alien vs. Predator Source', 'MAIN', 'RDB.TXT'), 'rb').read()
L = lambda a: struct.unpack('>I', t[a - 0x8000:a - 0x8000 + 4])[0]
isptr = lambda v: 0x8010 <= v < 0x8580


def leaves(a, code=''):
    out = []
    for bit in (0, 1):
        v = L(a + 4 * bit)
        if isptr(v):
            out += leaves(v, code + str(bit))
        else:
            out.append((code + str(bit), v))
    return out


used = set()


def mark(a):
    used.update((a, a + 4))
    for bit in (0, 1):
        v = L(a + 4 * bit)
        if isptr(v):
            mark(v)


roots, a = [], 0x8010
while a < 0x8580:
    if a in used:
        a += 4; continue
    roots.append(a); mark(a)
print('roots', [hex(r) for r in roots], 'unused words', len([x for x in range(0x8010, 0x8580, 4) if x not in used]))
for r in roots:
    lv = leaves(r)
    print(f'root ${r:X}: {len(lv)} leaves; by length:',
          {n: sum(1 for c, _ in lv if len(c) == n) for n in range(1, 17) if any(len(c) == n for c, _ in lv)})
    print('   ', ' '.join(f'{v:02X}' if v != 0xFFFFFFFF else '--' for c, v in sorted(lv, key=lambda x: (len(x[0]), x[0])))[:120])
