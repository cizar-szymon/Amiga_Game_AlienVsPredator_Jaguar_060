"""JagPeg (JP80 / JP90 files of AvP's cart) decoder - reference version in Python.

Format (found 13.12.2026 by decoding, to be confirmed against the GPU decoder JAGPEG16/24):
  +0 word 1, +2 word 2 = colour (MCU 16x8: Y Cr Cb Y, chroma 2:1 horizontally) or 1 = colour without subsampling (MCU 8x8: Y Cr Cb),
  +4 width in 8x8 blocks, +6 height in blocks, then one bit stream (MSB first, no byte stuffing,
  no markers) of JPEG baseline blocks, all coded with the standard luminance Huffman tables
  (DC / AC, ITU T.81 Annex K); DC predicted per component.
  Checked against wall bulk1 unpacked by the game in BigPEmu RAM: mean error 2.4 / 255 per channel.
  Quantisation: DQ80 / DQ90 in .data of the game (pairs: natural index * 4, divisor) in zigzag order.
usage: python tools/jagpeg.py FILE OUT.png
"""
import math, os, struct, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DTA = os.path.join(ROOT, 'source', 'rebellion', 'Atari Jaguar Alien vs. Predator Source', 'MAIN', 'RDB.DTA')
DQ_ADDR = {'jp80': 0x2E298, 'jp90': 0x2E518, 60: 0x2DD98, 65: 0x2DED8, 70: 0x2E018, 75: 0x2E158,
           80: 0x2E298, 85: 0x2E3D8, 90: 0x2E518}

DC_BITS = [0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0]
DC_VAL = list(range(12))
AC_BITS = [0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d]
AC_VAL = bytes.fromhex(
    '01020300041105122131410613516107227114328191a1082342b1c11552d1f02433627282090a161718191a2526'
    '2728292a3435363738393a434445464748494a535455565758595a636465666768696a737475767778797a838485'
    '868788898a92939495969798999aa2a3a4a5a6a7a8a9aab2b3b4b5b6b7b8b9bac2c3c4c5c6c7c8c9cad2d3d4d5d6'
    'd7d8d9dae1e2e3e4e5e6e7e8e9eaf1f2f3f4f5f6f7f8f9fa')


def _table(bits, vals):
    t, code, k = {}, 0, 0
    for l in range(1, 17):
        for _ in range(bits[l - 1]):
            t[(l, code)] = vals[k]; k += 1; code += 1
        code <<= 1
    return t


DC, AC = _table(DC_BITS, DC_VAL), _table(AC_BITS, AC_VAL)


def dq_table(key):
    d = open(DTA, 'rb').read()
    o = DQ_ADDR[key] - 0x20300
    q = [0] * 64
    zz = []
    for k in range(64):
        pos, val = struct.unpack('>HH', d[o + 4 * k:o + 4 * k + 4])
        q[pos // 4] = val
        zz.append(pos // 4)
    return q, zz


class Bits:
    def __init__(self, d):
        self.d, self.p = d, 0

    def bit(self):
        b = (self.d[self.p >> 3] >> (7 - (self.p & 7))) & 1
        self.p += 1
        return b

    def get(self, n):
        v = 0
        for _ in range(n):
            v = (v << 1) | self.bit()
        return v


def huff(br, t):
    c = 0
    for l in range(1, 17):
        c = (c << 1) | br.bit()
        if (l, c) in t:
            return t[(l, c)]
    raise ValueError('bad Huffman code at bit %d' % br.p)


def extend(v, s):
    return v - (1 << s) + 1 if s and v < (1 << (s - 1)) else v


def read_block(br, zz):
    """coefficients in natural order (not dequantised), DC as difference"""
    c = [0] * 64
    s = huff(br, DC)
    c[0] = extend(br.get(s), s)
    k = 1
    while k < 64:
        rs = huff(br, AC)
        if rs == 0:
            break
        if rs == 0xF0:
            k += 16; continue
        k += rs >> 4
        s = rs & 15
        c[zz[k]] = extend(br.get(s), s)
        k += 1
    return c


COS = [[math.cos((2 * x + 1) * u * math.pi / 16) * (math.sqrt(0.5) if u == 0 else 1) for u in range(8)] for x in range(8)]


def idct(c):
    """separable float 8x8 IDCT (rows, then columns)"""
    tmp = [0.0] * 64
    for v in range(8):
        row = c[v * 8:v * 8 + 8]
        if not any(row):
            continue
        for x in range(8):
            cx = COS[x]
            tmp[v * 8 + x] = sum(cx[u] * row[u] for u in range(8) if row[u])
    out = [0.0] * 64
    for x in range(8):
        col = [tmp[v * 8 + x] for v in range(8)]
        for y in range(8):
            cy = COS[y]
            out[y * 8 + x] = sum(cy[v] * col[v] for v in range(8)) / 4
    return out


def _put(pl, w, px, bx, by, xs=1):
    for i in range(64):
        for dx in range(xs):
            pl[(by + i // 8) * w + bx + (i % 8) * xs + dx] = px[i]


def decode(data, kind):
    """-> (w, h, rgb list, bits used, bits total).
    planes 2: MCU 16x8 = blocks Y(left) Cr Cb Y(right), chroma halved horizontally, DC predicted per
    component; planes 1: MCU 8x8 = Y Cr Cb, full chroma (component order by analogy, to check).  width word = 8x8 blocks of the whole picture."""
    one, np_, bw, bh = struct.unpack('>HHHH', data[:8])
    q, zz = dq_table(kind)
    br = Bits(data[8:])
    w, h = bw * 8, bh * 8
    Y = [0.0] * (w * h); CR = [0.0] * (w * h); CB = [0.0] * (w * h)
    pred = [0, 0, 0]

    def blk(comp):
        c = read_block(br, zz)
        pred[comp] += c[0]
        c[0] = pred[comp]
        return idct([c[i] * q[i] for i in range(64)])

    if np_ == 2:
        for m in range((bw // 2) * bh):
            bx, by = (m % (bw // 2)) * 16, (m // (bw // 2)) * 8
            _put(Y, w, blk(0), bx, by)
            _put(CR, w, blk(1), bx, by, 2)
            _put(CB, w, blk(2), bx, by, 2)
            _put(Y, w, blk(0), bx + 8, by)
    else:
        for b in range(bw * bh):
            bx, by = (b % bw) * 8, (b // bw) * 8
            _put(Y, w, blk(0), bx, by)
            _put(CR, w, blk(1), bx, by)
            _put(CB, w, blk(2), bx, by)
    rgb = []
    for i in range(w * h):
        y, cr, cb = Y[i] + 128, CR[i], CB[i]
        rgb.append(tuple(max(0, min(255, math.floor(v))) for v in
                         (y + 1.402 * cr, y - 0.344136 * cb - 0.714136 * cr, y + 1.772 * cb)))
    return w, h, rgb, br.p, (len(data) - 8) * 8


if __name__ == '__main__':
    from PIL import Image
    d = open(sys.argv[1], 'rb').read()
    w, h, rgb, used, total = decode(d, sys.argv[1][-4:].lower())
    print(f'{w}x{h}, bits {used}/{total}')
    im = Image.new('RGB', (w, h)); im.putdata(rgb)
    im.resize((w * 2, h * 2), Image.NEAREST).save(sys.argv[2])
