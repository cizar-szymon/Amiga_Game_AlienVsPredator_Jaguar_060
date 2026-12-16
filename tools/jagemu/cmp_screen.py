"""Compare a CRY16 320x228 screen in two RAM images; PNG: A | B | difference.
usage: python tools/jagemu/cmp_screen.py RAM_A ADDR_A RAM_B ADDR_B OUT.png"""
import os, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from PIL import Image
from cry import cry2rgb
W, H = 320, 228
ra, aa, rb, ab, out = open(sys.argv[1], 'rb').read(), int(sys.argv[2], 16), open(sys.argv[3], 'rb').read(), int(sys.argv[4], 16), sys.argv[5]
def words(r, a): return [(r[a + 2 * i] << 8) | r[a + 2 * i + 1] for i in range(W * H)]
A, B = words(ra, aa), words(rb, ab)
diff = [i for i in range(W * H) if A[i] != B[i]]
print(f'{len(diff)} of {W*H} pixels differ ({100*len(diff)/(W*H):.2f}%)')
rows = sorted({i // W for i in diff})
if rows: print('rows with differences:', rows[0], '..', rows[-1], f'({len(rows)} rows)')
im = Image.new('RGB', (W * 3, H))
im.putdata([0] * 0)
ia = Image.new('RGB', (W, H)); ia.putdata([cry2rgb(v) for v in A])
ib = Image.new('RGB', (W, H)); ib.putdata([cry2rgb(v) for v in B])
d = set(diff)
idf = Image.new('RGB', (W, H)); idf.putdata([(255, 0, 0) if i in d else (40, 40, 40) for i in range(W * H)])
im.paste(ia, (0, 0)); im.paste(ib, (W, 0)); im.paste(idf, (2 * W, 0))
im.resize((W * 6, H * 2), Image.NEAREST).save(out)
