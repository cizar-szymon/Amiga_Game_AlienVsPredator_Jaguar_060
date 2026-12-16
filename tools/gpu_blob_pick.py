"""Picks, for each GPU program of tools/gpu_blob_entries.txt, the first dump (jagpc JAGPC_DUMPALL=dir: goN.bin = RAM,
GPU RAM, TOM at GPU start N) that holds exactly that program, and prints the arguments for tools/gpu2c_blob.py.
usage: python tools/gpu_blob_pick.py DUMPDIR"""
import hashlib, os, sys

d = sys.argv[1]
files = sorted((f for f in os.listdir(d) if f.startswith('go') and f.endswith('.bin')), key=lambda f: int(f[2:-4]))
args = []
for line in open(os.path.join(os.path.dirname(__file__), 'gpu_blob_entries.txt')):
    if line.startswith('#') or not line.strip():
        continue
    name, ranges, sha, entries = line.split()
    rg = [tuple(int(x, 16) for x in r.split(':')) for r in ranges.split('+')]
    for f in files:
        g = open(os.path.join(d, f), 'rb').read()[0x200000:0x201000]
        if hashlib.sha256(b''.join(g[a:a + n] for a, n in rg)).hexdigest() == sha:
            args.append('%s=%s:%s' % (name, os.path.join(d, f), entries))
            break
    else:
        sys.exit('GPU program %s not found in %s (another ROM, or the game did not get that far)' % (name, d))
print(' '.join(args))
