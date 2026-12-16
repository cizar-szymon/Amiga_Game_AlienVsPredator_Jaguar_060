/* Runtime for the translated Jaguar GPU code - see jag_gpu.h.
 * The blitter is the pixel-wise model checked against BigPEmu with tools/jagemu/gpusim (0 differences). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "jag_gpu.h"

GpuState gpu;
u8 *jag_ram;
const u8 *jag_rom;
u32 jag_rom_size;
u8 gpu_ram[0x1000];
u32 gpu_overlay_src[8];
int gpu_overlay;
u32 gpu_blit_px;                 /* pixels (inner x outer) of all blits, for profiles */
long gpu_blits, gpu_div0;
u32 gpu_divoff;   /* DIVCTRL bit 0: 16.16 division, the dividend taken as shifted left by 16 (motion tracker) */

/* GPU DIV when the divisor is 0 or the offset mode is on; no 64-bit arithmetic (68060) */
u32 gpu_divide(u32 d, u32 s, u32 *rem)
{
	u32 q, r;
	int i;
	if (!s) { *rem = d; gpu_div0++; return 0xFFFFFFFFu; }
	q = d / s; r = d % s;
	if (gpu_divoff)
		for (i = 0; i < 16; i++) {
			u32 carry = r >> 31;
			r <<= 1; q <<= 1;
			if (carry || r >= s) { r -= s; q |= 1; }
		}
	*rem = r;
	return q;
}
u8 gpu_clampt[768];           /* clampt[256 + v] = v clamped to 0..255 (SRCSHADE) */
#define clampt gpu_clampt
u32 gpu_native_pc, gpu_native_pc2, gpu_probe_pc;
int (*gpu_native_fn)(u32 pc);
int gpu_blit_off;            /* benchmark: skip the blitter work */

u32 gpu_blit_regs[0x40];      /* $F02200.. */
#define blit gpu_blit_regs
static u32 g_flags, g_divctrl;
u32 gpu_hidata;
#define g_hidata gpu_hidata
u32 gpu_regpage;            /* REGPAGE now (bit 14), shared by the interpreter and the translated programs */
int gpu_flags_wr, gpu_bank_swap;   /* set by a write to G_FLAGS / a REGPAGE change (translated programs outside the maze) */

extern u32 gpu_int_pc;
u32 (*gpu_io_rd32)(u32 a);
int gpu_overlay_any;
u32 gpu_overlay_last_src, gpu_overlay_last_len;
int (*gpu_io_wr32)(u32 a, u32 v);
u32 (*gpu_io_rd)(u32 a, int size);
int (*gpu_io_wr)(u32 a, u32 v, int size);
const char *gpu_fail_what; u32 gpu_fail_addr; int gpu_failed;
void gpu_fail(const char *what, u32 addr)
{
	gpu_fail_what = what; gpu_fail_addr = addr; gpu_failed++;
#ifdef GPU_QUIET                       /* Amiga: called in supervisor from the bus-error path, no I/O */
	gpu.stop = 1;
	return;
#endif
	fprintf(stderr, "GPU: %s %08X (interpreter PC %06X)\n", what, addr, gpu_int_pc);
	{ FILE *f = fopen("gpu_fail_ram.bin", "wb"); if (f) { fwrite(gpu_ram, 1, 0x1000, f); fclose(f); } }
	exit(3);
}

void gpu_init_runtime(u8 *ram, const u8 *rom, u32 rom_size)
{
	jag_ram = ram; jag_rom = rom; jag_rom_size = rom_size;
	{ int i; for (i = 0; i < 768; i++) clampt[i] = (u8)(i < 256 ? 0 : i > 511 ? 255 : i - 256); }
	memset(&gpu, 0, sizeof gpu);
}

/* 1: the maze code (base from gpu_overlay_src[0] + a known overlay) is in GPU RAM, so pc can run as translated C
 * (gpu_run in gpu_code.c) instead of the interpreter; needs gpu_code_overlays() */
int gpu_maze_code_ready(u32 pc)
{
	u32 b = gpu_overlay_src[0];
	if (!b || b + 0x220 > 0x200000) return 0;
	if (pc < 0xF03000 || pc >= 0xF04000) return 0;
	if (pc >= 0xF03220 && (gpu_overlay < 1 || gpu_overlay > 5)) return 0;
	return memcmp(gpu_ram, jag_ram + b, 0x220) == 0;
}

void gpu_load_base(u32 src, u32 len)
{
	if (len > 0x1000) len = 0x1000;
	memcpy(gpu_ram, jag_ram + src, len);
}

#define IS_GRAM(a) (((a) >= 0xF03000 && (a) < 0xF04000) || ((a) >= 0xF0B000 && (a) < 0xF0C000))

int jag_rom_c00;
#ifdef GPU_MEMTRACK
u8 gmt_r[0x2000], gmt_w[0x2000], gmt_rom[0x4000];
void gmt_range(u8 *map, u32 off, u32 len) { u32 p; if (!len) return; for (p = off >> 8; p <= (off + len - 1) >> 8; p++) map[p] = 1; }
#endif
u8 g_rd8(u32 a)
{
	a &= 0xFFFFFF;
	if (a < 0x400000) a &= 0x1FFFFF;
	if ((a & 0xFFF000) == 0xC00000 && jag_rom_c00) a -= 0xC00000 - 0xBFD000;   /* Amiga: ROM tail off the CIA page */
	if (a < 0x200000) { GMT_R(a); return jag_ram[a]; }
	if (IS_GRAM(a)) return gpu_ram[a & 0xFFF];
	if (a >= 0x800000 && a - 0x800000 < jag_rom_size) { GMT_ROM(a - 0x800000); return jag_rom[a - 0x800000]; }
	if (gpu_io_rd) return (u8)gpu_io_rd(a, 1);
	gpu_fail("read8", a); return 0;
}
u16 g_rd16(u32 a)
{
	const u8 *p;
	a &= 0xFFFFFE;
	if (a < 0x400000) a &= 0x1FFFFF;
	if ((a & 0xFFF000) == 0xC00000 && jag_rom_c00) a -= 0xC00000 - 0xBFD000;   /* Amiga: ROM tail moved off the CIA page */
	if (a < 0x200000) { GMT_R(a); p = jag_ram + a; }
	else if (IS_GRAM(a)) p = gpu_ram + (a & 0xFFF);
	else if (a >= 0x800000 && a - 0x800000 < jag_rom_size) { GMT_ROM(a - 0x800000); p = jag_rom + (a - 0x800000); }
	else { if (gpu_io_rd) return (u16)gpu_io_rd(a, 2); gpu_fail("read16", a); return 0; }
	return (u16)((p[0] << 8) | p[1]);
}
u32 g_rd32(u32 a)
{
	const u8 *p;
	a &= 0xFFFFFC;
	if (a < 0x400000) a &= 0x1FFFFF;
	if ((a & 0xFFF000) == 0xC00000 && jag_rom_c00) a -= 0xC00000 - 0xBFD000;   /* Amiga: ROM tail moved off the CIA page */
	if (a < 0x200000) { GMT_R(a); p = jag_ram + a; }
	else if (IS_GRAM(a)) p = gpu_ram + (a & 0xFFF);
	else if (a >= 0x800000 && a - 0x800000 < jag_rom_size) { GMT_ROM(a - 0x800000); p = jag_rom + (a - 0x800000); }
	else {
		if (a == 0xF02100) return (g_flags & ~7u) | (gpu.z ? 1 : 0) | (gpu.c ? 2 : 0) | (gpu.n ? 4 : 0);
		if (a == 0xF02114) return gpu.stop ? 0 : 1;
		if (a == 0xF02118) return g_hidata;
		if (a == 0xF0211C) return gpu.remain;
		if (a == 0xF02238) return 1;                   /* blitter idle */
		if (a == 0xF02204) return blit[3];            /* read port of A1_PIXEL (MAZE2.GAS: "A1_PIXEL is in fact read at A1_FLAGS") */
		if (a >= 0xF02200 && a < 0xF02300) return blit[(a - 0xF02200) >> 2];
		if (gpu_io_rd32) return gpu_io_rd32(a);
		gpu_fail("read32", a); return 0;
	}
	return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}
void g_wr8(u32 a, u8 v)
{
	a &= 0xFFFFFF;
	if (a < 0x400000) a &= 0x1FFFFF;
	if (a < 0x200000) { GMT_W(a); jag_ram[a] = v; return; }
	if (IS_GRAM(a)) { gpu_ram[a & 0xFFF] = v; return; }
	if (gpu_io_wr && gpu_io_wr(a, v, 1)) return;
	gpu_fail("write8", a);
}
void g_wr16(u32 a, u16 v)
{
	u8 *p;
	a &= 0xFFFFFE;
	if (a < 0x400000) a &= 0x1FFFFF;
	if (a < 0x200000) { GMT_W(a); p = jag_ram + a; }
	else if (IS_GRAM(a)) p = gpu_ram + (a & 0xFFF);
	else { if (gpu_io_wr && gpu_io_wr(a, v, 2)) return; gpu_fail("write16", a); return; }
	p[0] = (u8)(v >> 8); p[1] = (u8)v;
}

