"""Differential test of the C maze renderer against the original GPU code (tools/jagemu/gpusim).

For N random views (position inside the map, any angle) a copy of the RAM dump gets the view in GPUBUF,
gpusim draws the reference, build/port/maze_test draws the C version, the frames must be identical.
usage: python tools/test_maze.py STAGE [N] [--dump RAM.bin] [--seed S] [--keep] [--save K] [--args "gpu_test options"]
  --save K: copy the RAM image of view K to private/build/mtest/viewK.bin
  STAGE: ceiling (C DrawCeiling vs gpusim stopped after DrawCeiling) | gpu (whole frame: GPU code translated to C,
         build/port/gpu_test, vs gpusim)
"""
import math, os, random, struct, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROM = os.path.join(ROOT, 'private', 'rom', 'Alien vs Predator (World).j64')
GPUSIM = os.path.join(ROOT, 'tools', 'jagemu', 'gpusim.exe')
TEST = os.path.join(ROOT, 'build', 'port', 'maze_test.exe')
TMP = os.path.join(ROOT, 'private', 'build', 'mtest')
STOP = {'ceiling': ['-stopat', '0xF03060'], 'gpu': []}
GPUTEST = os.path.join(ROOT, 'build', 'port', 'gpu_test.exe')


def be(d, a): return struct.unpack('>I', d[a:a + 4])[0]


def main():
    a = sys.argv[1:]
    stage = a[0]
    n = int(a[1]) if len(a) > 1 and a[1].isdigit() else 20
    dump = os.path.join(ROOT, 'private', 'bigpemu', 'marine1', 'avp_ram_stand.bin')
    seed = 1
    if '--dump' in a: dump = a[a.index('--dump') + 1]
    if '--seed' in a: seed = int(a[a.index('--seed') + 1])
    rnd = random.Random(seed)
    os.makedirs(TMP, exist_ok=True)
    base = bytearray(open(dump, 'rb').read())
    mw, mh = be(base, 0x2F1C0), be(base, 0x2F1C4)
    maze = 0x4FC00
    bad = 0
    for k in range(n):
        # a random open cell: floor byte != 0 (inside the level)
        while True:
            cx, cy = rnd.randrange(mw), rnd.randrange(mh)
            if base[maze + (cy * mw + cx) * 8 + 5]:
                break
        x = (cx << 16) | rnd.randrange(0x2000, 0xE000)
        y = (cy << 16) | rnd.randrange(0x2000, 0xE000)
        ang = rnd.randrange(0, 1 << 32) & 0xFFFF0000
        t = (ang >> 16) / 65536 * 2 * math.pi
        sn, cs = int(round(math.sin(t) * 32767)) & 0xFFFFFFFF, int(round(math.cos(t) * 32767)) & 0xFFFFFFFF
        d = bytearray(base)
        for off, val in ((0x30, x), (0x34, y), (0x38, ang), (0x28, sn), (0x2C, cs)):
            d[0x7F80 + off:0x7F84 + off] = struct.pack('>I', val)
        dp = os.path.join(TMP, 'dump.bin'); open(dp, 'wb').write(d)
        ref = os.path.join(TMP, 'ref.bin')
        g5, g6 = be(d, 0x7F94), be(d, 0x7F98)
        cmd = [GPUSIM, dp, ref, '-rom', ROM, '-base', hex(be(d, 0x7F60)), '0x220', '-poke', '0x7F94', hex(mw), '-poke', '0x7F98', hex(mh),
               '-init', '0xF031A2', '-poke', '0x7F94', hex(g5), '-poke', '0x7F98', hex(g6)] + STOP[stage] + ['-run', '0xF03000']
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode:
            print(f'{k}: gpusim failed: {r.stderr.strip()}'); bad += 1; continue
        if stage == 'gpu':
            extra = a[a.index('--args') + 1].split() if '--args' in a else []
            r = subprocess.run([GPUTEST, dp, ROM, ref, '%X' % be(d, 0x7FBC)] + extra, capture_output=True, text=True)
        else:
            r = subprocess.run([TEST, dp, ROM, ref, stage, '-out', os.path.join(TMP, 'c.bin')], capture_output=True, text=True)
        ok = r.returncode == 0
        if '--save' in a and k == int(a[a.index('--save') + 1]):
            import shutil; shutil.copy(dp, os.path.join(TMP, f'view{k}.bin'))
        print(f'{k:3}: x {x:08X} y {y:08X} ang {ang:08X}  {(r.stdout + r.stderr).strip()}')
        if not ok:
            bad += 1
            if '--keep' in a:
                os.replace(dp, os.path.join(TMP, f'fail{k}.bin')); os.replace(ref, os.path.join(TMP, f'fail{k}_ref.bin'))
    print(f'{stage}: {n - bad} of {n} views identical')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
