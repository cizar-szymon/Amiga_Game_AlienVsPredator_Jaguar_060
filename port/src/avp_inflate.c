/* Native replacement for the cart's gunzip ($803112: 68k inflate_block + GPU inflate_codes, ~30 M GPU
 * instructions at boot). Inflate (RFC 1951) of the gzip member at [$7FF4] (10-byte header skipped, as the
 * cart does) to [$7FF8]; afterwards, as the cart: $7FF8 = end of the output, $7FFC = length,
 * $7FF4 = see AVP_GZ_INPTR, return 0 (ISIZE matches) or 6.
 * No big stack buffers (the Amiga version runs on the game stack): state in static memory.
 * Output into the Jaguar RAM; distances point back into the output (no window needed). */
#include <string.h>
#include "avp_inflate.h"

#define MAXBITS 15
#define MAXLCODES 286
#define MAXDCODES 30
#define FIXLCODES 288

#define FASTB 9
typedef struct { short count[MAXBITS + 1]; short symbol[FIXLCODES]; unsigned short fast[1 << FASTB]; } Huff;   /* fast: symbol << 4 | length, 0 = longer code */

static struct {
	const u8 *in; u32 inlen, inpos;
	u8 *out; u32 outpos, outmax;
	u32 bitbuf; int bitcnt;
	int err;
	Huff lencode, distcode;
	short lengths[MAXLCODES + MAXDCODES];
} S;

static int bits(int need)
{
	u32 val = S.bitbuf;
	while (S.bitcnt < need) {
		if (S.inpos >= S.inlen) { S.err = 1; return 0; }
		val |= (u32)S.in[S.inpos++] << S.bitcnt;
		S.bitcnt += 8;
	}
	S.bitbuf = val >> need;
	S.bitcnt -= need;
	return (int)(val & ((1u << need) - 1));
}

static int decode(const Huff *h)
{
	int len, code = 0, first = 0, index = 0, count;
	if (S.bitcnt < FASTB)                              /* look ahead; whole unused bytes are given back at the end */
		while (S.bitcnt <= 24 && S.inpos < S.inlen) { S.bitbuf |= (u32)S.in[S.inpos++] << S.bitcnt; S.bitcnt += 8; }
	if (S.bitcnt >= FASTB) {
		unsigned e = h->fast[S.bitbuf & ((1u << FASTB) - 1)];
		if (e) { S.bitbuf >>= e & 15; S.bitcnt -= (int)(e & 15); return (int)(e >> 4); }
	}
	for (len = 1; len <= MAXBITS; len++) {
		code |= bits(1);
		if (S.err) return -1;
		count = h->count[len];
		if (code - count < first) return h->symbol[index + (code - first)];
		index += count;
		first += count;
		first <<= 1;
		code <<= 1;
	}
	S.err = 2;
	return -1;
}

static int construct(Huff *h, const short *length, int n)
{
	int symbol, len, left;
	short offs[MAXBITS + 1];
	for (len = 0; len <= MAXBITS; len++) h->count[len] = 0;
	for (symbol = 0; symbol < n; symbol++) h->count[length[symbol]]++;
	memset(h->fast, 0, sizeof h->fast);
	if (h->count[0] == n) return 0;
	left = 1;
	for (len = 1; len <= MAXBITS; len++) { left <<= 1; left -= h->count[len]; if (left < 0) return left; }
	offs[1] = 0;
	for (len = 1; len < MAXBITS; len++) offs[len + 1] = (short)(offs[len] + h->count[len]);
	for (symbol = 0; symbol < n; symbol++) if (length[symbol] != 0) h->symbol[offs[length[symbol]]++] = (short)symbol;
	{   /* table for codes up to FASTB bits (canonical codes, bit-reversed as they come in the stream) */
		int code = 0, k, i = 0;
		for (len = 1; len <= FASTB; len++) {
			for (k = 0; k < h->count[len]; k++, i++, code++) {
				int rev = 0, b, sym = h->symbol[i];
				for (b = 0; b < len; b++) rev |= ((code >> b) & 1) << (len - 1 - b);
				for (b = rev; b < (1 << FASTB); b += 1 << len) h->fast[b] = (unsigned short)(sym << 4 | len);
			}
			code <<= 1;
		}
	}
	return left;
}

static const short lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const short lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const short dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const short dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

static int codes(void)
{
	int symbol, len;
	u32 dist;
	do {
		symbol = decode(&S.lencode);
		if (symbol < 0) return 10;
		if (symbol < 256) {
			if (S.outpos >= S.outmax) return 11;
			S.out[S.outpos++] = (u8)symbol;
		} else if (symbol > 256) {
			symbol -= 257;
			if (symbol >= 29) return 12;
			len = lbase[symbol] + bits(lext[symbol]);
			symbol = decode(&S.distcode);
			if (symbol < 0) return 13;
			dist = (u32)(dbase[symbol] + bits(dext[symbol]));
			if (dist > S.outpos) return 14;
			if (S.outpos + (u32)len > S.outmax) return 15;
			{
				u8 *d = S.out + S.outpos, *s = d - dist;
				S.outpos += (u32)len;
				while (len--) *d++ = *s++;
			}
		}
		if (S.err) return 16;
	} while (symbol != 256);
	return 0;
}

