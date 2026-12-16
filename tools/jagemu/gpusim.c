/* gpusim - Jaguar GPU (JRISC "Tom") + blitter emulator, reference renderer for the AvP maze code.
 *
 * Runs the original GPU code of the game (base code + overlays, as found in a BigPEmu RAM dump)
 * and writes the frame it draws.  Development tool only (not part of the port).
 *
 *   gpusim RAM.bin OUT.bin [options]
 *     -init ADDR      run from ADDR (InitMaze) until the GPU stops itself
 *     -run ADDR       run from ADDR (DrawScreen); options are executed in the order given
 *     -base SRC LEN   copy LEN bytes from main RAM SRC to GPU RAM $F03000 first (base code)
 *     -rom FILE.j64   cartridge image mapped at $800000
 *     -poke ADDR VAL  write a long to main RAM before running (repeatable)
 *     -stopat ADDR    end the run when the GPU reaches ADDR (e.g. $F03060: after DrawCeiling)
 *     -trace          print every instruction;  -blits: print every blit
 *     -dis ADDR N     disassemble N words of main RAM at ADDR and exit
 *   OUT.bin = the whole 2 MB main RAM after the run.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

typedef uint32_t u32;
typedef int32_t s32;
typedef uint16_t u16;
typedef uint8_t u8;
typedef int16_t s16;
typedef int8_t s8;

#define RAM_SIZE 0x200000
static u8 ram[RAM_SIZE];
static u8 *rom; static u32 rom_size;   /* cartridge at $800000 */
static u8 gram[0x1000];            /* GPU local RAM $F03000-$F03FFF */
static u32 bank[2][32];
static u32 *R;                     /* current bank */
static u32 *A;                     /* alternate bank */
static u32 gflags, pc, acc, remain, divctrl, hidata;
static int fz, fn, fc;
static int running, trace, trace_blits;
static u32 watch_addr = 0xFFFFFFFF;
static int trace_div0;
static u32 stop_at = 0xFFFFFFFF;
static long icount, nblits, ndiv0;

static u32 blit[0x40];             /* $F02200.. longs */

static void die(const char *m, u32 v) { fprintf(stderr, "gpusim: %s %08X (pc %08X)\n", m, v, pc); exit(1); }

/* ---- memory ---------------------------------------------------------------- */
static int is_gram(u32 a) { a &= 0xFFFFFF; return (a >= 0xF03000 && a < 0xF04000) || (a >= 0xF0B000 && a < 0xF0C000); }
static u8 *gptr(u32 a) { return &gram[(a & 0xFFF)]; }

static u32 rd32(u32 a);
static void wr32(u32 a, u32 v);

static u8 rd8(u32 a)
{
	a &= 0xFFFFFF;
	if (a < 0x400000) a &= RAM_SIZE - 1;   /* 2 MB DRAM mirrored in the 4 MB space */
	if (a < RAM_SIZE) return ram[a];
	if (is_gram(a)) return *gptr(a);
	if (a >= 0x800000 && a - 0x800000 < rom_size) return rom[a - 0x800000];
	die("read8", a); return 0;
}
static u16 rd16(u32 a)
{
	a &= 0xFFFFFE;
	if (a < 0x400000) a &= RAM_SIZE - 1;
	if (a < RAM_SIZE) return (u16)((ram[a] << 8) | ram[a + 1]);
	if (is_gram(a)) { u8 *p = gptr(a); return (u16)((p[0] << 8) | p[1]); }
	if (a >= 0x800000 && a - 0x800000 < rom_size) return (u16)((rom[a - 0x800000] << 8) | rom[a - 0x7FFFFF]);
	die("read16", a); return 0;
}
static void wr8(u32 a, u8 v)
{
	a &= 0xFFFFFF;
	if (a < RAM_SIZE) { ram[a] = v; return; }
	if (is_gram(a)) { *gptr(a) = v; return; }
	die("write8", a);
}
static void wr16(u32 a, u16 v)
{
	a &= 0xFFFFFE;
	if (a < RAM_SIZE) { ram[a] = (u8)(v >> 8); ram[a + 1] = (u8)v; return; }
	if (is_gram(a)) { u8 *p = gptr(a); p[0] = (u8)(v >> 8); p[1] = (u8)v; return; }
	die("write16", a);
}
static u32 rdram32(u32 a) { return ((u32)ram[a] << 24) | ((u32)ram[a + 1] << 16) | ((u32)ram[a + 2] << 8) | ram[a + 3]; }

