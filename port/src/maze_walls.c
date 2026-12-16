/* maze_walls.c - DrawWalls of the AvP maze renderer written directly in C (see maze_fast.c for the mechanism).
 * A file of its own, linked after the hot code: on the 68060 the place of code in memory changes the speed
 * of everything (8 KB instruction cache), so new code goes to the end. */
#include <string.h>
#include <stdlib.h>
#include "jag_gpu.h"
#include "maze_fast.h"
#include "maze_int.h"

/* ---- DrawWalls (MAZE2.GAS, overlay 2 at $F03220) ----------------------------------------------
 * Written from the disassembly of the cartridge's overlay 2 (the source of August 1994 is the same
 * routine), register by register: the scan through the map per screen column (MazePiece, scan_loop,
 * hit_right / hit_top, restart_scan with the z-clip lists for DrawSprites) and DrawColumn with all wall
 * kinds of the jump table.  The column blits go through the blitter model (gpu_blit_go) with the same
 * register values, so pixels, blitter state, alternate registers, GPU RAM (stack) and RAM (clip lists) are
 * those the GPU code leaves.  The code in GPU RAM is checked (sum without the 14 per-level movei, jump
 * table): a different program = the GPU code. */
#define DRAWWALLS_PC 0xF03220u
#define O2_SUM       0x24E8507Au
#define CMD_COL      0x41802801u   /* SRCEN|DSTA2|LFU_SOURCE|SRCSHADE|ZBUFF */
#define Z_MAX2       0x40000u

enum { WF_WALL, WF_WINW, WF_WIN, WF_CSBW, WF_CSB, WF_CSWW, WF_CSW, WF_CSP, WF_BUP, WF_CUP, WF_BUBW, WF_BUB, WF_CUBW, WF_CUB, WF_N };
static const u32 wfix_at[WF_N] = { 0xF0359A, 0xF03646, 0xF0364C, 0xF03736, 0xF0373C, 0xF03872, 0xF03878, 0xF038D2,
	0xF03926, 0xF039C0, 0xF03A88, 0xF03A8E, 0xF03B0E, 0xF03B14 };
enum { WK_PLAIN, WK_WIN, WK_CSB, WK_CSP, WK_CSW, WK_BUP, WK_CUP, WK_BUB, WK_CUB, WK_UNKNOWN, WK_SINGLES, WK_N };
static const u32 wkind_at[WK_N] = { 0xF03594, 0xF03646, 0xF03712, 0xF038AE, 0xF0384E, 0xF03902, 0xF0399C, 0xF03A60,
	0xF03AE6, 0xF03C98, 0xF03630 };

static struct {
	u32 col, yhalf, sph16, mw;          /* r14, alt screen_yhalf, sprite_half16, maze_width */
	u32 ct, cb;                         /* clip_top r18, clip_bottom r19 */
	u32 hit_ptr, y_inc, scol;           /* r21, r17, sprite_col r15 */
	u32 a0, a7, a9, a19, a20, a21;      /* alternate registers this code writes */
	u32 fix[WF_N];
	u8 kind[16];
	u32 rem;                            /* GPU remainder after the last div */
	int columns;                        /* DrawColumn calls */
} w;

static u32 gdiv(u32 d, u32 s)
{
	if (s && !gpu_divoff) { u32 q = d / s; w.rem = d - q * s; return q; }
	return gpu_divide(d, s, &w.rem);
}
static u32 cneg(u32 v, u32 s) { u32 m = (u32)((s32)s >> 31); return (v ^ m) - m; }   /* mneg / sharq+xor+sub */
/* window edge in sprite pixels -> screen lines, rounded away from 0 */
static u32 wscale(u32 v) { u32 s = v; v = gdiv(absu(v) << 17, w.y_inc); v = (v + 1) >> 1; return cneg(v, s); }
static u32 sext8(u32 v) { return (u32)(s32)(s8)(u8)v; }

long maze_wall_kinds[16];        /* test: DrawColumn calls per wall kind */

