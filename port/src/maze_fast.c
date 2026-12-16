/* maze_fast.c - parts of the maze renderer of AvP (Jaguar) written directly in C, replacing the GPU code
 * translated by gpu2c (gpu_code.c) at its entry: gpu_run calls gpu_native_fn when a jump goes to gpu_native_pc,
 * the C function does the work and returns like the GPU routine's rts.
 *
 * DrawCeiling (MAZE1.GAS, overlay 1 at $F03266): ceiling and floor as horizontal spans.  Same integer arithmetic
 * as the GPU (port/src/maze.c, checked against the original), inputs from the same GPU registers and memory.
 * The pixels are drawn here (floor and ceiling span in one loop); the GPU-visible state is left as the GPU
 * code leaves it: blitter registers (A1/A2 pointers advanced by each blit), alternate registers save_fs,
 * save_a1_pix, save_a1_fpix, save_b_count, save_x_pix.  Blits with unusual parameters (count with an outer
 * loop, pointers outside memory) go through the blitter model (gpu_blit_go), so the result stays exact. */
#include <string.h>
#include "jag_gpu.h"
#include "maze_fast.h"
#include "maze_int.h"

int maze_native_mask;            /* bit 0: DrawCeiling, bit 1: DrawWalls */
int maze_native_poison;          /* test: main registers garbage after a native routine (must not matter) */
long maze_native_calls, maze_native_slow;
u32 maze_ticks[4];               /* gpu_clock ticks in DrawCeiling, DrawWalls, the floor after the walls, the wall column blits (part of DrawWalls) */
extern u32 (*gpu_clock)(void);

#define DRAWCEIL_PC 0xF03266u
#define FLOOR_FIX   0xF03270u    /* movei #FLOOR_SPRITES,r0 (patched per level) */



#ifdef AVP_ASM_BLIT
void avp_tex16(u16 *dst, s32 dstep, const u16 *tex, s32 X, s32 Y, s32 sx, s32 sy, s32 n, s32 sh1, const u8 *shade, s32 mode, const u16 *lut);
void avp_span1(u16 *dst, const u16 *tex, s32 X, s32 Y, s32 sx, s32 sy, s32 n, const u8 *shade);
void avp_span2(u16 *df, u16 *dc, const u16 *tf, const u16 *tc, s32 X, s32 Y, s32 sx, s32 sy, s32 n, const u8 *shade, const u16 *lut);
int maze_span2 = 1;              /* 0: two avp_tex16 calls (comparison) */
extern int gpu_blit_asm;
#endif



/* ---- blits ----------------------------------------------------------------------------- */
static u8 *g_scr;                /* A2 base (screen) in host memory, NULL = always the model */
static u32 g_scr_lim;            /* pixels from g_scr to the end of RAM */

/* A1 advanced by n steps of A1_INC/A1_FINC, A2 by n pixels (as fast_blit leaves them) */
static void step_ptrs(s32 n);
static u8 *dst_ptr(u32 a2pix, s32 n);

/* ---- floor and ceiling after the walls ---------------------------------------------------
 * DrawCeiling fills the whole screen, then DrawWalls covers most of it (53-85 %).  With both routines in C,
 * DrawCeiling only keeps its inputs (ceil_in) and does its one blit that stays (the middle band); the rows are
 * worked out and drawn by maze_floor_flush() after the walls: of every screen row only the pixels no wall column
 * has covered (maze_cov, bits per screen column, noted by col_direct in maze_walls.c).  Rows with nothing open are
 * skipped, the others start at their first open pixel and stop after the last (the positions are linear in x).
 * Covered pixels would be overwritten anyway, so the picture is the same.  A blit that reads or writes the screen
 * (gpu_blit_hook) first makes the waiting rows drawn, so the order with other blits stays as it was.
 * The blitter registers and the alternate registers DrawCeiling leaves (last blit, save_x_pix ..) are not set this
 * way: DrawWalls sets all of them again before it uses them, the blitter registers are put back after the rows. */
int maze_floor_defer = 1;        /* 0: floor and ceiling drawn at once (comparison) */
int maze_fd_pending;             /* the rows of this frame are still to be drawn */
long maze_fd_px, maze_fd_px_drawn;   /* pixels of a whole floor and ceiling / really drawn */
u32 maze_cov[SCREEN_PIXWIDTH][8];   /* per screen column: bit y = a wall column has written row y */
u8 *maze_cov_scr;                /* the screen the cover belongs to (NULL: none) */
int maze_cov_any;                /* a wall column has been noted in this frame */
struct fd { u8 *df, *dc; const u8 *tf, *tc, *cl; s32 X, Y, sx, sy; u16 x, n, rowf, rowc, pat, tex; };   /* a piece of one or two rows */
static int ceil_clip;            /* the rows are being drawn after the walls */
static void ceil_rows(void);
static struct { u32 save_fs, xhalf, maze_data, mw, a5, a22, a23, sin, cos, a2base; } ceil_in;
static int fd_hold;

