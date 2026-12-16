/* Maze renderer of Alien vs Predator (Jaguar) in C - see maze.h.
 * Each function follows its GPU routine; comments name the GPU labels.  Delay slots of the GPU branches
 * are resolved by hand (the instruction after a jump always runs); GE / LT test only the sign of the
 * difference, like the game's CCDEF in GPUMACS.INC. */
#include "maze.h"

typedef uint32_t u32;
typedef int32_t s32;
typedef uint16_t u16;
typedef int16_t s16;
typedef uint8_t u8;

#define SCREEN_PIXWIDTH 320
#define SCREEN_HEIGHT 228
#define MAZE_DATA 0x4FC00u
#define MAZE_BLOCK_SHIFT 3
#define CEILING 4
#define FLOOR 5

/* MAZE1.INC */
#define DEPTH_CENTRE 0x4000
#define DEPTH_SCALE (-0x10)
#define Z_MAX (0x80000 >> 1)
#define CLEAR_LINES ((0x8000 * 64) / Z_MAX)

/* ---- memory --------------------------------------------------------------------- */
static u8 rd8(const JagMem *m, u32 a)
{
	a &= 0xFFFFFF;
	if (a < 0x200000) return m->ram[a];
	if (a >= 0x800000 && a - 0x800000 < m->rom_size) return m->rom[a - 0x800000];
	return 0;
}
static u16 rd16(const JagMem *m, u32 a) { return (u16)((rd8(m, a) << 8) | rd8(m, a + 1)); }

/* ---- GPU arithmetic --------------------------------------------------------------- */
static u32 mult(u32 a, u32 b) { return (a & 0xFFFF) * (b & 0xFFFF); }          /* mult: unsigned 16 x 16 */
static s32 imult(u32 a, u32 b) { return (s32)(s16)a * (s32)(s16)b; }           /* imult */
static u32 divu(u32 d, u32 s) { return s ? d / s : 0xFFFFFFFFu; }               /* div, /0 = all ones */
static int neg_of(u32 diff) { return (diff >> 31) & 1; }                         /* N flag of a cmp */
static u32 absu(u32 v) { return (v & 0x80000000u) ? 0u - v : v; }

/* CRY intensity + signed integer part of B_IINC, saturated (blitter SRCSHADE) */
static u16 shade(u16 s, u32 iinc)
{
	int y = (int)(s & 0xFF) + (int)(int8_t)((iinc >> 16) & 0xFF);
	if (y < 0) y = 0;
	if (y > 255) y = 255;
	return (u16)((s & 0xFF00) | (u32)y);
}

/* ---- blitter primitives used by the maze ---------------------------------------------------- */
/* PATDSEL fill of n pixels of one screen row */
static void fill_row(u16 *scr, int x, int y, int n, u16 pat)
{
	u16 *p = scr + y * SCREEN_PIXWIDTH + x;
	while (n-- > 0) *p++ = pat;
}

/* Textured horizontal span: A1 = 128-wide CRY16 picture, XADDINC with (inc, finc); A2 = screen row, XADD1.
 * SRCEN | DSTA2 | LFU_SOURCE | SRCSHADE. */
static void tex_row(const JagMem *m, u32 base, u32 a1pix, u32 a1fpix, u32 inc, u32 finc,
	u16 *scr, int x, int y, int n, u32 iinc)
{
	s32 ax = (s16)(a1pix & 0xFFFF), ay = (s16)(a1pix >> 16);
	u32 fx = a1fpix & 0xFFFF, fy = a1fpix >> 16;
	s32 ix = (s16)(inc & 0xFFFF), iy = (s16)(inc >> 16);
	u32 dfx = finc & 0xFFFF, dfy = finc >> 16;
	u16 *p = scr + y * SCREEN_PIXWIDTH + x;
	base &= ~7u;
	while (n-- > 0) {
		*p++ = shade(rd16(m, base + (u32)(ay * 128 + ax) * 2), iinc);
		fx += dfx; fy += dfy;
		ax += ix + (s32)(fx >> 16); ay += iy + (s32)(fy >> 16);
		fx &= 0xFFFF; fy &= 0xFFFF;
	}
}