static int o2_same(void)
{
	static u8 known[0xAC0];          /* the overlay as last checked (with its per-level movei values) */
	static int known_ok;
	u32 h = 0x811C9DC5u, a;
	int i, k;
	if (known_ok && !memcmp(known, gpu_ram + 0x220, sizeof known)) return 1;
	known_ok = 0;
	for (i = 0; i < WF_N; i++) if (gpu_ram[(wfix_at[i] & 0xFFF)] >> 2 != 38) return 0;           /* movei */
	for (a = 0xF03220; a < 0xF03CE0; a++) {
		u32 b = gpu_ram[a & 0xFFF];
		for (i = 0; i < WF_N; i++) if (a >= wfix_at[i] + 2 && a < wfix_at[i] + 6) b = 0;
		h = (h ^ b) * 0x01000193u;
	}
	if (h != O2_SUM) return 0;
	for (i = 0; i < 16; i++) {
		u32 t = JG_LD32(gpu_ram + ((0xF03CA0 + 4 * i) & 0xFFF));
		for (k = 0; k < WK_N && wkind_at[k] != t; k++) ;
		if (k == WK_N) return 0;
		w.kind[i] = (u8)k;
	}
	for (i = 0; i < WF_N; i++) w.fix[i] = movei_at(wfix_at[i]);
	memcpy(known, gpu_ram + 0x220, sizeof known);
	known_ok = 1;
	return 1;
}

/* A2_PIXEL, A1_FPIXEL, A1_PIXEL for a column piece starting at line ds (blit_col / re_cdoors) */
static void col_setup(u32 ds)
{
	u32 r0 = (ds << 1) + 1, r1 = r0, r2, r3;
	B(R_A2PIX) = ((w.yhalf + ds) << 16) | w.col;
	r0 = absu(r0);
	r3 = w.y_inc >> 16;
	r2 = mult(r0, w.y_inc); r3 = mult(r0, r3);
	r2 >>= 1; r3 <<= 15; r2 += r3;
	r3 = w.sph16 + cneg(r2, r1);
	B(R_A1FPIX) = (r3 >> 16) | (r3 << 16);
	B(R_A1PIX) = (r3 & 0xFFFF0000u) | w.scol;
}
/* a column blit done here (the fast_blit rules of jag_gpu.c for this one kind): A1 = texture 128 wide (XADDINC),
 * A2 = screen column (XADD0|YADD1, 320 wide), SRCSHADE; the registers are left as the blitter leaves them.
 * 0: not this case, the model does it. */
#ifdef AVP_ASM_BLIT
void avp_tex16(u16 *dst, s32 dstep, const u16 *tex, s32 X, s32 Y, s32 sx, s32 sy, s32 n, s32 sh1, const u8 *shade, s32 mode, const u16 *lut);
void avp_col16(u16 *dst, const u16 *texcol, s32 Y, s32 sy, s32 n, const u8 *shade);
void avp_col16t(u16 *dst, const u16 *col, s32 Y, s32 sy, s32 n, const u8 *shade);
extern int gpu_blit_asm;
#endif
int maze_col_direct = 1;         /* 0: every column through gpu_blit_go (comparison) */
long maze_col_fast;
extern u32 gpu_blit_px;
extern int gpu_blit_off, gpu_blit_slow, gpu_blit_skip;
#ifndef __mc68000__
#include <stdio.h>
#include <stdlib.h>
/* PC test (JAG_TEXWATCH=1): do the wall textures in RAM change while the game runs? */
static struct { u32 base, sum, cols, seen; } tw[256];
static int tw_n, tw_on = -1;
static long tw_frame;
static u32 tw_sum(u32 base) { u32 s = 0, i; for (i = 0; i < 0x10000 && base + i + 4 <= 0x200000; i += 4) s = (s << 1 | s >> 31) ^ (u32)(jag_ram[base + i] << 24 | jag_ram[base + i + 1] << 16 | jag_ram[base + i + 2] << 8 | jag_ram[base + i + 3]); return s; }
static void tw_note(u32 base)
{
	int i;
	if (tw_on < 0) tw_on = getenv("JAG_TEXWATCH") != NULL;
	if (!tw_on) return;
	for (i = 0; i < tw_n; i++) if (tw[i].base == base) { tw[i].cols++; return; }
	if (tw_n < 256) { tw[tw_n].base = base; tw[tw_n].sum = base < 0x200000 ? tw_sum(base) : 0; tw[tw_n].cols = 1; tw[tw_n].seen = (u32)tw_frame; tw_n++;
		fprintf(stderr, "[texwatch] frame %ld: new texture $%06X (%d known)\n", tw_frame, base, tw_n); }
}
static void tw_check(void)
{
	int i;
	tw_frame++;
	if (tw_on <= 0) return;
	for (i = 0; i < tw_n; i++) if (tw[i].base < 0x200000) { u32 s = tw_sum(tw[i].base); if (s != tw[i].sum) { fprintf(stderr, "[texwatch] frame %ld: texture $%06X CHANGED\n", tw_frame, tw[i].base); tw[i].sum = s; } }
}
#else
#define tw_note(b)
#define tw_check()
#endif
/* ---- wall textures laid out by columns -------------------------------------------------
 * A wall column reads one texel column downwards: in the game's texture (128 texels a row, 256 bytes) every texel
 * is in another cache line, and rows 256 bytes apart use only 8 of the 68060 data cache's 128 sets, so most reads
 * miss.  tex_cols() keeps a copy of the 64 KB at a texture base turned by 90 degrees (texel (x, row) at
 * [x * 256 + row]): the same column is then 512 bytes in a row.  The copies are thrown away when a level starts
 * (maze_tex_reset, at InitMaze) and each one is checked against the game's memory all the time, 2 KB per frame
 * (block sums kept from the build): a changed texture is built again, one that keeps changing is left alone. */