static void fd_tex1(u8 *d, const u8 *t, s32 X, s32 Y, s32 sx, s32 sy, s32 n, const u8 *cl)
{
#ifdef AVP_ASM_BLIT
	if (gpu_blit_asm) { if (gpu_blit_asm == 1) avp_span1((u16 *)d, (const u16 *)t, X, Y, sx, sy, n, cl); return; }
#endif
	while (n--) {
		u32 v = JG_LD16(t + 2u * (u32)(((Y >> 16) << 7) + (X >> 16)));
		JG_ST16(d, (v & 0xFF00) | cl[v & 0xFF]); d += 2;
		X += sx; Y += sy;
	}
}
/* open (uncovered) parts of the screen rows, from the cover bits: one sweep over the columns, a row changes only
 * where the cover of two neighbouring columns differs */
#define IV_MAX 4096
static s16 iv_a[IV_MAX], iv_b[IV_MAX], iv_next[IV_MAX], row_head[SCREEN_HEIGHT], row_tail[SCREEN_HEIGHT], row_start[SCREEN_HEIGHT];
static int iv_n, iv_over;
static void rows_open(void)
{
	u32 prev[8];
	int x, w, y;
	for (w = 0; w < 8; w++) prev[w] = 0xFFFFFFFFu;
	for (y = 0; y < SCREEN_HEIGHT; y++) row_head[y] = row_tail[y] = -1;
	iv_n = 0; iv_over = 0;
	for (x = 0; x <= SCREEN_PIXWIDTH; x++) {
		for (w = 0; w < 8; w++) {
			u32 cur = x < SCREEN_PIXWIDTH ? maze_cov[x][w] : 0xFFFFFFFFu, d;
			if (w == 7) cur |= 0xFFFFFFFFu << (SCREEN_HEIGHT - 224);   /* rows below the screen */
			d = cur ^ prev[w];
			prev[w] = cur;
			while (d) {
				u32 bit = d & (0u - d);
				d ^= bit;
#ifdef __GNUC__
				y = w * 32 + __builtin_ctz(bit);
#else
				for (y = w * 32; !(bit & 1); bit >>= 1) y++;
				bit = 1u << (y & 31);
#endif
				if (!(cur & bit)) { row_start[y] = (s16)x; continue; }   /* open from here */
				if (iv_n == IV_MAX) { iv_over = 1; continue; }
				iv_a[iv_n] = row_start[y]; iv_b[iv_n] = (s16)(x - 1); iv_next[iv_n] = -1;
				if (row_tail[y] < 0) row_head[y] = (s16)iv_n; else iv_next[row_tail[y]] = (s16)iv_n;
				row_tail[y] = (s16)iv_n++;
			}
		}
	}
}

/* one row of a piece (pixels x0..x1 at d, texture t or pattern): its open parts */
static void fd_row(const struct fd *p, int row, u8 *d, const u8 *t)
{
	s32 x0 = p->x, x1 = x0 + p->n - 1, a, b, k, m;
	int i = row_head[row];
	if (iv_over) {                                      /* too many parts (not seen): pixel by pixel from the cover bits */
		s32 X = p->X, Y = p->Y, x;
		for (x = x0; x <= x1; x++, d += 2, X += p->sx, Y += p->sy) {
			if (maze_cov[x][row >> 5] >> (row & 31) & 1) continue;
			if (p->tex) { u32 v = JG_LD16(t + 2u * (u32)(((Y >> 16) << 7) + (X >> 16))); JG_ST16(d, (v & 0xFF00) | p->cl[v & 0xFF]); }
			else JG_ST16(d, p->pat);
			maze_fd_px_drawn++;
		}
		return;
	}
	while (i >= 0 && iv_b[i] < x0) i = iv_next[i];     /* the pieces of a row come from left to right */
	row_head[row] = (s16)i;
	for (; i >= 0 && iv_a[i] <= x1; i = iv_next[i]) {
		a = iv_a[i] > x0 ? iv_a[i] : x0; b = iv_b[i] < x1 ? iv_b[i] : x1;
		k = a - x0; m = b - a + 1;
		maze_fd_px_drawn += m;
		if (p->tex) fd_tex1(d + 2 * k, t, p->X + p->sx * k, p->Y + p->sy * k, p->sx, p->sy, m, p->cl);
		else { u8 *q = d + 2 * k; while (m--) { JG_ST16(q, p->pat); q += 2; } }
	}
}

