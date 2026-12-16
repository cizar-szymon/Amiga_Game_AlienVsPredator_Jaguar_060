"""Random views for the Amiga renderer self-test (gpubench VIEWS): same choice as tools/test_maze.py.
usage: python tools/make_views.py N OUT [--dump RAM.bin] [--seed S]
OUT: N records of 5 big-endian longs: x, y, angle, sin, cos (written to GPUBUF $7FB0/$7FB4/$7FB8/$7FA8/$7FAC)."""
import math, random, struct, sys, os
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
a = sys.argv[1:]
n, out = int(a[0]), a[1]
dump = a[a.index('--dump') + 1] if '--dump' in a else os.path.join(ROOT, 'private', 'bigpemu', 'marine1', 'avp_ram_stand.bin')
rnd = random.Random(int(a[a.index('--seed') + 1]) if '--seed' in a else 1)
base = open(dump, 'rb').read()
be = lambda o: struct.unpack('>I', base[o:o + 4])[0]
mw, mh = be(0x2F1C0), be(0x2F1C4)
with open(out, 'wb') as f:
    for k in range(n):
        while True:
            cx, cy = rnd.randrange(mw), rnd.randrange(mh)
            if base[0x4FC00 + (cy * mw + cx) * 8 + 5]: break
        x = (cx << 16) | rnd.randrange(0x2000, 0xE000)
        y = (cy << 16) | rnd.randrange(0x2000, 0xE000)
        ang = rnd.randrange(0, 1 << 32) & 0xFFFF0000
        t = (ang >> 16) / 65536 * 2 * math.pi
        sn, cs = int(round(math.sin(t) * 32767)) & 0xFFFFFFFF, int(round(math.cos(t) * 32767)) & 0xFFFFFFFF
        f.write(struct.pack('>5I', x, y, ang, sn, cs))
print(n, 'views ->', out)
