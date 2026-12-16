"""Show a CRY16 image (default 320x228) from a Jaguar RAM dump or any file as PNG (colour).
usage: python tools/cry_view.py FILE ADDRHEX OUT.png [W H] [--scale N]"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from PIL import Image
from cry import cry2rgb
args = sys.argv[1:]
scale = 2
if '--scale' in args:
    k = args.index('--scale'); scale = int(args[k + 1]); del args[k:k + 2]
ram = open(args[0], 'rb').read()
a = int(args[1], 16)
w, h = (int(args[3]), int(args[4])) if len(args) > 4 else (320, 228)
lut = {}
px = []
for i in range(w * h):
    v = (ram[a + 2 * i] << 8) | ram[a + 2 * i + 1]
    if v not in lut:
        lut[v] = cry2rgb(v)
    px.append(lut[v])
img = Image.new('RGB', (w, h))
img.putdata(px)
img.resize((w * scale, h * scale), Image.NEAREST).save(args[2])