/* floor and ceiling row of a texture piece: where both are open, one loop draws both (avp_span2) */
static void fd_pair(const struct fd *p)
{
	s32 x0 = p->x, x1 = x0 + p->n - 1;
	int i = row_head[p->rowf], j = row_head[p->rowc];
	while (i >= 0 && iv_b[i] < x0) i = iv_next[i];
	while (j >= 0 && iv_b[j] < x0) j = iv_next[j];
	row_head[p->rowf] = (s16)i; row_head[p->rowc] = (s16)j;
	if (i < 0 || iv_a[i] > x1) { if (j >= 0 && iv_a[j] <= x1) fd_row(p, p->rowc, p->dc, p->tc); return; }
	if (j < 0 || iv_a[j] > x1) { fd_row(p, p->rowf, p->df, p->tf); return; }
#ifdef AVP_ASM_BLIT
	if (gpu_blit_asm == 1 && maze_span2 && (iv_next[i] < 0 || iv_a[iv_next[i]] > x1) && (iv_next[j] < 0 || iv_a[iv_next[j]] > x1)) {
		/* one open part in each row: the common pixels by avp_span2, what sticks out on either side alone */
		s32 fa = iv_a[i] > x0 ? iv_a[i] : x0, fb = iv_b[i] < x1 ? iv_b[i] : x1;
		s32 ca = iv_a[j] > x0 ? iv_a[j] : x0, cb = iv_b[j] < x1 ? iv_b[j] : x1;
		s32 a = fa > ca ? fa : ca, b = fb < cb ? fb : cb, k, m;
		if (a <= b) {
			const u8 *cl = p->cl;
			s32 sx = p->sx, sy = p->sy;
			maze_fd_px_drawn += (fb - fa + 1) + (cb - ca + 1);
			if (fa < a) { k = fa - x0; avp_span1((u16 *)(p->df + 2 * k), (const u16 *)p->tf, p->X + sx * k, p->Y + sy * k, sx, sy, a - fa, cl); }
			if (ca < a) { k = ca - x0; avp_span1((u16 *)(p->dc + 2 * k), (const u16 *)p->tc, p->X + sx * k, p->Y + sy * k, sx, sy, a - ca, cl); }
			k = a - x0; m = b - a + 1;
			avp_span2((u16 *)(p->df + 2 * k), (u16 *)(p->dc + 2 * k), (const u16 *)p->tf, (const u16 *)p->tc, p->X + sx * k, p->Y + sy * k, sx, sy, m, cl, NULL);
			k = b + 1 - x0;
			if (fb > b) avp_span1((u16 *)(p->df + 2 * k), (const u16 *)p->tf, p->X + sx * k, p->Y + sy * k, sx, sy, fb - b, cl);
			if (cb > b) avp_span1((u16 *)(p->dc + 2 * k), (const u16 *)p->tc, p->X + sx * k, p->Y + sy * k, sx, sy, cb - b, cl);
			return;
		}
	}
#endif
	fd_row(p, p->rowf, p->df, p->tf);
	fd_row(p, p->rowc, p->dc, p->tc);
}

static void floor_flush(int after_walls)
{
	u32 keep[0x40];
	if (!maze_fd_pending || fd_hold) return;
	maze_fd_pending = 0;
	if (after_walls && !maze_cov_any) {            /* no wall column at all: everything as the GPU code does it */
		u32 f2 = B(R_A2FLAGS), f1 = B(R_A1FLAGS);
		B(R_A2FLAGS) = A2F_LINE; B(R_A1FLAGS) = A1F_TEX;
		ceil_rows();
		B(R_A2FLAGS) = A2F_BAND;
		B(R_A2PIX) = (u32)((SCREEN_HEIGHT / 2) - CLEAR_LINES) << 16;
		B(R_COUNT) = ((u32)(CLEAR_LINES * 2) << 16) | SCREEN_PIXWIDTH;
		B(R_CMD) = CMD_FILL;
		gpu_blit_go(CMD_FILL);
		B(R_A2FLAGS) = f2; B(R_A1FLAGS) = f1;      /* DrawWalls set these after DrawCeiling */
		maze_cov_scr = NULL;
		return;
	}
	rows_open();
	memcpy(keep, gpu_blit_regs, sizeof keep);
	B(R_A2BASE) = ceil_in.a2base; B(R_A2FLAGS) = A2F_LINE; B(R_A1FLAGS) = A1F_TEX;
	B(R_PATD) = 0x78007800u; B(R_PATD + 4) = 0x78007800u;
	ceil_clip = 1;
	ceil_rows();
	ceil_clip = 0;
	memcpy(gpu_blit_regs, keep, sizeof keep);
	maze_cov_scr = NULL;
}
void maze_floor_flush(void) { floor_flush(0); }

/* a piece the fast loops cannot take, after the walls: through the blitter model, covered pixels put back */
static void guarded_blit(u32 cmd, u32 a2pix, s32 n)
{
	static u8 keep[2 * SCREEN_PIXWIDTH];
	s32 x = (s32)(s16)(a2pix & 0xFFFF), y = (s32)(s16)(a2pix >> 16), i;
	int in = g_scr && x >= 0 && n > 0 && x + n <= SCREEN_PIXWIDTH && y >= 0 && y < SCREEN_HEIGHT;
	u8 *d = in ? g_scr + 2u * (u32)(y * SCREEN_PIXWIDTH + x) : NULL;
	if (in) memcpy(keep, d, (size_t)(2 * n));
	gpu_blit_go(cmd);
	if (in) for (i = 0; i < n; i++) if (maze_cov[x + i][y >> 5] >> (y & 31) & 1) { d[2 * i] = keep[2 * i]; d[2 * i + 1] = keep[2 * i + 1]; }
}