static void do_blit(u32 cmd);
void (*gpu_poll_hook)(void);      /* after every blit: the platform may let a VBlank in (a GPU program working for long) */
void (*gpu_blit_hook)(u32 a1base, u32 a2base);   /* called before every blit (maze_fast.c: floor pieces still waiting are drawn first) */
void gpu_blit_go(u32 cmd) { do_blit(cmd); }

void g_wr32(u32 a, u32 v)
{
	u8 *p;
	a &= 0xFFFFFC;
	if (a < 0x400000) a &= 0x1FFFFF;
	if (a < 0x200000) { GMT_W(a); p = jag_ram + a; }
	else if (IS_GRAM(a)) p = gpu_ram + (a & 0xFFF);
	else {
		switch (a) {
		case 0xF02100:
			/* REGPAGE (bit 14) is switched only in InitMaze; gpu2c names the banks there */
			g_flags = v; gpu.z = v & 1; gpu.c = (v >> 1) & 1; gpu.n = (v >> 2) & 1;
			if ((v ^ gpu_regpage) & 0x4000) { gpu_regpage = v & 0x4000; gpu_bank_swap = 1; }
			gpu_flags_wr = 1;
			return;
		case 0xF02104: case 0xF02108: case 0xF0210C: case 0xF02110: return;
		case 0xF02114: if (!(v & 1)) gpu.stop = 1; return;
		case 0xF02118: g_hidata = v; return;
		case 0xF0211C: g_divctrl = v; gpu_divoff = v & 1; return;
		}
		if (a >= 0xF02200 && a < 0xF02300) {
			blit[(a - 0xF02200) >> 2] = v;
			if (a == 0xF02238) do_blit(v);
			return;
		}
		if (gpu_io_wr32 && gpu_io_wr32(a, v)) return;
		if (a >= 0xF00000 && a < 0xF02100) return;
		gpu_fail("write32", a); return;
	}
	p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v;
}

/* ---- blitter (pixel-wise) ------------------------------------------------------------- */
typedef struct { u32 base, flags; s32 x, y; u32 fx, fy; } Ptr;

static int bl_width(u32 flags) { u32 w = (flags >> 9) & 0x3F; return (int)(((4 + (w & 3)) << (w >> 2)) >> 2); }
static int bl_bpp(u32 flags) { return (flags >> 3) & 7; }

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
	if ((a & 0xFFFFFF) >= JAG_SCR0 && (a & 0xFFFFFF) < JAG_SCR_END && jag_rgb_buf[(a & 0xFFFFFF) >= JAG_SCR1]) jag_rgb_reads++;
	switch (bl_bpp(p->flags)) {
	case 3: return g_rd8(a);
	case 4: return g_rd16(a);
	case 5: return g_rd32(a);
	default: { int n = 1 << bl_bpp(p->flags); return (u32)(g_rd8(a) >> (8 - n - b)) & ((1u << n) - 1); }
	}
}
int jag_rgb, jag_rgb_on, jag_rgb_sh;
const u16 *jag_rgb_lut;
u8 jag_rgb_buf[2];
unsigned long jag_rgb_reads;
void jag_rgb_begin(void) { jag_rgb_on = jag_rgb && jag_rgb_lut; }
void jag_rgb_end(void) { jag_rgb_on = 0; }

static void pix_write(const Ptr *p, u32 v)
{
	int b; u32 a = pix_addr(p, &b);
	switch (bl_bpp(p->flags)) {
	case 3: g_wr8(a, (u8)v); break;
	case 4: { const u16 *L = jag_rgb_dst(a); g_wr16(a, L ? L[(v & 0xFFFF) >> jag_rgb_sh] : (u16)v); } break;
	case 5: g_wr32(a, v); break;
	default: {
		int n = 1 << bl_bpp(p->flags);
		u8 m = (u8)(((1u << n) - 1) << (8 - n - b));
		g_wr8(a, (u8)((g_rd8(a) & ~m) | ((v << (8 - n - b)) & m)));
	}
	}
}
static void step_inner(Ptr *p, int isA1, u32 inc, u32 finc)
{
	u32 mode = (p->flags >> 16) & 3;
	int xs = (p->flags & 0x80000) ? -1 : 1;
	int ys = (p->flags & 0x100000) ? -1 : 1;
	if (mode == 1 || mode == 0) p->x += xs;
	else if (mode == 3) {
		u32 fx, fy;
		if (!isA1) gpu_fail("XADDINC on A2", p->flags);
		fx = p->fx + (finc & 0xFFFF); fy = p->fy + (finc >> 16);
		p->x += (s32)(s16)(inc & 0xFFFF) + (s32)(fx >> 16);
		p->y += (s32)(s16)(inc >> 16) + (s32)(fy >> 16);
		p->fx = fx & 0xFFFF; p->fy = fy & 0xFFFF;
	}
	if ((p->flags & 0x40000) && mode != 3) p->y += ys;      /* YADD1 is ignored with XADDINC */
}

/* ---- fast paths for the blits the maze renderer uses (same results as the pixel-wise model) ------ */
int gpu_blit_slow;            /* 1 = always use the pixel-wise model (for comparison) */
int gpu_blit_skip;            /* benchmark: bit 0 skip spans, bit 1 skip columns, bit 2 skip sprites (DCOMPEN) */
int gpu_blit_pad;             /* benchmark: columns into a buffer with another pitch (wrong picture) */
long gpu_blits_fast;

#if defined(__mc68000__) || defined(__BIG_ENDIAN__) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
#define LD16(p) (*(const u16 *)(p))
#define ST16(p, v) (*(u16 *)(p) = (u16)(v))
#else
#define LD16(p) ((u16)(((const u8 *)(p))[0] << 8 | ((const u8 *)(p))[1]))
#define ST16(p, v) (((u8 *)(p))[0] = (u8)((v) >> 8), ((u8 *)(p))[1] = (u8)(v))
#endif

#ifdef AVP_ASM_BLIT
int gpu_blit_asm = 1;          /* 0: C loops (comparison) */
void avp_tex16(u16 *dst, s32 dstep, const u16 *tex, s32 X, s32 Y, s32 sx, s32 sy, s32 n, s32 sh1, const u8 *shade, s32 mode, const u16 *lut);
void avp_row16d(u16 *dst, const u16 *texrow, s32 X, s32 sx, s32 n, const u8 *shade);
#endif

/* host pointer for [a, a+len) if it lies in one memory area, else NULL */
static u8 *host_ptr(u32 a, u32 len, int write)
{
	a &= 0xFFFFFF;
	if (a + len <= 0x200000) return jag_ram + a;
	if (a >= 0xF03000 && a + len <= 0xF04000) return gpu_ram + (a - 0xF03000);
	if (a >= 0xF0B000 && a + len <= 0xF0C000) return gpu_ram + (a - 0xF0B000);
	if (!write && a >= 0x800000 && a - 0x800000 + len <= jag_rom_size) return (u8 *)jag_rom + (a - 0x800000);
	return NULL;
}

/* A1 (XADDINC, 16 bpp) -> A2 (16 bpp, pixel or column steps), optional SRCSHADE / DCOMPEN, or a PATDSEL fill
 * of A2; returns 0 when the blit is not of this kind (then the model runs) */