#define TC_MAX 8
#define TC_BLK 32                /* 2 KB blocks of the 64 KB */
int maze_tex_cols = 1;           /* 0: every column from the game's texture (comparison) */
long maze_tex_built, maze_tex_stale, maze_tex_px;
static struct { u32 base; u16 *t; u32 sum[TC_BLK]; int next, bad; } tc[TC_MAX];
static int tc_n;
void maze_tex_reset(void) { int i; for (i = 0; i < tc_n; i++) tc[i].base = 0xFFFFFFFFu; tc_n = 0; }
static u32 tc_sum(const u8 *p)             /* 2 KB */
{
	u32 s = 0;
	int i;
#if defined(__mc68000__)
	const u32 *q = (const u32 *)p;
	for (i = 0; i < 512; i += 4) { s = (s << 1 | s >> 31) ^ q[i]; s = (s << 1 | s >> 31) ^ q[i + 1]; s = (s << 1 | s >> 31) ^ q[i + 2]; s = (s << 1 | s >> 31) ^ q[i + 3]; }
#else
	for (i = 0; i < 2048; i += 4) s = (s << 1 | s >> 31) ^ ((u32)p[i] << 24 | (u32)p[i + 1] << 16 | (u32)p[i + 2] << 8 | p[i + 3]);
#endif
	return s;
}
static void tc_build(int k, const u8 *sp)
{
	u16 *t = tc[k].t;
	int g, r, i;
	for (g = 0; g < 128; g += 8)             /* 8 texel columns = one cache line of every texture row */
		for (r = 0; r < 256; r++) {
			const u8 *q = sp + 2 * (r * 128 + g);
			for (i = 0; i < 8; i++) t[(g + i) * 256 + r] = (u16)(q[2 * i] << 8 | q[2 * i + 1]);
		}
	for (i = 0; i < TC_BLK; i++) tc[k].sum[i] = tc_sum(sp + 2048 * i);
	tc[k].next = 0;
	maze_tex_built++;
}
/* the copy by columns of the texture at sbase (sp, at least 64 KB), or NULL */
static const u16 *tex_cols(u32 sbase, const u8 *sp)
{
	int k;
	for (k = 0; k < tc_n; k++) if (tc[k].base == sbase) return tc[k].bad < 3 ? tc[k].t : NULL;
	if (tc_n == TC_MAX) return NULL;
	if (!tc[k].t && !(tc[k].t = (u16 *)malloc(128 * 256 * 2))) return NULL;
	tc[k].base = sbase; tc[k].bad = 0; tc_n++;
	tc_build(k, sp);
	return tc[k].t;
}
/* once a frame: the next 2 KB of every copy against the game's memory */
static void tex_check(void)
{
	int k;
	for (k = 0; k < tc_n; k++) {
		const u8 *sp;
		u32 b = tc[k].base;
		if (tc[k].bad >= 3) continue;
		if (b < 0x200000u - 0x10000u) sp = jag_ram + b;
		else if (b >= 0x800000u && b - 0x800000u + 0x10000u <= jag_rom_size) continue;   /* the cartridge does not change */
		else continue;
		if (tc_sum(sp + 2048 * tc[k].next) != tc[k].sum[tc[k].next]) { maze_tex_stale++; tc[k].bad++; tc_build(k, sp); }
		else tc[k].next = (tc[k].next + 1) % TC_BLK;
	}
}