/* before a blit (gpu_blit_hook): one that reads or writes the screen with the waiting pieces makes them drawn first */
static void fd_before_blit(u32 a1base, u32 a2base)
{
	u32 s, e;
	if (!maze_fd_pending || fd_hold || !maze_cov_scr) { if (maze_fd_pending && !fd_hold) maze_floor_flush(); return; }
	s = (u32)(maze_cov_scr - jag_ram); e = s + 2u * SCREEN_PIXWIDTH * SCREEN_HEIGHT;
	a1base &= 0xFFFFF8u; a2base &= 0xFFFFF8u;
	if (a1base < 0x400000u) a1base &= 0x1FFFFFu;
	if (a2base < 0x400000u) a2base &= 0x1FFFFFu;
	if ((a1base >= s && a1base < e) || (a2base >= s && a2base < e)) maze_floor_flush();
}

static void step_ptrs(s32 n)
{
	u32 X = (B(R_A1PIX) << 16) | (B(R_A1FPIX) & 0xFFFF), Y = (B(R_A1PIX) & 0xFFFF0000u) | (B(R_A1FPIX) >> 16);
	u32 sx = (B(R_A1INC) << 16) | (B(R_A1FINC) & 0xFFFF), sy = (B(R_A1INC) & 0xFFFF0000u) | (B(R_A1FINC) >> 16);
	X += sx * (u32)n; Y += sy * (u32)n;
	B(R_A1PIX) = (Y & 0xFFFF0000u) | (X >> 16);
	B(R_A1FPIX) = (Y << 16) | (X & 0xFFFF);
	{
		u32 p = B(R_A2PIX);
		B(R_A2PIX) = (p & 0xFFFF0000u) | (u16)((s32)(s16)(p & 0xFFFF) + n);
	}
}

/* destination of n pixels at A2_PIXEL, or NULL */
static u8 *dst_ptr(u32 a2pix, s32 n)
{
	s32 x = (s32)(s16)(a2pix & 0xFFFF), y = (s32)(s16)(a2pix >> 16), i;
	if (!g_scr || n <= 0 || n > 1024) return NULL;
	i = y * SCREEN_PIXWIDTH + x;
	if (i < 0 || (u32)(i + n) > g_scr_lim) return NULL;
	return g_scr + 2u * (u32)i;
}

static void fill(u32 count, u32 a2pix)
{
	s32 n = (s32)(count & 0xFFFF);
	u8 *dp;
	B(R_COUNT) = count; B(R_A2PIX) = a2pix; B(R_CMD) = CMD_FILL;
	if ((count >> 16) != 1 || !(dp = dst_ptr(a2pix, n))) {
		maze_native_slow++;
		if (ceil_clip) guarded_blit(CMD_FILL, a2pix, n); else gpu_blit_go(CMD_FILL);
		return;
	}
	{
		u32 pat = B(R_PATD + 4) & 0xFFFF;
		s32 k = n;
		const u16 *rl = jag_rgb_dst((u32)(dp - jag_ram));
		if (ceil_clip) {                           /* after the walls: its open pixels (never RGB=ON) */
			struct fd p;
			p.tex = 0; p.df = dp; p.x = (u16)(a2pix & 0xFFFF); p.n = (u16)n; p.rowf = (u16)(a2pix >> 16); p.pat = (u16)pat;
			fd_row(&p, p.rowf, dp, NULL);
			return;
		}
		if (rl) pat = rl[pat >> jag_rgb_sh];
		while (k--) { JG_ST16(dp, pat); dp += 2; }
	}
	step_ptrs(n);
}

/* texture of a floor / ceiling picture: host pointer and the bytes up to the end of its memory */
static const u8 *tex_ptr(u32 base, u32 *lim)
{
	base &= 0xFFFFF8u;
	if (base < 0x200000) { *lim = 0x200000 - base; return jag_ram + base; }
	if (base >= 0x800000 && base - 0x800000 < jag_rom_size) { *lim = jag_rom_size - (base - 0x800000); return jag_rom + (base - 0x800000); }
	return NULL;
}

