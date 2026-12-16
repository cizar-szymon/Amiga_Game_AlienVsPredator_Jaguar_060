"""8-bit picture of the cart (e.g. *_cmp, mhud) + CRY palette file -> PNG.
usage: python tools/pal8_view.py PIXELS PALETTE WIDTH OUT.png [--base N] [--scale N]
  --base: first CLUT index the palette is loaded at (HUD: 224); index 0 with --base > 0 = transparent (magenta)"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from PIL import Image
from cry import cry2rgb
a = sys.argv[1:]
opt = {}
for k in ('--base', '--scale'):
    if k in a:
        i = a.index(k); opt[k] = int(a[i + 1]); del a[i:i + 2]
base, scale = opt.get('--base', 0), opt.get('--scale', 2)
pix, pd, w = open(a[0], 'rb').read(), open(a[1], 'rb').read(), int(a[2])
pal = [(255, 0, 255)] * 256
for i in range(0, len(pd) - 1, 2):
    if base + i // 2 < 256:
        pal[base + i // 2] = cry2rgb((pd[i] << 8) | pd[i + 1])
if base:
    pal[0] = (255, 0, 255)
h = len(pix) // w
im = Image.new('RGB', (w, h)); im.putdata([pal[b] for b in pix[:w * h]])
im.resize((w * scale, h * scale), Image.NEAREST).save(a[3])
print(f'{w}x{h}')