static int col_direct(u32 n)
{
	u32 a2 = B(R_A2PIX), a2b = B(R_A2BASE) & 0xFFFFF8u, sbase = B(R_A1BASE) & 0xFFFFF8u, slim, a1p = B(R_A1PIX), a1f = B(R_A1FPIX);
	s32 x = (s32)(s16)(a2 & 0xFFFF), y = (s32)(s16)(a2 >> 16), X, Y, sx, sy, X1, Y1, imin, imax;
	u8 *dp;
	const u8 *sp, *cl;
	if (!maze_col_direct || gpu_blit_off || gpu_blit_slow || gpu_blit_skip || n == 0 || n > 1024) return 0;
	if (B(R_A2FLAGS) != 0x00064220u || B(R_A1FLAGS) != 0x00073820u || a2b >= 0x200000u) return 0;
	if (x < 0 || x >= SCREEN_PIXWIDTH || y < 0) return 0;
	if (a2b + 2u * ((u32)(y + (s32)n - 1) * SCREEN_PIXWIDTH + (u32)x) + 2u > 0x200000u) return 0;
	dp = jag_ram + a2b + 2u * ((u32)y * SCREEN_PIXWIDTH + (u32)x);
	if (jag_rgb_dst(a2b + 2u * ((u32)y * SCREEN_PIXWIDTH + (u32)x))) return 0;     /* RGB=ON: the model */
	tw_note(sbase);
	if (sbase < 0x200000u) { sp = jag_ram + sbase; slim = 0x200000u - sbase; }
	else if (sbase >= 0x800000u && sbase - 0x800000u < jag_rom_size) { sp = jag_rom + (sbase - 0x800000u); slim = jag_rom_size - (sbase - 0x800000u); }
	else return 0;
	X = (s32)((a1p << 16) | (a1f & 0xFFFF)); Y = (s32)((a1p & 0xFFFF0000u) | (a1f >> 16));
	sx = (s32)((B(R_A1INC) << 16) | (B(R_A1FINC) & 0xFFFF)); sy = (s32)((B(R_A1INC) & 0xFFFF0000u) | (B(R_A1FINC) >> 16));
	if (!(sx > -(1 << 19) && sx < (1 << 19) && sy > -(1 << 19) && sy < (1 << 19)
	      && X > -(1 << 30) && X < (1 << 30) && Y > -(1 << 30) && Y < (1 << 30))) return 0;
	X1 = X + sx * ((s32)n - 1); Y1 = Y + sy * ((s32)n - 1);
	{
		s32 xmin = (X < X1 ? X : X1) >> 16, xmax = (X < X1 ? X1 : X) >> 16;
		s32 ymin = (Y < Y1 ? Y : Y1) >> 16, ymax = (Y < Y1 ? Y1 : Y) >> 16;
		imin = (ymin << 7) + xmin; imax = (ymax << 7) + xmax;
		if (imin < 0 || imax >= 32768 || (u32)imax * 2u + 2u > slim) return 0;
		cl = gpu_clampt + 256 + (s32)(s8)((B(R_IINC) >> 16) & 0xFF);
		{
			const u16 *t = NULL;
			int done = 0;
			if (maze_tex_cols && sx == 0 && xmin >= 0 && xmin < 128 && ymin >= 0 && ymax < 256 && slim >= 0x10000u) t = tex_cols(sbase, sp);
			if (t) maze_tex_px += n;
#ifdef AVP_ASM_BLIT
			if (gpu_blit_asm == 1) {
				if (t) avp_col16t((u16 *)dp, t + xmin * 256, Y, sy, (s32)n, cl);
				else if (sx == 0 && xmin >= 0 && xmin < 128 && ymin >= 0 && ymax < 256)
					avp_col16((u16 *)dp, (const u16 *)(sp + 2u * (u32)xmin), Y, sy, (s32)n, cl);
				else avp_tex16((u16 *)dp, 2 * SCREEN_PIXWIDTH, (const u16 *)sp, X, Y, sx, sy, (s32)n, 7, cl, 1, NULL);
				done = 1;
			}
#endif
			if (!done && t) {                /* C loop from the copy by columns (PC: the same pixels as below) */
				s32 k = (s32)n, y0 = Y;
				const u16 *c = t + xmin * 256;
				while (k--) {
					u32 v = c[y0 >> 16];
					JG_ST16(dp, (v & 0xFF00) | cl[v & 0xFF]);
					dp += 2 * SCREEN_PIXWIDTH; y0 += sy;
				}
			} else if (!done) {
				s32 k = (s32)n, x0 = X, y0 = Y;
				while (k--) {
					u32 v = JG_LD16(sp + 2u * (u32)(((y0 >> 16) << 7) + (x0 >> 16)));
					JG_ST16(dp, (v & 0xFF00) | cl[v & 0xFF]);
					dp += 2 * SCREEN_PIXWIDTH; x0 += sx; y0 += sy;
				}
			}
		}
	}
	if (maze_cov_scr == jag_ram + a2b) {         /* rows this column covers (floor and ceiling are drawn after the walls) */
		u32 *c = maze_cov[x];
		maze_cov_any = 1;
		s32 r = y, e = y + (s32)n;
		if (e > 256) e = 256;
		while (r < e) {
			s32 b = r & 31, m = e - r < 32 - b ? e - r : 32 - b;
			c[r >> 5] |= (m == 32 ? 0xFFFFFFFFu : (1u << m) - 1u) << b;
			r += m;
		}
	}
	X += sx * (s32)n; Y += sy * (s32)n;
	B(R_A1PIX) = ((u32)Y & 0xFFFF0000u) | ((u32)X >> 16);
	B(R_A1FPIX) = ((u32)Y << 16) | ((u32)X & 0xFFFF);
	B(R_A2PIX) = ((u32)(u16)(y + (s32)n) << 16) | (u16)x;
	gpu_blits++; gpu_blits_fast++; gpu_blit_px += n; maze_col_fast++;
	return 1;
}
extern u32 (*gpu_clock)(void);
static void col_blit(u32 n)
{
	u32 t0 = gpu_clock ? gpu_clock() : 0;
	B(R_COUNT) = n | 0x10000u;
	B(R_CMD) = CMD_COL;
	if (!col_direct(n)) gpu_blit_go(CMD_COL);
	if (gpu_clock) maze_ticks[3] += gpu_clock() - t0;
}
static void blit_col(u32 n, u32 ds) { col_setup(ds); col_blit(n); }
/* "A1_PIXEL is in fact read at A1_FLAGS" ($F02204): the pointer where the last blit stopped (centred doors) */
static u32 rd_a1_port(void) { return B(R_A1PIX); }