/* both spans of one tile piece: floor (row 227 - y) and ceiling (row y), same A1 start, count and shading */
static void tex_pair(u32 fbase, u32 cbase, u32 a1pix, u32 a1fpix, u32 count, u32 fa2, u32 ca2)
{
	s32 n = (s32)(count & 0xFFFF);
	u32 flim, clim;
	const u8 *tf, *tc;
	u8 *df, *dc;
	s32 X = (s32)((a1pix << 16) | (a1fpix & 0xFFFF)), Y = (s32)((a1pix & 0xFFFF0000u) | (a1fpix >> 16));
	s32 sx = (s32)((B(R_A1INC) << 16) | (B(R_A1FINC) & 0xFFFF)), sy = (s32)((B(R_A1INC) & 0xFFFF0000u) | (B(R_A1FINC) >> 16));
	int ok = (count >> 16) == 1 && (df = dst_ptr(fa2, n)) != NULL && (dc = dst_ptr(ca2, n)) != NULL
	         && (tf = tex_ptr(fbase, &flim)) != NULL && (tc = tex_ptr(cbase, &clim)) != NULL
	         && sx > -(1 << 19) && sx < (1 << 19) && sy > -(1 << 19) && sy < (1 << 19)
	         && X > -(1 << 30) && X < (1 << 30) && Y > -(1 << 30) && Y < (1 << 30);
	if (ok) {
		s32 X1 = X + sx * (n - 1), Y1 = Y + sy * (n - 1);
		s32 xmin = (X < X1 ? X : X1) >> 16, xmax = (X < X1 ? X1 : X) >> 16;
		s32 ymin = (Y < Y1 ? Y : Y1) >> 16, ymax = (Y < Y1 ? Y1 : Y) >> 16;
		s32 imin = (ymin << 7) + xmin, imax = (ymax << 7) + xmax;
		ok = imin >= 0 && imax < 32768 && (u32)imax * 2u + 2u <= flim && (u32)imax * 2u + 2u <= clim;
	}
	/* registers of the floor blit, then of the ceiling blit (the GPU writes the same values) */
	B(R_A1PIX) = a1pix; B(R_A1FPIX) = a1fpix; B(R_COUNT) = count; B(R_CMD) = CMD_TEX;
	if (!ok) {
		maze_native_slow++;
		if (ceil_clip) {
			B(R_A2PIX) = fa2; B(R_A1BASE) = fbase; guarded_blit(CMD_TEX, fa2, n);
			B(R_A2PIX) = ca2; B(R_A1BASE) = cbase; B(R_A1PIX) = a1pix; B(R_A1FPIX) = a1fpix; guarded_blit(CMD_TEX, ca2, n);
			return;
		}
		B(R_A2PIX) = fa2; B(R_A1BASE) = fbase; gpu_blit_go(CMD_TEX);
		B(R_A2PIX) = ca2; B(R_A1BASE) = cbase; B(R_A1PIX) = a1pix; B(R_A1FPIX) = a1fpix; gpu_blit_go(CMD_TEX);
		return;
	}
	{
		const u8 *cl = gpu_clampt + 256 + (s32)(s8)((B(R_IINC) >> 16) & 0xFF);
		const u16 *rl = jag_rgb_dst((u32)(df - jag_ram)), *rc = jag_rgb_dst((u32)(dc - jag_ram));   /* RGB=ON */
		int rs = jag_rgb_sh;
		if (rl != rc) rl = rc = NULL, jag_rgb_buf[0] = jag_rgb_buf[1] = 0;   /* not expected: one screen in RGB, the other not */
		if (ceil_clip) {                           /* after the walls: the open pixels of both rows (never RGB=ON) */
			struct fd p;
			p.tex = 1; p.df = df; p.dc = dc; p.tf = tf; p.tc = tc; p.cl = cl; p.X = X; p.Y = Y; p.sx = sx; p.sy = sy;
			p.x = (u16)(fa2 & 0xFFFF); p.n = (u16)n; p.rowf = (u16)(fa2 >> 16); p.rowc = (u16)(ca2 >> 16);
			if (iv_over) { fd_row(&p, p.rowf, df, tf); fd_row(&p, p.rowc, dc, tc); } else fd_pair(&p);
			return;
		}
#ifdef AVP_ASM_BLIT
		if (gpu_blit_asm && (!rl || rs == 2)) {
			if (gpu_blit_asm == 1 && maze_span2) avp_span2((u16 *)df, (u16 *)dc, (const u16 *)tf, (const u16 *)tc, X, Y, sx, sy, n, cl, rl);
			else if (gpu_blit_asm == 1) {     /* 2: benchmark, no pixels */
				avp_tex16((u16 *)df, 2, (const u16 *)tf, X, Y, sx, sy, n, 7, cl, 1, rl);
				avp_tex16((u16 *)dc, 2, (const u16 *)tc, X, Y, sx, sy, n, 7, cl, 1, rl);
			}
		} else
#endif
		{
			s32 k = n, x = X, y = Y;
			while (k--) {
				u32 o = 2u * (u32)(((y >> 16) << 7) + (x >> 16)), t;
				t = JG_LD16(tf + o); t = (t & 0xFF00) | cl[t & 0xFF]; JG_ST16(df, rl ? rl[t >> rs] : t); df += 2;
				t = JG_LD16(tc + o); t = (t & 0xFF00) | cl[t & 0xFF]; JG_ST16(dc, rl ? rl[t >> rs] : t); dc += 2;
				x += sx; y += sy;
			}
		}
	}
	B(R_A2PIX) = ca2; B(R_A1BASE) = cbase;
	step_ptrs(n);
}