/* R1_Z2IINC (MAZE1.INC): depth -> intensity increment for B_IINC */
static u32 z2iinc(u32 r1)
{
	r1 -= DEPTH_CENTRE;
	r1 >>= 8;
	r1 = (u32)imult((u32)DEPTH_SCALE, r1);
	r1 <<= 8;
	r1 += DEPTH_CENTRE;
	r1 <<= 8;
	r1 >>= 8;
	return r1;
}

/* ---- DrawCeiling (MAZE1.GAS) --------------------------------------------------------- */
void maze_draw_ceiling(const JagMem *m, const MazeView *v, const MazeTables *t, uint16_t *scr)
{
	const u16 PAT = 0x7800;                      /* B_PATD: black outside the floor */
	const u32 const_kh = 65536u * 128 * 64 * 2;
	const u32 const_199 = SCREEN_HEIGHT - 1;
	const u32 save_fs = t->floors;               /* floor_fix */
	u32 floor_width = v->maze_width << 23, floor_height = v->maze_height << 23;
	u32 save_sin = v->sin_ang, save_cos = v->cos_ang;
	u32 sin_ang = absu(save_sin), cos_ang = absu(save_cos);
	u32 y_line;

	for (y_line = 0; y_line < (SCREEN_HEIGHT / 2) - CLEAR_LINES; y_line++) {
		u32 x_pos, y_pos, y_inc, x_inc, depth_inc, r0, r1, r2, r3, xtemp;
		u32 nx_pos, ny_pos, nx_inc, ny_inc, x_pix, inc, finc, iinc;

		/* fx */
		x_pos = divu(const_kh, const_199 - (y_line << 1));
		y_pos = x_pos;
		y_inc = x_pos;
		depth_inc = x_pos;
		y_inc = divu(y_inc, SCREEN_PIXWIDTH / 2);

		/* x_inc' = y_inc.sin(a), y_inc' = y_inc.cos(a) */
		r0 = mult(cos_ang, y_inc >> 16) + (mult(cos_ang, y_inc) >> 16);
		r1 = mult(sin_ang, y_inc) >> 16;
		r1 += mult(sin_ang, y_inc >> 16);
		y_inc = r0;
		x_inc = r1;

		/* x' = x.cos(a) + y.sin(a), y' = -x.sin(a) + y.cos(a) */
		r0 = (mult(cos_ang, x_pos) >> 16) + mult(cos_ang, x_pos >> 16);
		r1 = (mult(sin_ang, y_pos) >> 16) + mult(sin_ang, y_pos >> 16);
		r2 = (mult(cos_ang, y_pos) >> 16) + mult(cos_ang, y_pos >> 16);
		r3 = (mult(sin_ang, x_pos) >> 16) + mult(sin_ang, x_pos >> 16);

		/* signs (jr PL with neg r1 / neg r2 in the delay slot) */
		if (!(save_sin & 0x80000000u)) r1 = 0u - r1;
		else { x_inc = 0u - x_inc; r3 = 0u - r3; }
		if (!(save_cos & 0x80000000u)) r2 = 0u - r2;
		else { y_inc = 0u - y_inc; r0 = 0u - r0; }
		r0 += r1;
		r2 -= r3;
		x_pos = r0;
		y_pos = r2;

		/* sines & cosines are 17.15 */
		x_inc <<= 1; y_inc <<= 1; x_pos <<= 1; y_pos <<= 1;
		x_pos += x_inc;
		y_pos += y_inc;

		/* translate to the view position */
		x_pos += v->x_pos << 7;
		y_pos += v->y_pos << 7;

		x_pix = 0;

		/* normalised coordinates */
		nx_pos = x_pos; ny_pos = y_pos; nx_inc = x_inc; ny_inc = y_inc;
		if (x_inc & 0x80000000u) { nx_inc = absu(nx_inc); nx_pos = floor_width - x_pos - 1; }
		if (y_inc & 0x80000000u) { ny_inc = absu(ny_inc); ny_pos = floor_height - y_pos - 1; }

		if (!neg_of(nx_pos - floor_width)) goto done_line;
		if (!neg_of(ny_pos - floor_height)) goto done_line;

		/* blitter increments for the line */
		inc = ((y_inc >> 16) << 16) | (x_inc >> 16);
		finc = (y_inc << 16) | ((x_inc << 16) >> 16);
		iinc = z2iinc(depth_inc >> 7);

		/* steps to reach the maze for x and y */
		r0 = 0xFFFFFFFFu; r1 = 0xFFFFFFFFu;
		if (nx_pos & 0x80000000u) {
			if (nx_inc == 0) goto done_line;
			r0 = divu(~nx_pos, nx_inc);
		}
		if (ny_pos & 0x80000000u) {
			if (ny_inc == 0) goto done_line;
			r1 = divu(~ny_pos, ny_inc);
		}
		r0 += 1; r1 += 1;

		if ((r0 | r1) != 0) {
			/* step by the greater */
			if (!neg_of(r1 - r0)) r0 = r1;
			/* step_x: clear pixels before the edge of the map */
			if (!neg_of(r0 - SCREEN_PIXWIDTH)) goto done_line;
			x_pix += r0;
			fill_row(scr, 0, (int)(const_199 - y_line), (int)(r0 & 0xFFFF), PAT);   /* FLOOR */
			fill_row(scr, 0, (int)y_line, (int)(r0 & 0xFFFF), PAT);                 /* CEILING */
			goto line_loop;
		}
		goto no_1ststep;

	line_loop:
		/* step x and y by r0 pixels */
		x_pos += mult(r0, x_inc) + (mult(r0, x_inc >> 16) << 16);
		y_pos += mult(r0, y_inc) + (mult(r0, y_inc >> 16) << 16);
		nx_pos += mult(r0, nx_inc) + (mult(r0, nx_inc >> 16) << 16);
		ny_pos += mult(r0, ny_inc) + (mult(r0, ny_inc >> 16) << 16);
		if (!neg_of(nx_pos - floor_width)) goto done_line;
		if (!neg_of(ny_pos - floor_height)) goto done_line;

	no_1ststep:
		{
			u32 cell = MAZE_DATA + ((((y_pos >> 23) * v->maze_width) + (x_pos >> 23)) << MAZE_BLOCK_SHIFT);
			u32 cbyte = rd8(m, cell + CEILING);
			u32 fbyte = rd8(m, cell + FLOOR);
			u32 a1pix = (((y_pos << 9) >> 25) << 16) | ((x_pos << 9) >> 25);
			u32 a1fpix = (y_pos << 16) | ((x_pos << 16) >> 16);
			u32 save_x_pix = x_pix;

			/* distance to the tile edge for x and y */
			xtemp = divu((~(nx_pos << 9)) >> 9, nx_inc);
			r3 = divu((~(ny_pos << 9)) >> 9, ny_inc);
			xtemp &= 0x7FFFFFFFu; r3 &= 0x7FFFFFFFu;
			xtemp += 1; r3 += 1;
			if (!(xtemp < r3)) xtemp = r3;          /* jr CS: keep the smaller */

			x_pix += xtemp;
			if (!neg_of(x_pix - SCREEN_PIXWIDTH)) { /* not beyond 320 */
				x_pix -= SCREEN_PIXWIDTH;
				xtemp -= x_pix;
				x_pix = SCREEN_PIXWIDTH;
			}
			/* FLOOR */
			tex_row(m, ((fbyte - 1) << 15) + save_fs, a1pix, a1fpix, inc, finc,
				scr, (int)save_x_pix, (int)(const_199 - y_line), (int)(xtemp & 0xFFFF), iinc);
			/* CEILING */
			tex_row(m, ((cbyte - 1) << 15) + save_fs, a1pix, a1fpix, inc, finc,
				scr, (int)save_x_pix, (int)y_line, (int)(xtemp & 0xFFFF), iinc);

			if (x_pix == SCREEN_PIXWIDTH) continue;  /* all_done */
			r0 = xtemp;
			goto line_loop;
		}

	done_line:
		{
			u32 r3d = x_pix;
			x_pix -= SCREEN_PIXWIDTH;
			if (!neg_of(x_pix)) continue;            /* jump GE,(all_done) */
			x_pix = 0u - x_pix;
			fill_row(scr, (int)r3d, (int)(const_199 - y_line), (int)(x_pix & 0xFFFF), PAT);
			fill_row(scr, (int)r3d, (int)y_line, (int)(x_pix & 0xFFFF), PAT);
		}
	}
	/* clear the middle band this code does not draw */
	{
		int y;
		for (y = (SCREEN_HEIGHT / 2) - CLEAR_LINES; y < (SCREEN_HEIGHT / 2) + CLEAR_LINES; y++)
			fill_row(scr, 0, y, SCREEN_PIXWIDTH, PAT);
	}
}