static void do_blit(u32 cmd);

static u32 rd32(u32 a)
{
	a &= 0xFFFFFC;
	if (a < RAM_SIZE) return rdram32(a);
	if (is_gram(a)) { u8 *p = gptr(a); return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
	if (a >= 0x800000 && a - 0x800000 < rom_size) { u8 *p = rom + (a - 0x800000); return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
	if (a == 0xF02100) return (gflags & ~7u) | (fz ? 1 : 0) | (fc ? 2 : 0) | (fn ? 4 : 0);
	if (a == 0xF02114) return running ? 1 : 0;
	if (a == 0xF0211C) return remain;
	if (a == 0xF02238) return 1;                       /* blitter idle */
	if (a == 0xF02204) return blit[3];             /* read port of A1_PIXEL (MAZE2.GAS: "A1_PIXEL is in fact read at A1_FLAGS") */
	if (a >= 0xF02200 && a < 0xF02300) return blit[(a - 0xF02200) >> 2];
	die("read32", a); return 0;
}
static void set_flags_reg(u32 v)
{
	gflags = v;
	fz = v & 1; fc = (v >> 1) & 1; fn = (v >> 2) & 1;
	R = bank[(v >> 14) & 1]; A = bank[((v >> 14) & 1) ^ 1];
}
static void wr32(u32 a, u32 v)
{
	a &= 0xFFFFFC;
	if (a < RAM_SIZE) { ram[a] = (u8)(v >> 24); ram[a + 1] = (u8)(v >> 16); ram[a + 2] = (u8)(v >> 8); ram[a + 3] = (u8)v; return; }
	if (is_gram(a)) { u8 *p = gptr(a); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; return; }
	switch (a) {
	case 0xF02100: set_flags_reg(v); return;
	case 0xF02104: case 0xF02108: case 0xF0210C: return;  /* matrix, endian */
	case 0xF02110: pc = v; return;
	case 0xF02114: if (!(v & 1)) running = 0; return;
	case 0xF02118: hidata = v; return;
	case 0xF0211C: divctrl = v; return;
	}
	if (a >= 0xF02200 && a < 0xF02300) {
		blit[(a - 0xF02200) >> 2] = v;
		if (a == 0xF02238) do_blit(v);
		return;
	}
	if (a >= 0xF00000 && a < 0xF02100) return;           /* video / OP registers: ignore */
	die("write32", a);
}

/* ---- blitter ------------------------------------------------------------------- */
typedef struct { u32 base, flags; s32 x, y; u32 fx, fy; } Ptr;

static int bl_width(u32 flags) { u32 w = (flags >> 9) & 0x3F; return (int)(((4 + (w & 3)) << (w >> 2)) >> 2); }
static int bl_bpp(u32 flags) { return (flags >> 3) & 7; }  /* 0=1 .. 3=8, 4=16, 5=32 bits */

static u32 pix_addr(const Ptr *p, int *bitoff)
{
	int depth = bl_bpp(p->flags);
	u32 idx = (u32)(p->y * bl_width(p->flags) + p->x);
	*bitoff = 0;
	if (depth >= 3) return p->base + idx * (1u << (depth - 3));
	{ u32 bits = idx << depth; *bitoff = (int)(bits & 7); return p->base + (bits >> 3); }
}
static u32 pix_read(const Ptr *p)
{
	int b; u32 a = pix_addr(p, &b);
	switch (bl_bpp(p->flags)) {
	case 3: return rd8(a);
	case 4: return rd16(a);
	case 5: return rd32(a);
	default: { int n = 1 << bl_bpp(p->flags); return (rd8(a) >> (8 - n - b)) & ((1u << n) - 1); }
	}
}
static void pix_write(const Ptr *p, u32 v)
{
	int b; u32 a = pix_addr(p, &b);
	if ((a & ~1u) == watch_addr) fprintf(stderr, "WATCH %06X <- %08X (blit %ld)\n", a, v, nblits);
	switch (bl_bpp(p->flags)) {
	case 3: wr8(a, (u8)v); break;
	case 4: wr16(a, (u16)v); break;
	case 5: wr32(a, v); break;
	default: { int n = 1 << bl_bpp(p->flags); u8 m = (u8)(((1u << n) - 1) << (8 - n - b)); wr8(a, (u8)((rd8(a) & ~m) | ((v << (8 - n - b)) & m))); }
	}
}

static void step_inner(Ptr *p, int isA1, u32 inc, u32 finc)
{
	u32 mode = (p->flags >> 16) & 3;
	int xs = (p->flags & 0x80000) ? -1 : 1;
	int ys = (p->flags & 0x100000) ? -1 : 1;
	if (mode == 1) p->x += xs;
	else if (mode == 0) {                                   /* phrase: treated as pixel steps (pixel-wise blitter) */
		p->x += xs;
	} else if (mode == 3) {
		if (!isA1) die("XADDINC on A2", p->flags);
		{
			u32 fx = p->fx + (finc & 0xFFFF), fy = p->fy + (finc >> 16);
			p->x += (s32)(s16)(inc & 0xFFFF) + (s32)(fx >> 16);
			p->y += (s32)(s16)(inc >> 16) + (s32)(fy >> 16);
			p->fx = fx & 0xFFFF; p->fy = fy & 0xFFFF;
		}
	}
	if ((p->flags & 0x40000) && mode != 3) p->y += ys;   /* YADD1 is ignored with XADDINC (DrawWalls comment) */
}

static int prof; static u32 cur_ovl; static long *profc;
static void do_blit(u32 cmd)
{
	Ptr a1, a2, *src, *dst;
	u32 cnt = blit[0x3C >> 2];
	int inner = (int)(cnt & 0xFFFF), outer = (int)(cnt >> 16), i, j;
	u32 lfu = (cmd >> 21) & 15;
	u32 patd_lo = blit[0x6C >> 2];
	u32 iinc = blit[0x70 >> 2];
	nblits++;
	if ((blit[0] & 0xFFFFFF) == 0xF0B220 && !(cmd & 0x800)) cur_ovl = blit[0x24 >> 2];
	if (outer == 0) outer = 1;   /* hardware treats 0 as 65536; the game never asks for that */
	a1.base = blit[0] & ~7u; a1.flags = blit[1];          /* base registers address phrases */
	a1.x = (s32)(s16)(blit[3] & 0xFFFF); a1.y = (s32)(s16)(blit[3] >> 16);
	a1.fx = blit[6] & 0xFFFF; a1.fy = blit[6] >> 16;
	a2.base = blit[0x24 >> 2] & ~7u; a2.flags = blit[0x28 >> 2];
	a2.x = (s32)(s16)(blit[0x30 >> 2] & 0xFFFF); a2.y = (s32)(s16)(blit[0x30 >> 2] >> 16);
	a2.fx = a2.fy = 0;
	if (trace_blits)
		fprintf(stderr, "BLIT#%ld %08X cnt %d x %d A1 %06X f%06X (%d,%d.%04X,%04X) inc %08X finc %08X step %08X fstep %08X  A2 %06X f%06X (%d,%d) step %08X patd %08X iinc %08X\n",
			nblits, cmd, inner, outer, a1.base, a1.flags, a1.x, a1.y, a1.fx, a1.fy, blit[7], blit[8], blit[4], blit[5],
			a2.base, a2.flags, a2.x, a2.y, blit[0x34 >> 2], patd_lo, iinc);
	{
		const u32 known = 0x1 | 0x4 | 0x8 | 0x100 | 0x200 | 0x400 | 0x800 | 0x2000 | 0x10000 | (15u << 21) | 0x04000000 | 0x08000000 | 0x10000000 | 0x40000000 | (7u << 18);
		if (cmd & ~known) fprintf(stderr, "gpusim: blit cmd %08X has unsupported bits %08X\n", cmd, cmd & ~known);
	}
	if (cmd & 0x800) { src = &a1; dst = &a2; } else { src = &a2; dst = &a1; }
	for (j = 0; j < outer; j++) {
		for (i = 0; i < inner; i++) {
			u32 s = 0, d = 0, out, pat;
			int depth = bl_bpp(dst->flags), inhibit = 0;
			pat = patd_lo;
			if (depth == 4) pat = patd_lo & 0xFFFF;
			if (depth == 3) pat = patd_lo & 0xFF;
			if (cmd & 0x1) {
				if (cmd & 0x04000000) {                       /* BCOMPEN: 1-bit source selects pattern / background */
					s = pix_read(src);
				} else s = pix_read(src);
			}
			if (cmd & 0x8) d = pix_read(dst);
			if (cmd & 0x40000000) {                          /* SRCSHADE: add IINC integer part to CRY intensity */
				int y = (int)(s & 0xFF) + (int)(s8)((iinc >> 16) & 0xFF);
				if (y < 0) y = 0;
				if (y > 255) y = 255;
				s = (s & 0xFF00) | (u32)y;
			}
			if (cmd & 0x10000) out = pat;                     /* PATDSEL */
			else {
				u32 r = 0;
				if (lfu & 1) r |= ~s & ~d;
				if (lfu & 2) r |= ~s & d;
				if (lfu & 4) r |= s & ~d;
				if (lfu & 8) r |= s & d;
				out = r;
			}
			if (cmd & 0x04000000) {                           /* BCOMPEN */
				if (!(s & 1)) { if (cmd & 0x10000000) out = d; else inhibit = 1; }
			}
			if ((cmd & 0x08000000) && s == 0) inhibit = 1;   /* DCOMPEN: transparent zero source */
			
			if (!inhibit) pix_write(dst, out);
			step_inner(&a1, 1, blit[7], blit[8]);
			step_inner(&a2, 0, 0, 0);
		}
		if (cmd & 0x100) {                                   /* UPDA1F */
			u32 fs = blit[5];
			u32 fx = a1.fx + (fs & 0xFFFF), fy = a1.fy + (fs >> 16);
			a1.x += (s32)(fx >> 16); a1.y += (s32)(fy >> 16);
			a1.fx = fx & 0xFFFF; a1.fy = fy & 0xFFFF;
		}
		if (cmd & 0x200) { a1.x += (s32)(s16)(blit[4] & 0xFFFF); a1.y += (s32)(s16)(blit[4] >> 16); }
		if (cmd & 0x400) { u32 st = blit[0x34 >> 2]; a2.x += (s32)(s16)(st & 0xFFFF); a2.y += (s32)(s16)(st >> 16); }
	}
	/* registers read back by the program: pointers as left by the blit */
	blit[3] = ((u32)(u16)a1.y << 16) | (u16)a1.x;
	blit[6] = (a1.fy << 16) | a1.fx;
	blit[0x30 >> 2] = ((u32)(u16)a2.y << 16) | (u16)a2.x;
}

/* ---- JRISC ------------------------------------------------------------------------ */
static const char *names[64] = {
	"add","addc","addq","addqt","sub","subc","subq","subqt","neg","and","or","xor","not","btst","bset","bclr",
	"mult","imult","imultn","resmac","imacn","div","abs","sh","shlq","shrq","sha","sharq","ror","rorq","cmp","cmpq",
	"sat8","sat16","move","moveq","moveta","movefa","movei","loadb","loadw","load","loadp","load14n","load15n","storeb",
	"storew","store","storep","store14n","store15n","movepc","jump","jr","mmult","mtoi","normi","nop","load14r","load15r","store14r","store15r",
	"sat24","pack"
};

static int cond(int cc)
{
	int ok = 1;
	if ((cc & 1) && fz) ok = 0;
	if ((cc & 2) && !fz) ok = 0;
	if (cc & 0x10) {
		if ((cc & 4) && fn) ok = 0;
		if ((cc & 8) && !fn) ok = 0;
	} else {
		if ((cc & 4) && fc) ok = 0;
		if ((cc & 8) && !fc) ok = 0;
	}
	return ok;
}
static void zn(u32 v) { fz = v == 0; fn = (v >> 31) & 1; }

static void disasm(u32 a, u16 w, char *out)
{
	int op = w >> 10, r1 = (w >> 5) & 31, r2 = w & 31;
	if (op == 38) sprintf(out, "movei #$%08X,r%d", (u32)rd16(a + 2) | ((u32)rd16(a + 4) << 16), r2);
	else if (op == 53) sprintf(out, "jr cc%02X,$%06X", r2, a + 2 + 2 * (((s32)r1 << 27) >> 27));
	else if (op == 52) sprintf(out, "jump cc%02X,(r%d)", r2, r1);
	else sprintf(out, "%s %d,r%d", names[op], r1, r2);
}

static void exec1(void);
static u32 delay_target; static int delay_pending;

static void exec1(void)
{
	u32 a = pc;
	u16 w = rd16(a);
	int op = w >> 10, r1 = (w >> 5) & 31, r2 = w & 31;
	u32 s = R[r1], d = R[r2], res;
	int n1 = r1 ? r1 : 32;
	pc += 2;
	icount++;
	if (prof && a >= 0xF03000 && a < 0xF04000) profc[(a < 0xF03220 ? 0 : (cur_ovl & 0xFFFFF) / 0x80 % 64) * 0x800 + (a - 0xF03000) / 2]++;
	if (trace) { char b[64]; disasm(a, w, b); fprintf(stderr, "%06X %04X %-28s r%d=%08X r%d=%08X\n", a, w, b, r1, s, r2, d); }
	switch (op) {
	case 0: res = d + s; fc = res < d; R[r2] = res; zn(res); break;
	case 1: { unsigned long long t = (unsigned long long)d + s + fc; res = (u32)t; fc = (int)(t >> 32); R[r2] = res; zn(res); } break;
	case 2: res = d + (u32)n1; fc = res < d; R[r2] = res; zn(res); break;
	case 3: R[r2] = d + (u32)n1; break;
	case 4: res = d - s; fc = s > d; R[r2] = res; zn(res); break;
	case 5: { unsigned long long t = (unsigned long long)d - s - fc; res = (u32)t; fc = (t >> 32) ? 1 : 0; R[r2] = res; zn(res); } break;
	case 6: res = d - (u32)n1; fc = (u32)n1 > d; R[r2] = res; zn(res); break;
	case 7: R[r2] = d - (u32)n1; break;
	case 8: res = 0u - d; fc = d != 0; R[r2] = res; zn(res); break;
	case 9: res = d & s; R[r2] = res; zn(res); break;
	case 10: res = d | s; R[r2] = res; zn(res); break;
	case 11: res = d ^ s; R[r2] = res; zn(res); break;
	case 12: res = ~d; R[r2] = res; zn(res); break;
	case 13: fz = ((d >> r1) & 1) == 0; break;
	case 14: res = d | (1u << r1); R[r2] = res; zn(res); break;
	case 15: res = d & ~(1u << r1); R[r2] = res; zn(res); break;
	case 16: res = (d & 0xFFFF) * (s & 0xFFFF); R[r2] = res; zn(res); break;
	case 17: res = (u32)((s32)(s16)d * (s32)(s16)s); R[r2] = res; zn(res); break;
	case 18: res = (u32)((s32)(s16)d * (s32)(s16)s); acc = res; zn(res); break;
	case 19: R[r2] = acc; zn(acc); break;
	case 20: acc += (u32)((s32)(s16)d * (s32)(s16)s); zn(acc); break;
	case 21:
		if (divctrl & 1) die("div offset mode", divctrl);
		if (s == 0) { ndiv0++; if (trace_div0) fprintf(stderr, "DIV0 at %06X r%d=%08X\n", a, r2, d); R[r2] = 0xFFFFFFFFu; remain = d; break; }   /* iterative divider: all ones */
		R[r2] = d / s; remain = d % s; break;
	case 22: fc = (d >> 31) & 1; res = (d & 0x80000000) ? 0u - d : d; R[r2] = res; zn(res); break;
	case 23: { s32 sh = (s32)s; if (sh >= 0) { fc = d & 1; res = sh >= 32 ? 0 : d >> sh; } else { fc = d >> 31; res = -sh >= 32 ? 0 : d << -sh; } R[r2] = res; zn(res); } break;
	case 24: fc = d >> 31; res = d << (32 - n1); R[r2] = res; zn(res); break;
	case 25: fc = d & 1; res = n1 >= 32 ? 0 : d >> n1; R[r2] = res; zn(res); break;
	case 26: { s32 sh = (s32)s; if (sh >= 0) { fc = d & 1; res = (u32)((s32)d >> (sh > 31 ? 31 : sh)); } else { fc = d >> 31; res = -sh >= 32 ? 0 : d << -sh; } R[r2] = res; zn(res); } break;
	case 27: fc = d & 1; res = (u32)((s32)d >> (n1 > 31 ? 31 : n1)); R[r2] = res; zn(res); break;
	case 28: { int sh = (int)(s & 31); fc = d >> 31; res = sh ? (d >> sh) | (d << (32 - sh)) : d; R[r2] = res; zn(res); } break;
	case 29: { int sh = r1; fc = d >> 31; res = sh ? (d >> sh) | (d << (32 - sh)) : d; R[r2] = res; zn(res); } break;
	case 30: res = d - s; fc = s > d; zn(res); break;
	case 31: { u32 imm = (u32)(((s32)r1 << 27) >> 27); res = d - imm; fc = imm > d; zn(res); } break;
	case 34: R[r2] = s; break;
	case 35: R[r2] = (u32)r1; break;
	case 36: A[r2] = s; break;
	case 37: R[r2] = A[r1]; break;
	case 38: R[r2] = (u32)rd16(pc) | ((u32)rd16(pc + 2) << 16); pc += 4; break;
	case 39: R[r2] = rd8(s); break;
	case 40: R[r2] = rd16(s); break;
	case 41: R[r2] = rd32(s); break;
	case 43: R[r2] = rd32(R[14] + 4u * (u32)n1); break;
	case 44: R[r2] = rd32(R[15] + 4u * (u32)n1); break;
	case 45: wr8(s, (u8)d); break;
	case 46: wr16(s, (u16)d); break;
	case 47: wr32(s, d); break;
	case 49: wr32(R[14] + 4u * (u32)n1, d); break;
	case 50: wr32(R[15] + 4u * (u32)n1, d); break;
	case 51: R[r2] = a; break;
	case 52: if (cond(r2)) { delay_target = s; delay_pending = 2; } break;
	case 53: if (cond(r2)) { delay_target = pc + 2u * (u32)(((s32)r1 << 27) >> 27); delay_pending = 2; } break;
	case 57: break;
	case 58: R[r2] = rd32(R[14] + s); break;
	case 59: R[r2] = rd32(R[15] + s); break;
	case 60: wr32(R[14] + s, d); break;
	case 61: wr32(R[15] + s, d); break;
	default: die("opcode", (u32)op);
	}
}

static void run(u32 start, long limit)
{
	pc = start; running = 1; delay_pending = 0;
	while (running) {
		if (pc == stop_at && !delay_pending) { fprintf(stderr, "stopped at %06X\n", pc); break; }
		exec1();
		if (delay_pending && --delay_pending == 0) pc = delay_target;
		if (icount > limit) die("instruction limit", (u32)icount);
	}
}

static u32 num(const char *s) { return (u32)strtoul(s, NULL, 0); }

int main(int argc, char **argv)
{
	FILE *f;
	u32 init = 0, start = 0;
	int i;
	if (argc < 3) { fprintf(stderr, "usage: gpusim RAM.bin OUT.bin [-init A] [-run A] [-base SRC LEN] [-poke A V] [-trace] [-blits] [-dis A N]\n"); return 1; }
	f = fopen(argv[1], "rb"); if (!f) die("cannot open", 0);
	if (fread(ram, 1, RAM_SIZE, f) != RAM_SIZE) die("short RAM file", 0);
	fclose(f);
	set_flags_reg(0);
	for (i = 3; i < argc; i++) {
		if (!strcmp(argv[i], "-init")) { init = num(argv[++i]); run(init, 10000000); fprintf(stderr, "init: %ld instructions\n", icount); }
		else if (!strcmp(argv[i], "-run")) { long c0 = icount; start = num(argv[++i]); run(start, 200000000); fprintf(stderr, "run: %ld instructions, %ld blits, %ld div by 0\n", icount - c0, nblits, ndiv0); }
		else if (!strcmp(argv[i], "-base")) { u32 s = num(argv[i + 1]), l = num(argv[i + 2]); i += 2; memcpy(gram, ram + s, l > 0x1000 ? 0x1000 : l); }
		else if (!strcmp(argv[i], "-poke")) { u32 a = num(argv[i + 1]), v = num(argv[i + 2]); i += 2; wr32(a, v); }
		else if (!strcmp(argv[i], "-rom")) {
			FILE *r = fopen(argv[++i], "rb"); if (!r) die("cannot open ROM", 0);
			fseek(r, 0, SEEK_END); rom_size = (u32)ftell(r); fseek(r, 0, SEEK_SET);
			rom = malloc(rom_size); if (fread(rom, 1, rom_size, r) != rom_size) die("short ROM", 0); fclose(r);
		}
		else if (!strcmp(argv[i], "-watch")) watch_addr = num(argv[++i]);
		else if (!strcmp(argv[i], "-div0")) trace_div0 = 1;
		else if (!strcmp(argv[i], "-stopat")) stop_at = num(argv[++i]);
		else if (!strcmp(argv[i], "-trace")) trace = 1;
		else if (!strcmp(argv[i], "-prof")) { prof = 1; profc = calloc(64 * 0x800, sizeof(long)); }
		else if (!strcmp(argv[i], "-blits")) trace_blits = 1;
		else if (!strcmp(argv[i], "-dis")) {
			u32 a = num(argv[i + 1]); long n = (long)num(argv[i + 2]), k;
			for (k = 0; k < n; k++) { char b[64]; u16 w = rd16(a); disasm(a, w, b); printf("%06X %04X %s\n", a, w, b); a += (w >> 10) == 38 ? 6 : 2; }
			return 0;
		}
	}
	f = fopen(argv[2], "wb"); fwrite(ram, 1, RAM_SIZE, f); fclose(f);
	if (prof) {                                       /* PC histogram: slot (overlay source / $80 % 64), address, count */
		FILE *pf = fopen("gpuprof.txt", "w"); long k;
		for (k = 0; k < 64 * 0x800; k++) if (profc[k]) fprintf(pf, "%ld %06lX %ld\n", k / 0x800, 0xF03000 + (k % 0x800) * 2, profc[k]);
		fclose(pf);
	}
	return 0;
}