/* OPEN_DOOR: how far the door at hit_ptr is open (pixels) */
static u32 open_door(void)
{
	u32 hp = w.hit_ptr, s = hp & 3, r2;
	hp = (hp & ~3u) + 6 + (s & 1);
	if (s & 2) { r2 = 8; if (s & 1) r2 = mult(w.mw, 8); hp += r2; }
	return G_RD8(hp);
}

/* the 4-edge clip of windows: top edges against clip_top, then bottom against clip_bottom */
#define CLIP4(a, b, c, d) do { \
	if (NEG(a - w.ct)) { a = w.ct; if (NEG(b - w.ct)) { b = w.ct; if (NEG(c - w.ct)) { c = w.ct; if (NEG(d - w.ct)) d = w.ct; } } } \
	if (NEG(w.cb - d)) { d = w.cb; if (NEG(w.cb - c)) { c = w.cb; if (NEG(w.cb - b)) { b = w.cb; if (NEG(w.cb - a)) a = w.cb; } } } \
	} while (0)

/* DrawColumn: r0 sprite coordinate, r1 distance, r3 wall byte; zs / ys = z_step / y_step (saved by bub / cub) */
static void wall_column(u32 r0, u32 r1, u32 r3, u32 zs, u32 ys)
{
	u32 r2, ds, de, wt, wb, xt, xb, hp, yi;
	w.columns++;
	yi = r1; w.a19 = r1;
	yi = (yi << 1) & ~1u;
	wt = w.ct; wb = w.cb;
	if (!yi) goto done_wall;
	if (r3 & 0x80) r0 = ~r0;
	r3 &= 0x7F;
	w.scol = r0 >> 25;
	w.y_inc = yi;
	B(R_IINC) = z2iinc(yi);
	B(R_A1FINC) = yi << 16;
	B(R_A1INC) = (yi >> 16) << 16;
	ds = gdiv(w.sph16 << 1, yi);
	r2 = r3;
	{
		int kind = w.kind[(r3 >> 3) & 15];
		maze_wall_kinds[kind]++;
		r3 &= 7;
		switch (kind) {
		case WK_PLAIN:
			r3 = w.fix[WF_WALL] + (((r2 - 1) << 27) >> 12);
			goto common_plain;
		case WK_SINGLES:
			if (w.scol & 0x40) return;
			if (G_RD8(w.hit_ptr) & 0x80) w.scol ^= 0x7F;
			/* fall through: win_draw */
		case WK_WIN:
			r2 = w.fix[WF_WINW] + (r3 << 8); r3 = (r3 << 15) + w.fix[WF_WIN];
			goto common_win;
		case WK_CSB: {
			u32 o;
			hp = open_door();
			r2 = w.fix[WF_CSBW] + (r3 << 8); r3 = (r3 << 15) + w.fix[WF_CSB];
			o = hp; if (w.scol & 0x40) o = 0u - o;
			w.a0 = o;
			if ((w.scol ^ (o + w.scol)) & 0x40) goto common_win;
			goto just_clip;     /* returns to re_cdoors */
		}
		case WK_CSW: case WK_CSP: {
			u32 o, s = w.scol;
			hp = open_door();
			if (kind == WK_CSW) { r2 = w.fix[WF_CSWW] + (r3 << 8); r3 = (r3 << 15) + w.fix[WF_CSW]; }
			else r3 = (r3 << 15) + w.fix[WF_CSP];
			o = hp; if (w.scol & 0x40) o = 0u - o;
			w.scol += o;
			if ((s ^ w.scol) & 0x40) return;
			if (kind == WK_CSW) goto common_win;
			goto common_plain;
		}
		case WK_BUP:
			hp = open_door();
			r3 = (r3 << 15) + w.fix[WF_BUP];
			r3 += hp << 8;
			ds = (ds + 1) >> 1; de = ds; ds = 0u - ds;
			{
				u32 s = w.sph16 - (hp << 16);
				wt = absu(s << 1);
				wt = gdiv(wt, yi); wt = (wt + 1) >> 1; wt = cneg(wt, s);
			}
			B(R_A1BASE) = r3;
			if (NEG(ds - w.ct)) { ds = w.ct; if (NEG(wt - w.ct)) { wt = w.ct; if (NEG(de - w.ct)) de = w.ct; } }
			if (NEG(w.cb - de)) { de = w.cb; if (NEG(w.cb - wt)) { wt = w.cb; if (NEG(w.cb - ds)) ds = w.cb; } }
			wb = de;
			r0 = ds - wt;
			if (NEG(r0)) blit_col(0u - r0, ds);
			goto done_wall;
		case WK_CUP:
			hp = open_door();
			r3 = (r3 << 15) + w.fix[WF_CUP];
			r3 += hp << 8;
			B(R_A1BASE) = r3;
			w.a0 = r3 - (hp << 9);
			ds = (ds + 1) >> 1; de = ds; ds = 0u - ds;
			wt = gdiv(hp << 17, yi); wt = (wt + 1) >> 1; wb = wt; wt = 0u - wt;
			CLIP4(ds, wt, wb, de);
			r0 = ds - wt;
			if (NEG(r0)) blit_col(0u - r0, ds);
			r0 = wb - de;
			if (!NEG(r0)) goto done_wall;
			B(R_A1BASE) = w.a0;
			blit_col(0u - r0, wb);
			goto done_wall;
		case WK_BUB: case WK_CUB:
			w.a20 = zs; w.a21 = ys;
			hp = open_door();
			if (kind == WK_BUB) { r2 = w.fix[WF_BUBW] + (r3 << 8); r3 = (r3 << 15) + w.fix[WF_BUB]; }
			else { r2 = w.fix[WF_CUBW] + (r3 << 8); r3 = (r3 << 15) + w.fix[WF_CUB]; }
			w.a9 = r3;
			B(R_A1BASE) = r3;
			r2 += w.scol << 1;
			wt = sext8(G_RD8(r2)); wb = sext8(G_RD8(r2 + 1));
			ds = (ds + 1) >> 1; de = ds; ds = 0u - ds;
			if (kind == WK_BUB) {
				xt = wb - hp;
				w.a0 = hp << 8;
				xt = wscale(xt);
				xb = de;
			} else {
				xt = 12 - hp; xb = 12 + hp;
				w.a0 = hp << 8;
				xt = wscale(xt); xb = wscale(xb);
			}
			/* like_cub */
			wt = wscale(wt); wb = wscale(wb);
			CLIP4(ds, wt, wb, de);
			if (NEG(xt - wt)) { xt = wt; if (NEG(xb - wt)) xb = wt; }
			if (NEG(wb - xb)) { xb = wb; if (NEG(wb - xt)) xt = wb; }
			r0 = ds - wt;
			if (NEG(r0)) blit_col(0u - r0, ds);
			r0 = wt - xt;
			if (NEG(r0)) { B(R_A1BASE) = w.a9 + w.a0; blit_col(0u - r0, wt); }
			r0 = xb - wb;
			if (NEG(r0)) { B(R_A1BASE) = w.a9 - w.a0; blit_col(0u - r0, xb); }
			r0 = wb - de;
			if (NEG(r0)) { B(R_A1BASE) = w.a9; blit_col(0u - r0, wb); }
			wt = xt; wb = xb;
			goto done_wall;
		default:              /* unknown: nothing drawn, clip limits unchanged */
			return;
		}
	}

common_plain:
	wt = 0; wb = 0;
	B(R_A1BASE) = r3;
	ds = (ds + 1) >> 1; de = ds; ds = 0u - ds;
	if (NEG(ds - w.ct)) { ds = w.ct; if (NEG(de - w.ct)) de = w.ct; }
	if (NEG(w.cb - de)) { de = w.cb; if (NEG(w.cb - ds)) ds = w.cb; }
	r0 = ds - de;
	if (!NEG(r0)) goto done_wall;
	blit_col(0u - r0, ds);
	goto done_wall;

common_win:
	hp = 0;                     /* return to re_common */
	goto clip;
just_clip:
	hp = 1;                     /* return to re_cdoors */
clip:
	r2 += w.scol << 1;
	wt = G_RD8(r2); wb = G_RD8(r2 + 1);
	ds = (ds + 1) >> 1; de = ds; ds = 0u - ds;
	wt = wscale(sext8(wt)); wb = wscale(sext8(wb));
	B(R_A1BASE) = r3;
	CLIP4(ds, wt, wb, de);
	if (!hp) {
		/* re_common: piece above the window, piece below */
		r0 = ds - wt;
		if (NEG(r0)) blit_col(0u - r0, ds);
		r0 = wb - de;
		if (!NEG(r0)) goto done_wall;
		blit_col(0u - r0, wb);
		goto done_wall;
	}
	/* re_cdoors: three pieces with one setup, the middle one (door) offset by alt r0 in A1_PIXEL */
	col_setup(ds);
	r0 = ds - wt;
	if (NEG(r0)) col_blit(0u - r0);
	r3 = 0;
	r0 = wt - wb;
	if (NEG(r0)) { r3 = w.a0; B(R_A1PIX) = rd_a1_port() + r3; col_blit(0u - r0); }
	r0 = wb - de;
	if (NEG(r0)) { B(R_A1PIX) = rd_a1_port() - r3; col_blit(0u - r0); }
	wt = 0; wb = 0;

done_wall:
	w.ct = 0;
	if (wt == wb) { w.cb = 0; return; }
	w.ct = wt; w.cb = wb;
}