static int fast_blit(u32 cmd, int inner, int outer)
{
	u32 f1 = blit[1], f2 = blit[0x28 >> 2];
	u32 m2 = (f2 >> 16) & 3;
	s32 w2, dstep, didx, n;
	u8 *dp;
	const u16 *rl;                                  /* RGB=ON: the screen is written in RGB565 */
	int rs = jag_rgb_sh;
	if (gpu_blit_slow) return 0;
	if (cmd & ~(0x41802801u | 0x08000000u | 0x00010000u | 0x2000u)) return 0;   /* only SRCEN, DSTA2, ZBUFF(off), PATDSEL, LFU, DCOMPEN, SRCSHADE */
	if (!(cmd & 0x800) || bl_bpp(f2) != 4 || (f2 & 0x180000) || m2 == 3) return 0;          /* XADDPHR is stepped by pixels in the model too */
	if ((cmd >> 18) & 7) return 0;                                            /* ZMODE */
	w2 = bl_width(f2);
	dstep = (m2 != 2 ? 1 : 0) + ((f2 & 0x40000) ? w2 : 0);
	didx = (s32)(s16)(blit[0x30 >> 2] >> 16) * w2 + (s32)(s16)(blit[0x30 >> 2] & 0xFFFF);
	n = (s32)inner * outer;
	if (n <= 0 || dstep < 0 || didx < 0) return 0;
	dp = host_ptr((blit[0x24 >> 2] & ~7u) + 2u * (u32)didx, 2u * (u32)((n - 1) * dstep + 1), 1);
	if (!dp) return 0;
#ifdef GPU_MEMTRACK
	if (dp >= jag_ram && dp < jag_ram + 0x200000) gmt_range(gmt_w, (u32)(dp - jag_ram), 2u * (u32)((n - 1) * dstep + 1));
#endif
	dstep *= 2;
	rl = jag_rgb_dst((blit[0x24 >> 2] & ~7u) + 2u * (u32)didx);
	if (cmd & 0x10000) {                                                       /* PATDSEL fill */
		u16 pat = (u16)blit[0x6C >> 2];
		if ((cmd & 0x08000001) || (cmd & 0x40000000)) return 0;
		if (rl) pat = rl[pat >> jag_rgb_sh];
		s32 k;
		u32 m1 = (f1 >> 16) & 3;
		for (k = n; k--; ) { ST16(dp, pat); dp += dstep; }
		if (m1 == 3) {                                                         /* A1 also steps */
			u32 X = (blit[3] << 16) | (blit[6] & 0xFFFF), Y = (blit[3] & 0xFFFF0000u) | (blit[6] >> 16);
			X += ((blit[7] << 16) | (blit[8] & 0xFFFF)) * (u32)n;
			Y += ((blit[7] & 0xFFFF0000u) | (blit[8] >> 16)) * (u32)n;
			blit[3] = (Y & 0xFFFF0000u) | (X >> 16);
			blit[6] = (Y << 16) | (X & 0xFFFF);
		} else {
			s32 x = (s32)(s16)(blit[3] & 0xFFFF), y = (s32)(s16)(blit[3] >> 16);
			if (m1 != 2) x += (f1 & 0x80000) ? -n : n;
			if (f1 & 0x40000) y += (f1 & 0x100000) ? -n : n;
			blit[3] = ((u32)(u16)y << 16) | (u16)x;
		}
	} else {
		u32 X, Y, sx, sy, sbase = blit[0] & ~7u, slim;
		s32 w1, delta = (s32)(s8)((blit[0x70 >> 2] >> 16) & 0xFF);
		const u8 *sp;
		int shade = (cmd & 0x40000000) != 0, dcomp = (cmd & 0x08000000) != 0, sh1 = -1;
		if (((cmd >> 21) & 15) != 0xC || !(cmd & 1) || outer != 1) return 0;
		if (gpu_blit_skip && ((gpu_blit_skip & 4 && dcomp) || (gpu_blit_skip & 2 && !dcomp && m2 == 2) || (gpu_blit_skip & 1 && m2 != 2))) n = 0;
		if (((f1 >> 16) & 3) != 3 || bl_bpp(f1) != 4) return 0;
		w1 = bl_width(f1);
		if ((w1 & (w1 - 1)) == 0) { sh1 = 0; while ((1 << sh1) < w1) sh1++; }
		X = (blit[3] << 16) | (blit[6] & 0xFFFF);
		Y = (blit[3] & 0xFFFF0000u) | (blit[6] >> 16);
		sx = (blit[7] << 16) | (blit[8] & 0xFFFF);
		sy = (blit[7] & 0xFFFF0000u) | (blit[8] >> 16);
		sbase &= 0xFFFFFF;
		if (sbase < 0x200000) { sp = jag_ram + sbase; slim = 0x200000 - sbase; }
		else if (sbase >= 0x800000 && sbase - 0x800000 < jag_rom_size) { sp = jag_rom + (sbase - 0x800000); slim = jag_rom_size - (sbase - 0x800000); }
		else return 0;
		if (gpu_blit_pad == 1 && dstep == 640) {            /* benchmark only: columns into a buffer with pitch 656 */
			static u8 padbuf[656 * 240];
			dp = padbuf + (u32)(didx / 320) * 656u + (u32)(didx % 320) * 2u;
			dstep = 656;
		}
		{
			s32 X0 = (s32)X, Y0 = (s32)Y, sxs = (s32)sx, sys = (s32)sy;
			int fastok = 0, imax_ok = 0;
			if (gpu_blit_pad == 2 && m2 == 2) { s32 t = X0; X0 = Y0; Y0 = t; t = sxs; sxs = sys; sys = t; }   /* benchmark: texture read along rows */
			if (sh1 >= 0 && n <= 1024 && sxs > -(1 << 19) && sxs < (1 << 19) && sys > -(1 << 19) && sys < (1 << 19)
			    && X0 > -(1 << 30) && X0 < (1 << 30) && Y0 > -(1 << 30) && Y0 < (1 << 30)) {
				s32 X1 = X0 + sxs * (n - 1), Y1 = Y0 + sys * (n - 1);
				s32 xmin = (X0 < X1 ? X0 : X1) >> 16, xmax = (X0 < X1 ? X1 : X0) >> 16;
				s32 ymin = (Y0 < Y1 ? Y0 : Y1) >> 16, ymax = (Y0 < Y1 ? Y1 : Y0) >> 16;
				s32 imin = (ymin << sh1) + xmin, imax = (ymax << sh1) + xmax;
				fastok = imin >= 0 && (u32)imax * 2u + 2u <= slim;
#ifdef GPU_MEMTRACK
				if (fastok) {
					u32 so = (u32)(sp - (sbase < 0x200000 ? jag_ram : jag_rom)) + 2u * (u32)imin, sl = 2u * (u32)(imax - imin + 1);
					if (sbase < 0x200000) gmt_range(gmt_r, so, sl); else gmt_range(gmt_rom, so, sl);
				}
#endif
				imax_ok = imax < 32768;
			}
#ifdef AVP_ASM_BLIT
			if (fastok && imax_ok && gpu_blit_asm && (!rl || rs == 2)) {
				if (n > 0 && gpu_blit_asm == 1)   /* n == 0 (benchmark skip): dbra would run 65536 times; 2 = setup only (benchmark) */
				/* 68060 loop (port/src/blit68k.s): same texels, same order of writes */
				if (sys == 0 && dstep == 640 && sh1 == 7 && shade && dcomp && !rl && Y0 >= 0)   /* sprite column: along a texture row */
					avp_row16d((u16 *)dp, (const u16 *)sp + ((Y0 >> 16) << 7), X0, sxs, n, clampt + 256 + delta);
				else
				avp_tex16((u16 *)dp, dstep, (const u16 *)sp, X0, Y0, sxs, sys, n, sh1, clampt + 256 + delta, shade | dcomp << 1, rl);
				X0 += sxs * n; Y0 += sys * n;
				X = (u32)X0; Y = (u32)Y0;
			} else
#endif
			if (fastok) {
				/* the coordinates stay inside the texture and inside 16 bits: no checks per pixel */
				const u8 *cl = clampt + 256 + delta;
				s32 k = n;
#define TEXEL() LD16(sp + 2u * (u32)(((Y0 >> 16) << sh1) + (X0 >> 16)))
				if (rl) {                                   /* RGB=ON */
					while (k--) {
						u32 t = TEXEL();
						if (shade) t = (t & 0xFF00) | cl[t & 0xFF];
						if (!dcomp || t) ST16(dp, rl[t >> rs]);
						dp += dstep; X0 += sxs; Y0 += sys;
					}
				} else if (shade && !dcomp) {
					while (k--) { u32 t = TEXEL(); ST16(dp, (t & 0xFF00) | cl[t & 0xFF]); dp += dstep; X0 += sxs; Y0 += sys; }
				} else if (shade) {
					while (k--) { u32 t = TEXEL(); t = (t & 0xFF00) | cl[t & 0xFF]; if (t) ST16(dp, t); dp += dstep; X0 += sxs; Y0 += sys; }
				} else if (!dcomp) {
					while (k--) { u32 t = TEXEL(); ST16(dp, t); dp += dstep; X0 += sxs; Y0 += sys; }
				} else {
					while (k--) { u32 t = TEXEL(); if (t) ST16(dp, t); dp += dstep; X0 += sxs; Y0 += sys; }
				}
#undef TEXEL
				X = (u32)X0; Y = (u32)Y0;
			} else
		while (n--) {
			s32 idx = sh1 >= 0 ? ((s32)(s16)(Y >> 16) << sh1) + (s32)(s16)(X >> 16)
			                   : (s32)(s16)(Y >> 16) * w1 + (s32)(s16)(X >> 16);
			u32 off = (u32)idx * 2u, s;
#ifdef GPU_MEMTRACK
			if (off + 1 < slim) { if (sbase < 0x200000) GMT_R(sbase + off); else GMT_ROM(sbase - 0x800000 + off); }
#endif
			s = off + 1 < slim ? LD16(sp + off) : g_rd16(sbase + off);
			if (shade) {
				s32 y = (s32)(s & 0xFF) + delta;
				if (y < 0) y = 0;
				if (y > 255) y = 255;
				s = (s & 0xFF00) | (u32)y;
			}
			if (!dcomp || s) ST16(dp, rl ? rl[s >> rs] : s);
			dp += dstep;
			X += sx; Y += sy;
		}
		}
		blit[3] = (Y & 0xFFFF0000u) | (X >> 16);
		blit[6] = (Y << 16) | (X & 0xFFFF);
	}
	/* A2 pixel pointer after the blit */
	{
		s32 x = (s32)(s16)(blit[0x30 >> 2] & 0xFFFF), y = (s32)(s16)(blit[0x30 >> 2] >> 16);
		s32 cnt = (s32)inner * outer;
		if (m2 != 2) x += cnt;
		if (f2 & 0x40000) y += cnt;
		blit[0x30 >> 2] = ((u32)(u16)y << 16) | (u16)x;
	}
	gpu_blits_fast++;
	return 1;
}

