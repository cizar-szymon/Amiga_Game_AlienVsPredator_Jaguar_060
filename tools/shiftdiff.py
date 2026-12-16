"""Find where an object's section starts to be shifted against RDB.TXT/DTA (size difference).
usage: shiftdiff.py OBJ SECTION BASEHEX"""
import os, sys, difflib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import elf32
from capstone import Cs, CS_ARCH_M68K, CS_MODE_BIG_ENDIAN, CS_MODE_M68K_000
SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'source', 'rebellion',
                   'Atari Jaguar Alien vs. Predator Source', 'MAIN')
obj, sec, base = sys.argv[1], sys.argv[2], int(sys.argv[3], 16)
e = elf32.Elf(obj)
mine = e.section(sec)[0]
if sec == '.text':
    img, org = open(os.path.join(SRC, 'RDB.TXT'), 'rb').read(), 0x8000
else:
    img, org = open(os.path.join(SRC, 'RDB.DTA'), 'rb').read(), 0x20300
theirs = img[base - org: base - org + len(mine) + 64]
cs = Cs(CS_ARCH_M68K, CS_MODE_BIG_ENDIAN | CS_MODE_M68K_000)
def ins(b):
    return [(i.address, i.mnemonic) for i in cs.disasm(b, base)]
a, b = ins(mine), ins(theirs)
sm = difflib.SequenceMatcher(None, [m for _, m in a], [m for _, m in b], autojunk=False)
for tag, i1, i2, j1, j2 in sm.get_opcodes():
    if tag != 'equal':
        print(tag, 'mine', [f'{x:X} {m}' for x, m in a[i1:i2]][:6], 'orig', [f'{x:X} {m}' for x, m in b[j1:j2]][:6])