/* the constants of DrawCeiling this code uses (movei operands, overlay 1): a different program = the GPU code */

static int same_code(void)
{
	static const u32 chk[][2] = {
		{ 0xF03278, A2F_LINE }, { 0xF03284, A1F_TEX }, { 0xF03290, 0x78007800u }, { 0xF032B6, 0x40000000u },
		{ 0xF032BC, 0xE3 }, { 0xF032CA, 0x7FA8 }, { 0xF033E2, DEPTH_CENTRE }, { 0xF033EA, (u32)DEPTH_SCALE },
		{ 0xF03460, CMD_FILL }, { 0xF03582, CMD_TEX }, { 0xF035C2, CMD_TEX }, { 0xF0362E, 0x6A },
		{ 0xF0364C, A2F_BAND }, { 0xF03658, 0x006A0000 }, { 0xF03662, 0x00100140 }, { 0xF0366C, CMD_FILL } };
	unsigned i;
	for (i = 0; i < sizeof chk / sizeof chk[0]; i++) if (movei_at(chk[i][0]) != chk[i][1]) return 0;
	return 1;
}

/* the rows of DrawCeiling: at once (ceil_clip 0) or after the walls (ceil_clip 1: open pixels only) */
static u32 sv_x_pix, sv_a1_pix, sv_a1_fpix, sv_b_count;
static void ceil_rows(void)
{
	const u32 const_kh = 65536u * 128 * 64 * 2, const_199 = SCREEN_HEIGHT - 1;
	const u32 save_fs = ceil_in.save_fs, xhalf = ceil_in.xhalf, maze_data = ceil_in.maze_data, mw = ceil_in.mw;
	const u32 floor_width = ceil_in.mw << 23, floor_height = ceil_in.a5 << 23, save_sin = ceil_in.sin, save_cos = ceil_in.cos;
	const u32 sin_ang = absu(save_sin), cos_ang = absu(save_cos);
	u32 y_line;

	for (y_line = 0; y_line < (SCREEN_HEIGHT / 2) - CLEAR_LINES; y_line++) {
		u32 x_pos, y_pos, y_inc, x_inc, depth_inc, r0, r1, r2, r3, xtemp;
		u32 nx_pos, ny_pos, nx_inc, ny_inc, x_pix;
		u32 frow = (const_199 - y_line) << 16, crow = y_line << 16;
		s32 lo = 0, hi = SCREEN_PIXWIDTH - 1;
		if (ceil_clip && !iv_over) {               /* after the walls: from the first to the last open pixel of the two rows */
			int fh = row_head[const_199 - y_line], ch = row_head[y_line];
			if (fh < 0 && ch < 0) continue;
			lo = SCREEN_PIXWIDTH; hi = -1;
			if (fh >= 0) { lo = iv_a[fh]; hi = iv_b[row_tail[const_199 - y_line]]; }
			if (ch >= 0) { if (iv_a[ch] < lo) lo = iv_a[ch]; if (iv_b[row_tail[y_line]] > hi) hi = iv_b[row_tail[y_line]]; }
		}

		x_pos = divu(const_kh, const_199 - (y_line << 1));
		y_pos = x_pos; y_inc = x_pos; depth_inc = x_pos;
		y_inc = divu(y_inc, xhalf);

		r0 = mult(cos_ang, y_inc >> 16) + (mult(cos_ang, y_inc) >> 16);
		r1 = (mult(sin_ang, y_inc) >> 16) + mult(sin_ang, y_inc >> 16);
		y_inc = r0; x_inc = r1;

		r0 = (mult(cos_ang, x_pos) >> 16) + mult(cos_ang, x_pos >> 16);
		r1 = (mult(sin_ang, y_pos) >> 16) + mult(sin_ang, y_pos >> 16);
		r2 = (mult(cos_ang, y_pos) >> 16) + mult(cos_ang, y_pos >> 16);
		r3 = (mult(sin_ang, x_pos) >> 16) + mult(sin_ang, x_pos >> 16);
		if (!(save_sin & 0x80000000u)) r1 = 0u - r1;
		else { x_inc = 0u - x_inc; r3 = 0u - r3; }
		if (!(save_cos & 0x80000000u)) r2 = 0u - r2;
		else { y_inc = 0u - y_inc; r0 = 0u - r0; }
		x_pos = r0 + r1; y_pos = r2 - r3;
		x_inc <<= 1; y_inc <<= 1; x_pos <<= 1; y_pos <<= 1;
		x_pos += x_inc; y_pos += y_inc;
		x_pos += ceil_in.a22 << 7; y_pos += ceil_in.a23 << 7;   /* save_x_pos, save_y_pos */
		x_pix = 0;
		if (lo > 0) {                              /* the positions are linear in x: the same pieces as from pixel 0 */
			x_pos += (u32)lo * x_inc; y_pos += (u32)lo * y_inc;
			x_pix = (u32)lo;
		}

		nx_pos = x_pos; ny_pos = y_pos; nx_inc = x_inc; ny_inc = y_inc;
		if (x_inc & 0x80000000u) { nx_inc = absu(nx_inc); nx_pos = floor_width - x_pos - 1; }
		if (y_inc & 0x80000000u) { ny_inc = absu(ny_inc); ny_pos = floor_height - y_pos - 1; }
		if (!NEG(nx_pos - floor_width)) goto done_line;
		if (!NEG(ny_pos - floor_height)) goto done_line;

		B(R_A1INC) = ((y_inc >> 16) << 16) | (x_inc >> 16);
		B(R_A1FINC) = (y_inc << 16) | ((x_inc << 16) >> 16);
		B(R_IINC) = z2iinc(depth_inc >> 7);

		r0 = 0xFFFFFFFFu; r1 = 0xFFFFFFFFu;
		if (nx_pos & 0x80000000u) { if (nx_inc == 0) goto done_line; r0 = divu(~nx_pos, nx_inc); }
		if (ny_pos & 0x80000000u) { if (ny_inc == 0) goto done_line; r1 = divu(~ny_pos, ny_inc); }
		r0 += 1; r1 += 1;
		if ((r0 | r1) == 0) goto no_1ststep;
		if (!NEG(r1 - r0)) r0 = r1;                 /* step by the greater */
		if (!NEG(r0 + x_pix - SCREEN_PIXWIDTH)) goto done_line;
		fill(r0 | 0x10000, frow | x_pix);           /* FLOOR */
		fill(r0 | 0x10000, crow | x_pix);           /* CEILING */
		x_pix += r0;
		if ((s32)x_pix > hi) continue;
		r0 &= ~0x10000u;                            /* bclr #$10 */

	line_loop:
		x_pos += mult(r0, x_inc) + (mult(r0, x_inc >> 16) << 16);
		y_pos += mult(r0, y_inc) + (mult(r0, y_inc >> 16) << 16);
		nx_pos += mult(r0, nx_inc) + (mult(r0, nx_inc >> 16) << 16);
		ny_pos += mult(r0, ny_inc) + (mult(r0, ny_inc >> 16) << 16);
		if (!NEG(nx_pos - floor_width)) goto done_line;
		if (!NEG(ny_pos - floor_height)) goto done_line;

	no_1ststep:
		{
			u32 cell = maze_data + ((((y_pos >> 23) * (mw & 0xFFFF)) + (x_pos >> 23)) << 3);
			u32 cbyte = G_RD8(cell + 4), fbyte = G_RD8(cell + 5);
			u32 a1pix = (((y_pos << 9) >> 25) << 16) | ((x_pos << 9) >> 25);
			u32 a1fpix = (y_pos << 16) | ((x_pos << 16) >> 16);
			u32 start = x_pix;

			xtemp = divu((~(nx_pos << 9)) >> 9, nx_inc);
			r3 = divu((~(ny_pos << 9)) >> 9, ny_inc);
			xtemp &= 0x7FFFFFFFu; r3 &= 0x7FFFFFFFu;
			xtemp += 1; r3 += 1;
			if (!(xtemp < r3)) xtemp = r3;
			x_pix += xtemp;
			if (!NEG(x_pix - SCREEN_PIXWIDTH)) {
				x_pix -= SCREEN_PIXWIDTH;
				xtemp -= x_pix;
				x_pix = SCREEN_PIXWIDTH;
			}
			xtemp |= 0x10000;                       /* bset #$10 */
			sv_x_pix = start; sv_a1_pix = a1pix; sv_a1_fpix = a1fpix; sv_b_count = xtemp;
			tex_pair(((fbyte - 1) << 15) + save_fs, ((cbyte - 1) << 15) + save_fs, a1pix, a1fpix, xtemp,
			         frow | start, crow | start);
			if (x_pix == SCREEN_PIXWIDTH || (s32)x_pix > hi) continue;
			r0 = xtemp & ~0x10000u;                 /* bclr #$10 */
			goto line_loop;
		}

	done_line:
		{
			u32 r3d = x_pix;
			x_pix -= SCREEN_PIXWIDTH;
			if (!NEG(x_pix)) continue;
			x_pix = 0u - x_pix;
			fill(x_pix | 0x10000, frow | r3d);
			fill(x_pix | 0x10000, crow | r3d);
		}
	}
	if (ceil_clip) {                               /* the middle band: its open pixels */
		struct fd p;
		u32 row;
		p.tex = 0; p.x = 0; p.n = SCREEN_PIXWIDTH; p.pat = 0x7800;
		for (row = (SCREEN_HEIGHT / 2) - CLEAR_LINES; row < (SCREEN_HEIGHT / 2) + CLEAR_LINES; row++) {
			p.rowf = (u16)row; p.df = g_scr + 2u * row * SCREEN_PIXWIDTH;
			fd_row(&p, (int)row, p.df, NULL);
		}
	}
}