/* do_blit for 8-bit destinations with pixel / phrase steps (checked by the caller): the same per-pixel rules,
 * one line at a time through host pointers; 0 when a line is not in plain memory (then nothing is done yet) */
long gpu_blits8;
/* short forward copy (the lines of the 8-bit blits are 16-90 bytes; libnix memcpy is slow for them) */
static void cpy_fwd(u8 *d, const u8 *s, int n)
{
#ifdef __mc68000__
	while (n >= 4) { *(u32 *)d = *(const u32 *)s; d += 4; s += 4; n -= 4; }
	while (n-- > 0) *d++ = *s++;
#else
	memcpy(d, s, (size_t)n);
#endif
}
static u8 bx_mask[256][8];       /* source byte -> 8 mask bytes (bit set, MSB first -> $FF) */
static int bx_ok;
/* The automap natively (15.12.2026).  The game's map program (MAZE5.GAS, show_map) expands a 256 x 182 piece of its
 * 1-bit map into the hidden screen (blit 14010E01: 45 KB written a frame) and then turns that with the blitter into
 * the HUD picture (01800F01).  Here the expansion is only noted (its registers move on as they would) and the turn
 * reads the bits of the map itself: the same pixels, without the 45 KB.  Any other blit after the expansion (or a
 * turn this cannot do) carries the noted expansion out first, so nothing depends on the order staying as it is. */
int gpu_map_lazy = 1;          /* 0: the two blits as they are */
unsigned long gpu_map_lazy_n, gpu_map_made_n;
static int bx_dry;             /* blit8_lines: only the pointers move */
static struct {
	int on;
	u32 dbase, cmd, regs[64];  /* destination base; the command and the blitter registers before it */
	s32 xd, yd, w, h, spitch;  /* destination rectangle, bytes between source lines */
	const u8 *sline0;          /* source byte of its top left pixel */
	u8 pat, dstd;
} bx_pend;
/* longs at any address: the 68020+ reads and writes them as they are */
#if defined(__mc68000__)
#define LDL(v, p) ((v) = *(const u32 *)(p))
#define STL(p, v) (*(u32 *)(p) = (v))
#else
#define LDL(v, p) memcpy(&(v), (p), 4)
#define STL(p, v) memcpy((p), &(v), 4)
#endif
static int blit8_lines(u32 cmd, Ptr *a1, Ptr *a2, Ptr *src, Ptr *dst, int inner, int outer, int bwide, u32 lfu, u32 patd)
{
	int j, b;
	u32 pat = patd & 0xFF, dstd = blit[0x4C >> 2] & 0xFF;
	int nsrc = bwide ? (inner + bwide - 1) / bwide : inner;
	int sbit = (cmd & 1) && !bwide && bl_bpp(src->flags) == 0;     /* 1-bit source (font): BCOMPEN + PATDSEL only (checked by the caller) */
	/* 1 plain copy, 2 copy without zeros (DCOMPEN), 3 bits -> pattern, 4 bits -> pattern / B_DSTD, 5 one value,
	 * 6 1-bit source -> pattern (/ B_DSTD or the destination with BKGWREN), 0 every rule */
	int kind = 0;
	int bp = 1 << (bl_bpp(dst->flags) - 3);       /* bytes per pixel: 1, 2 or 4 */
	if (sbit) kind = 6;
	else if (!bwide && !(cmd & 0x0C000009)) kind = 5;              /* no source, no destination data, no compare */
	else if (!bwide && (cmd & 1) && !(cmd & 0x10000) && lfu == 0xC && !(cmd & 0x04000000)) kind = (cmd & 0x08000000) ? 2 : 1;
	if (bp > 1 && kind != 1 && kind != 2 && kind != 5) return 0;    /* 16 / 32 bits: copies and fills only */
	else if (bwide == 8 && (cmd & 0x10000) && (cmd & 0x04000000) && !(cmd & 0x08000000)) kind = (cmd & 0x10000000) ? ((cmd & 0x8) ? 0 : 4) : 3;
	/* all lines first: are they all in plain memory? (no half-done blit) */
	{
		Ptr s1 = *src, d1 = *dst, t1 = *a1, t2 = *a2;
		Ptr *ps = src == a1 ? &t1 : &t2, *pd = dst == a1 ? &t1 : &t2;
		(void)s1; (void)d1;
		for (j = 0; j < outer; j++) {
			if (!host_ptr(pix_addr(pd, &b), (u32)(inner * bp), 1)) return 0;
			if (((cmd & 1) || bwide) && !host_ptr(pix_addr(ps, &b), sbit ? (u32)(inner + 15) / 8u : (u32)(nsrc * bp), 0)) return 0;
			if (!bwide) { t1.x += inner; t2.x += inner; } else { ps->x += nsrc; pd->x += inner; }
			if (!((t1.flags >> 16) & 3)) { s32 pp = 64 >> bl_bpp(t1.flags); t1.x = (t1.x + pp - 1) & ~(pp - 1); }
			if (!((t2.flags >> 16) & 3)) { s32 pp = 64 >> bl_bpp(t2.flags); t2.x = (t2.x + pp - 1) & ~(pp - 1); }
			if (cmd & 0x200) { t1.x += (s32)(s16)(blit[4] & 0xFFFF); t1.y += (s32)(s16)(blit[4] >> 16); }
			if (cmd & 0x400) { u32 st = blit[0x34 >> 2]; t2.x += (s32)(s16)(st & 0xFFFF); t2.y += (s32)(s16)(st >> 16); }
		}
	}
	for (j = 0; j < outer; j++) {
		u8 *dp = host_ptr(pix_addr(dst, &b), (u32)(inner * bp), 1);
		const u8 *sp = ((cmd & 1) || bwide) ? host_ptr(pix_addr(src, &b), sbit ? (u32)(inner + 15) / 8u : (u32)(nsrc * bp), 0) : NULL;
		int i;
#ifdef GPU_MEMTRACK
		if (dp >= jag_ram && dp < jag_ram + 0x200000) gmt_range(gmt_w, (u32)(dp - jag_ram), (u32)inner);
		if (sp >= jag_ram && sp < jag_ram + 0x200000) gmt_range(gmt_r, (u32)(sp - jag_ram), (u32)nsrc);
#endif
		if (bx_dry) { }
		else if (bp > 1) {                                  /* 16 / 32 bits (screens of the menus and the intro) */
			int nb = inner * bp, q;
			if (kind == 1 && (dp + nb <= sp || sp + nb <= dp)) cpy_fwd(dp, sp, nb);
			else if (kind == 1) memmove(dp, sp, (size_t)nb);
			else if (kind == 2) {                           /* DCOMPEN: pixels that are 0 not written */
				for (i = 0; i < nb; i += bp) {
					int z = 1;
					for (q = 0; q < bp; q++) z &= sp[i + q] == 0;
					if (!z) for (q = 0; q < bp; q++) dp[i + q] = sp[i + q];
				}
			} else {                                        /* one value: the pattern, or the LFU of nothing */
				u32 v = (cmd & 0x10000) ? (bp == 2 ? (patd & 0xFFFF) : patd) : ((lfu & 1) ? 0xFFFFFFFFu : 0);
				u8 c0 = (u8)(v >> 24), c1 = (u8)(v >> 16), c2 = (u8)(v >> 8), c3 = (u8)v;
				if (bp == 2) for (i = 0; i < nb; i += 2) { dp[i] = c2; dp[i + 1] = c3; }
				else for (i = 0; i < nb; i += 4) { dp[i] = c0; dp[i + 1] = c1; dp[i + 2] = c2; dp[i + 3] = c3; }
			}
		}
		else if (kind == 1 && (dp + inner <= sp || sp + inner <= dp)) cpy_fwd(dp, sp, inner);
		else if (kind == 2) { for (i = 0; i < inner; i++) if (sp[i]) dp[i] = sp[i]; }
		else if (kind == 5) memset(dp, (cmd & 0x10000) ? (int)pat : (lfu & 1) ? 0xFF : 0, (size_t)inner);
		else if (kind == 6) {                              /* b: bit offset of the first source pixel in its byte */
			/* 8 pixels at once through the bit masks (the automap: 1-bit map -> 8 bit, 256 x 160 a frame) */
			int bg = (cmd & 0x10000008) == 0x10000000;  /* 0 bits: B_DSTD, else not written */
			u32 P = pat * 0x01010101u, D = dstd * 0x01010101u;
			if (!bx_ok) { int v, k; for (v = 0; v < 256; v++) for (k = 0; k < 8; k++) bx_mask[v][k] = (u8)(((v >> (7 - k)) & 1) ? 0xFF : 0); bx_ok = 1; }
			for (i = 0; i + 8 <= inner && !(gpu_blit_skip & 8); i += 8) {
				int o = b + i, sh = o & 7;
				u32 bits = sh ? ((u32)sp[o >> 3] << sh | (u32)sp[(o >> 3) + 1] >> (8 - sh)) & 0xFF : sp[o >> 3], m0, m1, q0, q1;
				if (!bits && !bg) continue;
				LDL(m0, bx_mask[bits]); LDL(m1, bx_mask[bits] + 4);
				if (bg) { q0 = (P & m0) | (D & ~m0); q1 = (P & m1) | (D & ~m1); }
				else { LDL(q0, dp + i); LDL(q1, dp + i + 4); q0 = (q0 & ~m0) | (P & m0); q1 = (q1 & ~m1) | (P & m1); }
				STL(dp + i, q0); STL(dp + i + 4, q1);
			}
			if (gpu_blit_skip & 8) i = 0;              /* comparisons: all pixels the old way */
			for (; i < inner; i++) {
				if ((sp[(b + i) >> 3] >> (7 - ((b + i) & 7))) & 1) dp[i] = (u8)pat;
				else if ((cmd & 0x10000008) == 0x10000000) dp[i] = (u8)dstd;   /* BKGWREN with DSTEN: the destination as it is */
			}
		}
		else if (kind == 3 || kind == 4) {                 /* bit expansion: 1 -> pattern, 0 -> nothing / B_DSTD */
			u32 P = pat * 0x01010101u, D = dstd * 0x01010101u;
			if (!bx_ok) { int v, k; for (v = 0; v < 256; v++) for (k = 0; k < 8; k++) bx_mask[v][k] = (u8)(((v >> (7 - k)) & 1) ? 0xFF : 0); bx_ok = 1; }
			for (i = 0; i + 8 <= inner; i += 8) {          /* whole source bytes: 8 pixels as two longs through a mask */
				u32 bits = sp[i >> 3], m0, m1, q0, q1;
				if (!bits && kind == 3) continue;
				LDL(m0, bx_mask[bits]); LDL(m1, bx_mask[bits] + 4);
				if (kind == 3) { LDL(q0, dp + i); LDL(q1, dp + i + 4); q0 = (q0 & ~m0) | (P & m0); q1 = (q1 & ~m1) | (P & m1); }
				else { q0 = (P & m0) | (D & ~m0); q1 = (P & m1) | (D & ~m1); }
				STL(dp + i, q0); STL(dp + i + 4, q1);
			}
			for (; i < inner; i += 8) {
				u32 bits = sp[i >> 3];
				int k, n = inner - i < 8 ? inner - i : 8;
				if (!bits && kind == 3) continue;
				for (k = 0; k < n; k++) {
					if ((bits >> (7 - k)) & 1) dp[i + k] = (u8)pat;
					else if (kind == 4) dp[i + k] = (u8)dstd;
				}
			}
		}
		else for (i = 0; i < inner; i++) {
			u32 s = 0, d = 0, out;
			int inhibit = 0;
			if (bwide) s = (u32)(sp[i >> 3] >> (7 - (i & 7))) & 1;
			else if (cmd & 1) s = sp[i];
			if (cmd & 0x8) d = dp[i];
			if (cmd & 0x10000) out = pat;
			else {
				u32 r = 0;
				if (lfu & 1) r |= ~s & ~d;
				if (lfu & 2) r |= ~s & d;
				if (lfu & 4) r |= s & ~d;
				if (lfu & 8) r |= s & d;
				out = r;
			}
			if ((cmd & 0x04000000) && !(s & 1)) {
				if (cmd & 0x10000000) out = (cmd & 0x8) ? d : dstd;
				else inhibit = 1;
			}
			if ((cmd & 0x08000000) && s == 0) inhibit = 1;
			if (!inhibit) dp[i] = (u8)out;
		}
		if (!bwide) { a1->x += inner; a2->x += inner; } else { src->x += nsrc; dst->x += inner; }
		if (!((a1->flags >> 16) & 3)) { s32 pp = 64 >> bl_bpp(a1->flags); a1->x = (a1->x + pp - 1) & ~(pp - 1); }
		if (!((a2->flags >> 16) & 3)) { s32 pp = 64 >> bl_bpp(a2->flags); a2->x = (a2->x + pp - 1) & ~(pp - 1); }
		if (cmd & 0x200) { a1->x += (s32)(s16)(blit[4] & 0xFFFF); a1->y += (s32)(s16)(blit[4] >> 16); }
		if (cmd & 0x400) { u32 st = blit[0x34 >> 2]; a2->x += (s32)(s16)(st & 0xFFFF); a2->y += (s32)(s16)(st >> 16); }
	}
	return 1;
}