int maze_draw_walls(void)
{
	u32 zbuf = 0x4004, zclip2 = 0x4A00, zptr, last_clip = gpu.a[31], a25 = gpu.a[25], a26 = gpu.a[26];
	u32 cent = gpu.a[8], sx = gpu.a[22] << 16, sy = gpu.a[23] << 16, sad = gpu.a[24], ret_last = 0, col;
	if (gpu.a[10] != 0xF02238 || gpu.a[11] != 0xF0223C || gpu.a[14] != 0xF02200 || gpu.a[15] != 0xF02224) return 0;
	if (!o2_same()) return 0;
	w.yhalf = gpu.a[16]; w.sph16 = gpu.a[17]; w.mw = gpu.a[4];
	w.a0 = gpu.a[0]; w.a7 = gpu.a[7]; w.a9 = gpu.a[9]; w.a19 = gpu.a[19]; w.a20 = gpu.a[20]; w.a21 = gpu.a[21];
	w.rem = gpu.remain; w.columns = 0;
	B(R_A2FLAGS) = 0x00064220u;      /* PITCH1|PIXEL16|SCREEN_WIDTH|XADD0|YADD1 */
	B(R_A1FLAGS) = 0x00073820u;      /* PITCH1|PIXEL16|SPRITE_WIDTH|XADDINC|YADD1 */

	for (col = 0; col < SCREEN_PIXWIDTH; col++) {
		u32 r0, r1, r2, r3, x, y, rp, tp, tommy, rs, us, zs, ys, zt, b, restart = 0;
		/* screen_loop: angle of this column, cos of the offset angle */
		r2 = (col << 1) - (SCREEN_PIXWIDTH - 1);
		r3 = r2;
		r2 = gdiv(absu(r2) << 9, SCREEN_PIXWIDTH);
		r0 = G_RD16(0x815604u + (r2 << 1));                 /* atantab */
		r2 = r0;
		if (!NEG(r3)) r0 = 0u - r0;
		r0 = (r0 << 16) + cent;
		zptr = 0;
		r2 >>= 5;
		r3 = G_RD16(0x815000u + ((0x200u - r2) << 1));       /* sintab: cos */

		/* MazePiece */
		w.col = col;
		x = sx; y = sy; rp = sad; tp = sad; tommy = 0;
		w.a7 = r3;
		r1 = r0;
		r0 = (r0 << 3) >> 24;
		r2 = 0x100 - r0;
		us = 0u - 8u;
		rs = (u32)imult(us, w.mw);
		switch (r1 >> 29) {
		case 0: rp += 2; tp += 1; b = rs; rs = 0u - us; us = 0u - b; break;                        /* Q_ENE */
		case 1: b = x; x = ~y; y = ~b; r0 = r2; rp += 1; tp += 2; tommy = ~tommy; break;           /* Q_NNE */
		case 2: b = x; x = ~y; y = b; rp += 1; us = 0u - us; break;                                /* Q_NNW */
		case 3: r0 = r2; x = ~x; tp += 1; b = rs; rs = us; us = 0u - b; tommy = ~tommy; break;     /* Q_WNW */
		case 4: x = ~x; y = ~y; tp += 3; b = rs; rs = us; us = b; break;                           /* Q_WSW */
		case 5: b = x; x = y; y = b; r0 = r2; rp += 3; rs = 0u - rs; us = 0u - us; tommy = ~tommy; break; /* Q_SSW */
		case 6: b = x; x = y; y = ~b; rp += 3; tp += 2; rs = 0u - rs; break;                       /* Q_SSE */
		default: r0 = r2; y = ~y; rp += 2; tp += 3; b = rs; rs = 0u - us; us = b; tommy = ~tommy; break; /* Q_ESE */
		}

		/* maze_scan */
		w.ct = 0u - w.yhalf; w.cb = w.yhalf;
		last_clip = ((w.ct & 0xFF) << 8) | (w.cb & 0xFF);
		r0 <<= 1;
		zs = G_RD16(0x815A06u + r0);                         /* icostab */
		ys = G_RD16(0x815402u + r0);                         /* tantab */
		zs |= 0x10000; zs >>= 1; ys <<= 16;
		zs = mult(w.a7, zs) >> 16;
		zt = 0;
		r0 = (~x) >> 16;
		a26 = ys; a25 = zs;
		zs = mult(r0, zs) >> 16;
		ys >>= 16;
		ys = mult(r0, ys);

	scan_loop:
		if (!NEG(zt - Z_MAX2)) goto z_over;
		if (!(ys > y)) goto no_top;
		b = G_RD8(tp);
		rp -= us;
		if (b) goto hit_top;
	re_top:
		tp -= us;
	no_top:
		b = G_RD8(rp);
		y -= ys;
		tp += rs;
		if (b) goto hit_right;
	re_right:
		rp += rs;
		if (zt) { zt += zs; goto scan_loop; }
		zt += zs;
		zs = a25; ys = a26; x = 0;
		goto scan_loop;

	hit_right:
		r1 = zs + zt;
		r0 = y ^ tommy;
		if (!NEG(r1 - Z_MAX2)) goto z_over;
		w.hit_ptr = rp;
		wall_column(r0, r1, b, zs, ys);
		ret_last = 0xF0346A;
		restart = 1;
		goto restart_scan;

	hit_top:
		r0 = gdiv(y, (ys >> 16) + 1);
		r1 = (mult(r0, zs) >> 16) + zt;
		if (!NEG(r1 - Z_MAX2)) goto z_over;
		w.hit_ptr = tp;
		if (!zt) r0 = (mult((~x) >> 16, r0) + x) >> 16;
		r0 = (r0 << 16) ^ tommy;
		wall_column(r0, r1, b, zs, ys);
		ret_last = 0xF034B6;
		restart = 2;
		goto restart_scan;

	z_over:
		w.a19 = Z_MAX2;
		w.ct = 0; w.cb = 0;

	restart_scan:
		r2 = ((w.ct & 0xFF) << 8) | (w.cb & 0xFF);
		if (r2 == last_clip) {
			if (restart == 1) goto re_right;
			if (restart == 2) goto re_top;
			maze_native_slow++;           /* not reachable: last_clip is never 0 while scanning */
		}
		last_clip = r2;
		r0 = zptr;
		if (!zptr) {
			zptr = zclip2;
			G_WR32(zbuf, zptr);
			r0 = zbuf - 4;
			zptr -= 4;
		}
		G_WR32(r0, ((w.a19 >> 3) << 16) | r2);
		zptr += 4;
		zclip2 = zptr;
		if (r2) {
			if (restart == 1) goto re_right;
			if (restart == 2) goto re_top;
			maze_native_slow++;
		}
		zbuf += 8;
	}

	tw_check();
	tex_check();
	/* the state the GPU code leaves: alternate registers, the stack in GPU RAM */
	gpu.a[0] = w.a0; gpu.a[7] = w.a7; gpu.a[9] = w.a9; gpu.a[19] = w.a19; gpu.a[20] = w.a20; gpu.a[21] = w.a21;
	gpu.a[25] = a25; gpu.a[26] = a26; gpu.a[29] = zclip2; gpu.a[31] = last_clip;
	if (w.columns) { gpu.a[1] = 0xF035DC; gpu.a[2] = 0xF03C8C; G_WR32(gpu.r[31] - 8, ret_last); }
	G_WR32(gpu.r[31] - 4, 0xF032BE);
	gpu.r[14] = SCREEN_PIXWIDTH; gpu.r[16] = zbuf;
	gpu.remain = w.rem;
	return 1;
}