/* ---- DrawCeiling ----------------------------------------------------------------------- */
static int draw_ceiling(void)
{
	u32 save_fs;

	/* the standard blitter register pointers, or leave it to the GPU code */
	if (gpu.a[14] != 0xF02200 || gpu.a[15] != 0xF02224 || gpu.a[10] != 0xF02238 || gpu.a[11] != 0xF0223C) return 0;
	if (JG_LD16(gpu_ram + (FLOOR_FIX & 0xFFF)) != 0x9800) return 0;           /* movei #,r0 */
	if (!same_code()) return 0;
	save_fs = JG_LD16(gpu_ram + (FLOOR_FIX & 0xFFF) + 2) | ((u32)JG_LD16(gpu_ram + (FLOOR_FIX & 0xFFF) + 4) << 16);
	maze_floor_flush();                            /* nothing should be left from the last frame */
	{
		u32 a2 = B(R_A2BASE) & 0xFFFFF8u;          /* the screen: A2_BASE (set by NewScreen) */
		g_scr = a2 < 0x200000 ? jag_ram + a2 : NULL;
		g_scr_lim = a2 < 0x200000 ? (0x200000 - a2) / 2 : 0;
	}
	gpu.a[2] = save_fs;                            /* moveta r0,save_fs */
	B(R_A2FLAGS) = A2F_LINE;
	B(R_A1FLAGS) = A1F_TEX;
	B(R_PATD) = 0x78007800u; B(R_PATD + 4) = 0x78007800u;

	ceil_in.save_fs = save_fs; ceil_in.xhalf = gpu.a[3]; ceil_in.maze_data = gpu.a[18]; ceil_in.mw = gpu.a[4]; ceil_in.a5 = gpu.a[5];
	ceil_in.a22 = gpu.a[22]; ceil_in.a23 = gpu.a[23]; ceil_in.a2base = B(R_A2BASE);
	ceil_in.sin = G_RD32(0x7FA8); ceil_in.cos = G_RD32(0x7FAC);       /* gpu_sin_ang, gpu_cos_ang */
	maze_fd_px += SCREEN_PIXWIDTH * SCREEN_HEIGHT;

	if (maze_floor_defer && (maze_native_mask & 2) && g_scr && g_scr_lim >= (u32)SCREEN_PIXWIDTH * SCREEN_HEIGHT
	    && !jag_rgb_dst((u32)(g_scr - jag_ram))) {
		memset(maze_cov, 0, sizeof maze_cov);      /* the rows wait for the walls */
		maze_cov_any = 0;
		maze_cov_scr = g_scr;
		maze_fd_pending = 1;
	} else {
		maze_cov_scr = NULL;
		sv_x_pix = gpu.a[25]; sv_a1_pix = gpu.a[7]; sv_a1_fpix = gpu.a[26]; sv_b_count = gpu.a[19];
		ceil_rows();
		gpu.a[25] = sv_x_pix; gpu.a[7] = sv_a1_pix; gpu.a[26] = sv_a1_fpix; gpu.a[19] = sv_b_count;
	}

	/* the middle band, through the blitter model (one blit, exact register state) */
	B(R_A2FLAGS) = A2F_BAND;
	B(R_A2PIX) = (u32)((SCREEN_HEIGHT / 2) - CLEAR_LINES) << 16;
	B(R_COUNT) = ((u32)(CLEAR_LINES * 2) << 16) | SCREEN_PIXWIDTH;
	B(R_CMD) = CMD_FILL;
	if (maze_fd_pending) return 1;                 /* the band waits for the walls too (ceil_rows) */
	gpu_blit_go(CMD_FILL);
	return 1;
}