static int fixed(void)
{
	int symbol;
	for (symbol = 0; symbol < 144; symbol++) S.lengths[symbol] = 8;
	for (; symbol < 256; symbol++) S.lengths[symbol] = 9;
	for (; symbol < 280; symbol++) S.lengths[symbol] = 7;
	for (; symbol < FIXLCODES; symbol++) S.lengths[symbol] = 8;
	construct(&S.lencode, S.lengths, FIXLCODES);
	for (symbol = 0; symbol < MAXDCODES; symbol++) S.lengths[symbol] = 5;
	construct(&S.distcode, S.lengths, MAXDCODES);
	return codes();
}

static int dynamic(void)
{
	static const short order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
	int nlen, ndist, ncode, index, err;
	nlen = bits(5) + 257; ndist = bits(5) + 1; ncode = bits(4) + 4;
	if (S.err || nlen > MAXLCODES || ndist > MAXDCODES) return 20;
	for (index = 0; index < ncode; index++) S.lengths[order[index]] = (short)bits(3);
	for (; index < 19; index++) S.lengths[order[index]] = 0;
	if (construct(&S.lencode, S.lengths, 19) != 0) return 21;
	index = 0;
	while (index < nlen + ndist) {
		int symbol = decode(&S.lencode), len;
		if (symbol < 0) return 22;
		if (symbol < 16) S.lengths[index++] = (short)symbol;
		else {
			len = 0;
			if (symbol == 16) { if (index == 0) return 23; len = S.lengths[index - 1]; symbol = 3 + bits(2); }
			else if (symbol == 17) symbol = 3 + bits(3);
			else symbol = 11 + bits(7);
			if (index + symbol > nlen + ndist) return 24;
			while (symbol--) S.lengths[index++] = (short)len;
		}
	}
	if (S.lengths[256] == 0) return 25;
	err = construct(&S.lencode, S.lengths, nlen);
	if (err && (err < 0 || nlen != S.lencode.count[0] + S.lencode.count[1])) return 26;
	err = construct(&S.distcode, S.lengths + nlen, ndist);
	if (err && (err < 0 || ndist != S.distcode.count[0] + S.distcode.count[1])) return 27;
	return codes();
}

static u32 rd32be(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static void wr32be(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }

u32 avp_gz_last_err, avp_gz_last_in;

int avp_gunzip(u8 *ram, const u8 *rom, u32 romsize)
{
	u32 src = rd32be(ram + 0x7FF4) + 10, srcl = src, dst = rd32be(ram + 0x7FF8) & 0x1FFFFF;
	int last, type, err = 0;
	if (jag_rom_c00 && src >= 0xC00000 && src < 0xC01000) src -= 0xC00000 - 0xBFD000;   /* Amiga: ROM tail moved off the CIA page */
	if (src >= 0x800000 && src - 0x800000 < romsize) { S.in = rom + (src - 0x800000); S.inlen = romsize - (src - 0x800000); }
	else if ((src & 0xFFFFFF) < 0x400000) { S.in = ram + (src & 0x1FFFFF); S.inlen = 0x200000 - (src & 0x1FFFFF); }
	else { avp_gz_last_err = 99; return 6; }
	S.inpos = 0; S.bitbuf = 0; S.bitcnt = 0; S.err = 0;
	S.out = ram + dst; S.outpos = 0; S.outmax = 0x200000 - dst;
	do {
		last = bits(1);
		type = bits(2);
		if (S.err) { err = 30; break; }
		if (type == 0) {
			u32 len;
			S.inpos -= (u32)(S.bitcnt >> 3);
			S.bitbuf = 0; S.bitcnt = 0;
			if (S.inpos + 4 > S.inlen) { err = 31; break; }
			len = S.in[S.inpos] | (S.in[S.inpos + 1] << 8);
			if ((len ^ 0xFFFF) != (u32)(S.in[S.inpos + 2] | (S.in[S.inpos + 3] << 8))) { err = 32; break; }
			S.inpos += 4;
			if (S.inpos + len > S.inlen || S.outpos + len > S.outmax) { err = 33; break; }
			memcpy(S.out + S.outpos, S.in + S.inpos, len);
			S.inpos += len; S.outpos += len;
		} else if (type == 1) err = fixed();
		else if (type == 2) err = dynamic();
		else err = 34;
	} while (!err && !last);
	S.inpos -= (u32)(S.bitcnt >> 3);                     /* look-ahead bytes not used */
	avp_gz_last_err = (u32)err;
	avp_gz_last_in = S.inpos;
	{
		u32 inend = srcl + S.inpos;                          /* first byte after the deflate stream (trailer: CRC32, ISIZE) */
		u32 isize = S.in[S.inpos + 4] | (S.in[S.inpos + 5] << 8) | ((u32)S.in[S.inpos + 6] << 16) | ((u32)S.in[S.inpos + 7] << 24);
		wr32be(ram + 0x7FF8, rd32be(ram + 0x7FF8) + S.outpos);
		wr32be(ram + 0x7FFC, S.outpos);
		wr32be(ram + 0x7FF4, inend + AVP_GZ_INPTR);
		if (err) return 6;
		return isize == S.outpos ? 0 : 6;
	}
}