u32 (*gpu_clock)(void);          /* profile clock (Amiga), NULL: none */
void (*gpu_blit_crit)(int);      /* measurements (BLITFORBID): called with 1 before and 0 after each timed blit */
int gpu_bt_tab_on;
struct gpu_bt_row gpu_bt_tab[GPU_BT_TAB];
u32 gpu_blit_time, gpu_bt_kind[3], gpu_bt_n[3], gpu_bt_max[3], gpu_bt_maxcmd[3], gpu_bt_maxcnt[3];
static void do_blit2(u32 cmd);
static void do_blit(u32 cmd)
{
	if (gpu_blit_hook) gpu_blit_hook(blit[0], blit[0x24 >> 2]);
	if (gpu_clock) {
		long f8 = gpu_blits8, ff = gpu_blits_fast;
		u32 t, d;
		if (gpu_blit_crit) gpu_blit_crit(1);     /* measurements: no task switch inside the blit */
		t = gpu_clock();
		do_blit2(cmd);
		d = gpu_clock() - t;
		if (gpu_blit_crit) gpu_blit_crit(0);
		gpu_blit_time += d;
		{ int k = gpu_blits8 != f8 ? 1 : gpu_blits_fast != ff ? 2 : 0;   /* 0 pixel model, 1 8-bit lines, 2 other fast */
		  gpu_bt_kind[k] += d; gpu_bt_n[k]++; if (d > gpu_bt_max[k]) { gpu_bt_max[k] = d; gpu_bt_maxcmd[k] = cmd; gpu_bt_maxcnt[k] = blit[0x3C >> 2]; }
		  if (gpu_bt_tab_on) {             /* by command and path: where the blit time of a game frame goes */
			int i; u32 c = blit[0x3C >> 2];
			for (i = 0; i < GPU_BT_TAB - 1 && gpu_bt_tab[i].n && (gpu_bt_tab[i].cmd != cmd || gpu_bt_tab[i].kind != k); i++) ;
			gpu_bt_tab[i].cmd = cmd; gpu_bt_tab[i].kind = k; gpu_bt_tab[i].n++; gpu_bt_tab[i].ticks += d; gpu_bt_tab[i].px += (c & 0xFFFF) * (c >> 16);
			gpu_bt_tab[i].a1 = blit[0]; gpu_bt_tab[i].a2 = blit[0x24 >> 2]; gpu_bt_tab[i].cnt = c;
		  } }
	}
	else do_blit2(cmd);
	if (gpu_poll_hook) gpu_poll_hook();
}
static u8 bx_occ[32][40];        /* the turn: 8 x 8 blocks of the noted expansion's source with a bit set */
static void bx_make(void)        /* the noted expansion after all */
{
	u32 now[64];
	if (!bx_pend.on) return;
	bx_pend.on = 0; gpu_map_made_n++;
	memcpy(now, blit, sizeof now);
	memcpy(blit, bx_pend.regs, sizeof now);
	{ int l = gpu_map_lazy; gpu_map_lazy = 0; do_blit2(bx_pend.cmd); gpu_map_lazy = l; }
	memcpy(blit, now, sizeof now);
}
static void do_blit2(u32 cmd)
{
	Ptr a1, a2, *src, *dst;
	u32 cnt = blit[0x3C >> 2];
	int inner = (int)(cnt & 0xFFFF), outer = (int)(cnt >> 16), i, j;
	u32 lfu = (cmd >> 21) & 15;
	u32 patd = blit[0x6C >> 2];
	u32 iinc = blit[0x70 >> 2];
	int bwide;
	u32 bcur = 0;
	gpu_blits++;
	if (outer == 0) outer = 1;
	gpu_blit_px += (u32)inner * (u32)outer;
	if (gpu_blit_off && (blit[0x24 >> 2] & 0xFFFFFF) != 0xF0B220 && (blit[0] & 0xFFFFFF) != 0xF0B220) return;
	a1.base = blit[0] & ~7u; a1.flags = blit[1];                /* base registers address phrases */
	a1.x = (s32)(s16)(blit[3] & 0xFFFF); a1.y = (s32)(s16)(blit[3] >> 16);
	a1.fx = blit[6] & 0xFFFF; a1.fy = blit[6] >> 16;
	a2.base = blit[0x24 >> 2] & ~7u; a2.flags = blit[0x28 >> 2];
	a2.x = (s32)(s16)(blit[0x30 >> 2] & 0xFFFF); a2.y = (s32)(s16)(blit[0x30 >> 2] >> 16);
	a2.fx = a2.fy = 0;
	if (cmd & 0x800) { src = &a1; dst = &a2; } else { src = &a2; dst = &a1; }
	if (bx_pend.on && !(cmd == 0x01800F01u && !gpu_blit_slow && !jag_rgb_on && a1.base == bx_pend.dbase
	                    && bl_bpp(a1.flags) == 3 && bl_bpp(a2.flags) == 3 && ((a1.flags >> 16) & 3) == 3
	                    && ((a2.flags >> 16) & 3) == 1 && !((a1.flags | a2.flags) & 0x1C0000) && bl_width(a1.flags) == 320))
		bx_make();                                          /* not the turn that reads it: the expansion first */
	/* overlay load (LoadOver): note which overlay is now in GPU RAM */
	if ((dst->base & 0xFFFFFF) == 0xF0B220) {
		int k;
		gpu_overlay = -1;
		for (k = 1; k < 8; k++) if (gpu_overlay_src[k] && gpu_overlay_src[k] == src->base) gpu_overlay = k;
		if (gpu_overlay < 0 && !gpu_overlay_any) gpu_fail("unknown overlay loaded from", src->base);
		gpu_overlay_last_src = src->base; gpu_overlay_last_len = (u32)(inner * outer) * (bl_bpp(src->flags) == 5 ? 4u : 2u);
		if (!gpu_blit_slow && bl_bpp(src->flags) == 5 && bl_bpp(dst->flags) == 5 && lfu == 0xC && (cmd & ~0x800u) == 0x01800001u
		    && ((src->flags | dst->flags) & 0x1F0000) == 0 && src->x == 0 && src->y == 0 && dst->x == 0 && dst->y == 0) {
			u8 *sp = host_ptr(src->base, 4u * (u32)(inner * outer), 0), *dp = host_ptr(dst->base, 4u * (u32)(inner * outer), 1);
			if (sp && dp) {                                     /* overlay copy: straight longs */
#ifdef GPU_MEMTRACK
				if (sp >= jag_ram && sp < jag_ram + 0x200000) gmt_range(gmt_r, (u32)(sp - jag_ram), 4u * (u32)(inner * outer));
#endif
				memcpy(dp, sp, 4u * (u32)(inner * outer));
				src->x += inner * outer; dst->x += inner * outer;
				blit[3] = ((u32)(u16)a1.y << 16) | (u16)a1.x;
				blit[0x30 >> 2] = ((u32)(u16)a2.y << 16) | (u16)a2.x;
				gpu_blits_fast++;
				return;
			}
		}
	}
#ifndef __mc68000__
	if (getenv("JAG_BLITLOG") && ((getenv("JAG_BLITCMD") && cmd == (u32)strtoul(getenv("JAG_BLITCMD"), 0, 16)) || ((a1.base | a2.base) & 0xFFFFFF) - 0x57C00u < 64000u || (a2.base & 0xFFFFFF) == 0x57C00 || (a1.base & 0xFFFFFF) == 0x57C00))
		fprintf(stderr, "blit cmd %08X A1 %06X f %08X px %d,%d step %08X fstep %08X inc %08X A2 %06X f %08X px %d,%d step %08X cnt %dx%d patd %08X dstd %08X\n",
		        cmd, a1.base, a1.flags, a1.x, a1.y, blit[4], blit[5], blit[7], a2.base, a2.flags, a2.x, a2.y, blit[0x34 >> 2], inner, outer, blit[0x6C >> 2], blit[0x4C >> 2]);
#endif
#ifndef __mc68000__
	if (getenv("JAG_BLITSTAT")) {                    /* histogram: destination / source base, command, depth */
		static struct { u32 d, s, c, f, n, px; } h[512]; static int nh, reg;
		u32 db = (cmd & 0x800) ? a2.base : a1.base, sb = (cmd & 0x800) ? a1.base : a2.base, df = (cmd & 0x800) ? a2.flags : a1.flags;
		int k;
		if (!(cmd & 0x7)) sb = 0;
		for (k = 0; k < nh; k++) if (h[k].d == db && h[k].s == sb && h[k].c == cmd && h[k].f == df) break;
		if (k == nh && nh < 512) { h[k].d = db; h[k].s = sb; h[k].c = cmd; h[k].f = df; nh++; }
		if (k < 512) { h[k].n++; h[k].px += (u32)inner * (u32)outer; }
		if (!reg) { reg = 1; }
		{ static u32 cnt; if (++cnt % 200000 == 0) { FILE *f = fopen(getenv("JAG_BLITSTAT"), "w");
			for (k = 0; k < nh; k++) fprintf(f, "dst %06X src %06X cmd %08X dflags %08X: %u blits %u px\n", h[k].d, h[k].s, h[k].c, h[k].f, h[k].n, h[k].px);
			fclose(f); } }
	}
#endif
	if ((cmd & 0x800) && fast_blit(cmd, inner, outer)) return;
	bwide = ((cmd & 0x04000001) == 0x04000001 && bl_bpp(src->flags) >= 3) ? 1 << bl_bpp(src->flags) : 0;
	{   /* 8-bit destination, pixel / phrase steps forwards: whole lines through pointers (the motion tracker, HUD) */
		int db = bl_bpp(dst->flags);
		int fast8 = !gpu_blit_slow && !jag_rgb_on && (db == 3 || ((db == 4 || db == 5) && !bwide && (!(cmd & 1) || bl_bpp(src->flags) == db)))
		            && (db != 3 || !(cmd & 1) || bl_bpp(src->flags) == 3 || (bl_bpp(src->flags) == 0 && (cmd & 0x0C010000) == 0x04010000))
		            && ((a1.flags >> 16) & 3) != 3 && ((a2.flags >> 16) & 3) != 3 && !((a1.flags | a2.flags) & 0x1C0000)
		            && !(cmd & 0x40000100);                    /* no SRCSHADE, no UPDA1F */
		if (fast8 && gpu_map_lazy && cmd == 0x14010E01u && bwide == 8 && src == &a1 && db == 3 && ((a2.flags >> 16) & 3) == 0
		    && ((a1.flags >> 16) & 3) == 1 && !(a2.x & 7) && !(inner & 7) && inner > 0 && bl_width(a2.flags) == 320
		    && blit[4] == (0x10000u | ((u32)(-(inner >> 3)) & 0xFFFF)) && blit[0x34 >> 2] == (0x10000u | ((u32)(-inner) & 0xFFFF))) {
			int bo;                                         /* the automap's expansion: noted, not done (bx_pend) */
			bx_pend.sline0 = host_ptr(pix_addr(&a1, &bo), 1, 0);
			if (bx_pend.sline0) {
				memcpy(bx_pend.regs, blit, sizeof bx_pend.regs); bx_pend.cmd = cmd; bx_pend.dbase = a2.base;
				bx_pend.xd = a2.x; bx_pend.yd = a2.y; bx_pend.w = inner; bx_pend.h = outer; bx_pend.spitch = bl_width(a1.flags);
				bx_pend.pat = (u8)patd; bx_pend.dstd = (u8)blit[0x4C >> 2];
				bx_dry = 1;
			}
		}
		if (fast8) fast8 = blit8_lines(cmd, &a1, &a2, src, dst, inner, outer, bwide, lfu, patd);
		if (bx_dry) { bx_dry = 0; if (fast8) { bx_pend.on = 1; gpu_map_lazy_n++; } }
		if (fast8) {
			blit[3] = ((u32)(u16)a1.y << 16) | (u16)a1.x;
			blit[6] = (a1.fy << 16) | a1.fx;
			blit[0x30 >> 2] = ((u32)(u16)a2.y << 16) | (u16)a2.x;
			gpu_blits8++;
			return;
		}
	}
	/* a line of the pattern into an 8-bit picture at A1 (XADDINC): the motion tracker's lines */
	if (cmd == 0x00010000u && !gpu_blit_slow && !jag_rgb_on && outer == 1 && inner > 0 && inner <= 1024
	    && bl_bpp(a1.flags) == 3 && ((a1.flags >> 16) & 3) == 3 && ((a2.flags >> 16) & 3) != 3) {
		s32 w = bl_width(a1.flags), x = a1.x, y = a1.y, dx = (s32)(s16)(blit[7] & 0xFFFF), dy = (s32)(s16)(blit[7] >> 16);
		u32 fx = a1.fx, fy = a1.fy, fdx = blit[8] & 0xFFFF, fdy = blit[8] >> 16;
		int ok = 1;
		for (i = 0; i < inner && ok; i++) {              /* every pixel in RAM? (no half-done line) */
			u32 a = (a1.base + (u32)(y * w + x)) & 0xFFFFFF;
			if (a >= 0x200000) ok = 0;
			fx += fdx; fy += fdy; x += dx + (s32)(fx >> 16); y += dy + (s32)(fy >> 16); fx &= 0xFFFF; fy &= 0xFFFF;
		}
		if (ok) {
			u32 m2 = (a2.flags >> 16) & 3;
			x = a1.x; y = a1.y; fx = a1.fx; fy = a1.fy;
			for (i = 0; i < inner; i++) {
				u32 a = (a1.base + (u32)(y * w + x)) & 0xFFFFFF;
				GMT_W(a);
				jag_ram[a] = (u8)patd;
				fx += fdx; fy += fdy; x += dx + (s32)(fx >> 16); y += dy + (s32)(fy >> 16); fx &= 0xFFFF; fy &= 0xFFFF;
			}
			a1.x = x; a1.y = y; a1.fx = fx; a1.fy = fy;
			if (m2 == 0 || m2 == 1) a2.x += (a2.flags & 0x80000) ? -inner : inner;   /* A2 steps with every pixel too */
			if (a2.flags & 0x40000) a2.y += (a2.flags & 0x100000) ? -inner : inner;
			if (m2 == 0 && !(a2.flags & 0x80000)) { s32 pp = 64 >> bl_bpp(a2.flags); a2.x = (a2.x + pp - 1) & ~(pp - 1); }
			blit[3] = ((u32)(u16)a1.y << 16) | (u16)a1.x;
			blit[6] = (a1.fy << 16) | a1.fx;
			blit[0x30 >> 2] = ((u32)(u16)a2.y << 16) | (u16)a2.x;
			gpu_blits_fast++;
			return;
		}
	}
	/* the automap (key 8): an 8-bit map turned by A1 stepping in fractions (XADDINC + UPDA1F) into the HUD picture at
	 * A2, 120 x 120 (~76 ms in the pixel model on the 68060); the same steps as the model, pixel by pixel */
	if (cmd == 0x01800F01u && !gpu_blit_slow && !jag_rgb_on && bl_bpp(a1.flags) == 3 && bl_bpp(a2.flags) == 3
	    && ((a1.flags >> 16) & 3) == 3 && ((a2.flags >> 16) & 3) == 1 && !((a1.flags | a2.flags) & 0x1C0000)) {
		s32 w1 = bl_width(a1.flags), w2 = bl_width(a2.flags);
		s32 dx = (s32)(s16)(blit[7] & 0xFFFF), dy = (s32)(s16)(blit[7] >> 16);
		u32 fdx = blit[8] & 0xFFFF, fdy = blit[8] >> 16;
		int bx_occ_ok = 0;
		if (bx_pend.on && bx_pend.w <= 8 * 40 && bx_pend.h <= 8 * 32 && !(gpu_blit_skip & 16)) {   /* blocks of the map with bits */
			int bw = bx_pend.w >> 3, by, bxx, r;
			for (by = 0; by * 8 < bx_pend.h; by++)
				for (bxx = 0; bxx < bw; bxx++) {
					u8 o = 0;
					for (r = 0; r < 8 && by * 8 + r < bx_pend.h; r++) o |= bx_pend.sline0[(by * 8 + r) * bx_pend.spitch + bxx];
					bx_occ[by][bxx] = o;
				}
			bx_occ_ok = 1;
		}
		for (j = 0; j < outer; j++) {
			s32 x = a1.x, y = a1.y;
			u32 fx = a1.fx, fy = a1.fy, da = (a2.base + (u32)(a2.y * w2 + a2.x)) & 0xFFFFFF, sb = a1.base & 0xFFFFFF;
			s32 so = y * w1 + x;                       /* source offset, kept up to date with x and y */
			if (da + (u32)inner <= 0x200000u) {
				u8 *dp = jag_ram + da;
#ifdef GPU_MEMTRACK
				gmt_range(gmt_w, da, (u32)inner);
#endif
				/* positions are linear along the line (16.16 steps), so the lowest and highest source address are at
				 * its two ends: both in RAM -> no test per pixel, x and y as 16.16 numbers */
				{
					u32 X = (u32)x << 16 | fx, Y = (u32)y << 16 | fy, DX = (u32)dx << 16 | fdx, DY = (u32)dy << 16 | fdy;
					u32 Xe = X + (u32)(inner - 1) * DX, Ye = Y + (u32)(inner - 1) * DY;
					s32 xa = (s16)(X >> 16), xb = (s16)(Xe >> 16), ya = (s16)(Y >> 16), yb = (s16)(Ye >> 16);
					s32 lo = (ya < yb ? ya : yb) * w1 + (xa < xb ? xa : xb), hi = (ya > yb ? ya : yb) * w1 + (xa > xb ? xa : xb);
					s32 span = (s32)(inner - 1);
					/* the ends say it all only when neither coordinate wraps in 16 bits along the line */
					int lin = inner > 0 && x == (s16)x && y == (s16)y
					    && x + span * (dx + 1) == (s16)(x + span * (dx + 1)) && x + span * dx == (s16)(x + span * dx)
					    && y + span * (dy + 1) == (s16)(y + span * (dy + 1)) && y + span * dy == (s16)(y + span * dy);
					if (bx_pend.on && !lin) bx_make();
					if (bx_pend.on) {
						/* the map's bits themselves: inside the expansion's rectangle a bit of the 1-bit map gives the
						 * pattern or the background colour, outside it the buffer as it is (the cleared edges) */
						const u8 *sl = bx_pend.sline0;
						const s32 xd = bx_pend.xd, yd = bx_pend.yd, sp = bx_pend.spitch;
						const u32 pw = (u32)bx_pend.w, ph = (u32)bx_pend.h;
						const u8 c1 = bx_pend.pat, c0 = bx_pend.dstd;
						const u32 cx = (u32)(c0 ^ c1);
						const int sps = sp == 64 ? 6 : sp == 32 ? 5 : sp == 128 ? 7 : -1;   /* source pitch as a shift */
						/* most of the map is empty: bx_occ says which 8 x 8 blocks of it have a bit set.  A step is at most
						 * one pixel each way, so from a pixel of an empty block the next min(pixels to its edge in x, in y)
						 * samples lie in it too: filled at once */
						const int skip_ok = bx_occ_ok && (s32)DX >= -0x10000 && (s32)DX <= 0x10000 && (s32)DY >= -0x10000 && (s32)DY <= 0x10000;
						for (i = 0; i < inner; ) {
							s32 xs = (s16)(X >> 16), ys = (s16)(Y >> 16);
							u32 ux = (u32)(xs - xd), uy = (u32)(ys - yd);
							if (ux < pw && uy < ph) {
								if (skip_ok && !bx_occ[uy >> 3][ux >> 3]) {
									s32 nx = (s32)DX < 0 ? (s32)(ux & 7) : DX ? 7 - (s32)(ux & 7) : 255;
									s32 ny = (s32)DY < 0 ? (s32)(uy & 7) : DY ? 7 - (s32)(uy & 7) : 255;
									s32 run = (nx < ny ? nx : ny) + 1;
									if (run > inner - i) run = inner - i;
									memset(dp + i, c0, (size_t)run);
									X += (u32)run * DX; Y += (u32)run * DY; i += run;
									continue;
								}
								{   /* no branch on the bit (the dotted fill of the map cannot be predicted), no multiply */
									u32 o = sps >= 0 ? (uy << sps) : uy * (u32)sp;
									s32 m = (s32)(s8)(sl[o + (ux >> 3)] << (ux & 7)) >> 7;     /* 0 or -1 */
									dp[i] = (u8)(c0 ^ (cx & (u32)m));
								}
							}
							else { u32 sa = sb + (u32)(ys * w1 + xs); dp[i] = sa < 0x200000u ? jag_ram[sa] : g_rd8(sa); }
							X += DX; Y += DY; i++;
						}
						x = (s16)(X >> 16); y = (s16)(Y >> 16); fx = X & 0xFFFF; fy = Y & 0xFFFF;
						goto rot_line_done;
					}
					if (lin && lo >= 0 && sb + (u32)hi < 0x200000u) {
						const u8 *s0 = jag_ram + sb;
						for (i = 0; i < inner; i++) {
							dp[i] = s0[(s32)(s16)(Y >> 16) * w1 + (s32)(s16)(X >> 16)];
							X += DX; Y += DY;
						}
						x = (s16)(X >> 16); y = (s16)(Y >> 16); fx = X & 0xFFFF; fy = Y & 0xFFFF;
						goto rot_line_done;
					}
				}
				for (i = 0; i < inner; i++) {
					u32 sa = sb + (u32)so, cx, cy;
					dp[i] = sa < 0x200000u ? jag_ram[sa] : g_rd8(sa);
					fx += fdx; fy += fdy; cx = fx >> 16; cy = fy >> 16; fx &= 0xFFFF; fy &= 0xFFFF;
					x += dx + (s32)cx; y += dy + (s32)cy; so += dx + (s32)cx + (dy + (s32)cy) * w1;
				}
			} else {
				if (bx_pend.on) bx_make();
				for (i = 0; i < inner; i++, da++) {
					u32 sa = (a1.base + (u32)(y * w1 + x)) & 0xFFFFFF, v = sa < 0x200000u ? jag_ram[sa] : g_rd8(sa);
					g_wr8(da, (u8)v);
					fx += fdx; fy += fdy; x += dx + (s32)(fx >> 16); y += dy + (s32)(fy >> 16); fx &= 0xFFFF; fy &= 0xFFFF;
				}
			}
rot_line_done:
			a1.x = x; a1.y = y; a1.fx = fx; a1.fy = fy; a2.x += inner;
			{   /* UPDA1F, UPDA1, UPDA2 */
				u32 fs = blit[5], ffx = a1.fx + (fs & 0xFFFF), ffy = a1.fy + (fs >> 16);
				a1.x += (s32)(ffx >> 16); a1.y += (s32)(ffy >> 16); a1.fx = ffx & 0xFFFF; a1.fy = ffy & 0xFFFF;
			}
			a1.x += (s32)(s16)(blit[4] & 0xFFFF); a1.y += (s32)(s16)(blit[4] >> 16);
			{ u32 st = blit[0x34 >> 2]; a2.x += (s32)(s16)(st & 0xFFFF); a2.y += (s32)(s16)(st >> 16); }
		}
		blit[3] = ((u32)(u16)a1.y << 16) | (u16)a1.x;
		blit[6] = (a1.fy << 16) | a1.fx;
		blit[0x30 >> 2] = ((u32)(u16)a2.y << 16) | (u16)a2.x;
		bx_pend.on = 0;                                     /* the expansion was read, it is not needed any more */
		gpu_blits_fast++;
		return;
	}
#ifndef __mc68000__
	if (getenv("JAG_MODELSTAT")) {                   /* blits that reach the pixel model */
		static struct { u32 c, f1, f2, d, cnt, n, px; } h[256]; static int nh; static u32 tot;
		int k;
		u32 db = dst->base & 0xFFFFFF;
		for (k = 0; k < nh; k++) if (h[k].c == cmd && h[k].f1 == a1.flags && h[k].f2 == a2.flags && h[k].d == db && h[k].cnt == cnt) break;
		if (k == nh && nh < 256) { h[k].c = cmd; h[k].f1 = a1.flags; h[k].f2 = a2.flags; h[k].d = db; h[k].cnt = cnt; nh++; }
		if (k < 256) { h[k].n++; h[k].px += (u32)inner * (u32)outer; }
		if (++tot % 2000 == 0) { FILE *f = fopen(getenv("JAG_MODELSTAT"), "w");
			for (k = 0; k < nh; k++) fprintf(f, "cmd %08X A1f %08X A2f %08X dst %06X cnt %08X: %u blits %u px\n", h[k].c, h[k].f1, h[k].f2, h[k].d, h[k].cnt, h[k].n, h[k].px);
			fclose(f); }
	}
#endif
	for (j = 0; j < outer; j++) {
		for (i = 0; i < inner; i++) {
			u32 s = 0, d = 0, out, pat;
			int depth = bl_bpp(dst->flags), inhibit = 0;
			pat = patd;
			if (depth == 4) pat = patd & 0xFFFF;
			if (depth == 3) pat = patd & 0xFF;
			if (bwide) {                                    /* BCOMPEN from a source of 8+ bits: one bit per pixel, MSB first */
				int b = i % bwide;
				if (b == 0) bcur = pix_read(src);
				s = (bcur >> (bwide - 1 - b)) & 1;
			} else if (cmd & 0x1) s = pix_read(src);
			if (cmd & 0x8) d = pix_read(dst);
			if (cmd & 0x40000000) {                         /* SRCSHADE */
				int y = (int)(s & 0xFF) + (int)(s8)((iinc >> 16) & 0xFF);
				if (y < 0) y = 0;
				if (y > 255) y = 255;
				s = (s & 0xFF00) | (u32)y;
			}
			if (cmd & 0x10000) out = pat;                    /* PATDSEL */
			else {
				u32 r = 0;
				if (lfu & 1) r |= ~s & ~d;
				if (lfu & 2) r |= ~s & d;
				if (lfu & 4) r |= s & ~d;
				if (lfu & 8) r |= s & d;
				out = r;
			}
			if (cmd & 0x04000000) {                          /* BCOMPEN */
				if (!(s & 1)) {                              /* BKGWREN: write the destination data (B_DSTD without DSTEN) */
					if (cmd & 0x10000000) out = (cmd & 0x8) ? d : (depth == 4 ? blit[0x4C >> 2] & 0xFFFF : depth == 3 ? blit[0x4C >> 2] & 0xFF : blit[0x4C >> 2]);
					else inhibit = 1;
				}
			}
			if ((cmd & 0x08000000) && s == 0) inhibit = 1;   /* DCOMPEN */
			if (!inhibit) pix_write(dst, out);
			if (!bwide || i % bwide == bwide - 1 || i == inner - 1) {
				if (src == &a1 || !bwide) step_inner(&a1, 1, blit[7], blit[8]);
				if (src == &a2 || !bwide) step_inner(&a2, 0, 0, 0);
			}
			if (bwide) { if (dst == &a1) step_inner(&a1, 1, blit[7], blit[8]); else step_inner(&a2, 0, 0, 0); }
		}
		/* XADDPHR: the blitter works in phrases, so at the end of a line the pointer stands at the next phrase
		 * boundary (the game sets its steps for that: 44 pixels from x 250 at 8 bpp, step -46) */
		if (!((a1.flags >> 16) & 3) && !(a1.flags & 0x80000)) { s32 pp = 64 >> bl_bpp(a1.flags); a1.x = (a1.x + pp - 1) & ~(pp - 1); }
		if (!((a2.flags >> 16) & 3) && !(a2.flags & 0x80000)) { s32 pp = 64 >> bl_bpp(a2.flags); a2.x = (a2.x + pp - 1) & ~(pp - 1); }
		if (cmd & 0x100) {                                  /* UPDA1F */
			u32 fs = blit[5];
			u32 fx = a1.fx + (fs & 0xFFFF), fy = a1.fy + (fs >> 16);
			a1.x += (s32)(fx >> 16); a1.y += (s32)(fy >> 16);
			a1.fx = fx & 0xFFFF; a1.fy = fy & 0xFFFF;
		}
		if (cmd & 0x200) { a1.x += (s32)(s16)(blit[4] & 0xFFFF); a1.y += (s32)(s16)(blit[4] >> 16); }
		if (cmd & 0x400) { u32 st = blit[0x34 >> 2]; a2.x += (s32)(s16)(st & 0xFFFF); a2.y += (s32)(s16)(st >> 16); }
	}
	blit[3] = ((u32)(u16)a1.y << 16) | (u16)a1.x;
	blit[6] = (a1.fy << 16) | a1.fx;
	blit[0x30 >> 2] = ((u32)(u16)a2.y << 16) | (u16)a2.x;
}