int maze_native_hook(u32 pc)
{
	int done = 0;
	u32 t0 = gpu_clock ? gpu_clock() : 0, t1;
	if (pc == DRAWCEIL_PC && gpu_overlay == 1 && (maze_native_mask & 1)) {
		done = draw_ceiling();
		if (gpu_clock) maze_ticks[0] += gpu_clock() - t0;
	} else if (pc == 0xF03220u && gpu_overlay == 2 && (maze_native_mask & 2)) {
		done = maze_draw_walls();
		t1 = gpu_clock ? gpu_clock() : 0;
		floor_flush(done);
		if (gpu_clock) { maze_ticks[1] += t1 - t0; maze_ticks[2] += gpu_clock() - t1; }
	}
	if (done) {
		maze_native_calls++;
		if (maze_native_poison) {
			int i;
			for (i = 0; i < 29; i++) gpu.r[i] = 0xDEAD0000u + (u32)i;   /* r30: never written by DrawCeiling, r31: stack */
		}
	}
	return done;
}

void maze_native_set(int mask)
{
	maze_native_mask = mask;
	gpu_native_pc = (mask & 1) ? DRAWCEIL_PC : 0;
	gpu_native_pc2 = (mask & 2) ? 0xF03220u : 0;    /* DrawWalls */
	gpu_native_fn = mask ? maze_native_hook : NULL;
	gpu_blit_hook = mask ? fd_before_blit : NULL;
}
