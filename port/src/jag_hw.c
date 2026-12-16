/* Jaguar hardware for the native port (see jag_hw.h).  Semantics as port/pc/jagpc.c (checked there against
 * BigPEmu): pad matrix of readpad, EEPROM of EEPRIM.S, OP object formats, CRY add for RMW objects. */
#include <string.h>
#include "jag_hw.h"
#include "cry_tab.h"
#include "jag_gpu.h"

volatile u8 jhw_keys[JK_N];
void (*jhw_gpu_go)(u32 pc);
int (*jhw_gpu_running)(void);
u32 jhw_gpu_pc;
u16 jhw_int1_enable, jhw_int1_pending;
static u8 dsp_ram_own[0x2000];
u8 *jhw_dsp_ram = dsp_ram_own;
volatile u16 jhw_jpit[2];        /* JPIT1 ($F10000, prescaler), JPIT2 ($F10002, divider) as the game last wrote them */
u16 jhw_ee[64];
volatile int jhw_ee_dirty;

static u8 tom_own[0x400];
static u8 clut_own[0x200];
u8 *jhw_tom = tom_own, *jhw_clut = clut_own;
#define tom jhw_tom
#define clut jhw_clut
static u32 dsp_regs[0x40];
static u16 joy_select = 0xFFFF;

static u16 rdw(const u8 *p) { return (u16)(p[0] << 8 | p[1]); }
static void wrw(u8 *p, u32 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }
u16 jhw_vmode(void) { return rdw(tom + 0x28); }

/* ---- pad (active low; rows selected by JOYSTICK bits 0-3) ---- */
static u16 joy_stick(void)
{
	static const u8 m[4][4] = { { JK_UP, JK_DOWN, JK_LEFT, JK_RIGHT }, { JK_STAR, JK_7, JK_4, JK_1 },
	                            { JK_0, JK_8, JK_5, JK_2 }, { JK_HASH, JK_9, JK_6, JK_3 } };
	u16 v = 0xFFFF;
	int r, j;
	for (r = 0; r < 4; r++)
		if (!(joy_select & (1 << r)))
			for (j = 0; j < 4; j++) if (jhw_keys[m[r][j]]) v &= (u16)~(0x100 << j);
	return v;
}
static u16 joy_buts(void)
{
	u16 v = 0xFFEF;                                  /* bit 4 = 0: PAL */
	if (!(joy_select & 1)) { if (jhw_keys[JK_PAUSE]) v &= ~1; if (jhw_keys[JK_A]) v &= ~2; }
	if (!(joy_select & 2) && jhw_keys[JK_B]) v &= ~2;
	if (!(joy_select & 4) && jhw_keys[JK_C]) v &= ~2;
	if (!(joy_select & 8) && jhw_keys[JK_OPTION]) v &= ~2;
	return v;
}

/* ---- EEPROM 93C46 ---- */
static int ee_bits, ee_cmd, ee_out_bits, ee_do = 1, ee_wen, ee_wcount = -1, ee_waddr;
static u32 ee_out;
static void ee_cs(void)
{
	if (ee_wcount == 16 && ee_wen) { jhw_ee[ee_waddr] = (u16)ee_out; jhw_ee_dirty = 1; }
	ee_bits = 0; ee_cmd = 0; ee_out_bits = 0; ee_wcount = -1; ee_do = 1;
}
static void ee_clock_in(int bit)
{
	if (ee_wcount >= 0) { if (ee_wcount < 16) { ee_out = (ee_out << 1) | (u32)bit; ee_wcount++; } return; }
	if (ee_bits == 0 && !bit) return;
	ee_cmd = (ee_cmd << 1) | bit;
	if (++ee_bits < 9) return;
	{
		int op = (ee_cmd >> 6) & 3, addr = ee_cmd & 63;
		ee_bits = 0;
		if (op == 2) { ee_out = jhw_ee[addr]; ee_out_bits = 16; ee_do = 0; }
		else if (op == 1) { ee_waddr = addr; ee_wcount = 0; ee_out = 0; }
		else if (op == 0) { if ((addr >> 4) == 3) ee_wen = 1; else if ((addr >> 4) == 0) ee_wen = 0; }
		ee_cmd = 0;
	}
}
static void ee_clock_out(void)
{
	if (ee_out_bits > 0) { ee_do = (int)((ee_out >> 15) & 1); ee_out <<= 1; ee_out_bits--; }
	else ee_do = 1;
}

/* ---- register access ---- */
static u32 rd16(u32 a)
{
	if (a < 0xF00400) {
		if (a == 0xF00004 || a == 0xF00006) return 0;
		if (a == 0xF000E0) return jhw_int1_pending;
		return rdw(tom + (a & 0x3FF));
	}
	if (a < 0xF00800) return rdw(clut + (a & 0x1FF));
	if (a < 0xF02000) return 0;
	if (a >= 0xF02100 && a < 0xF02300) {
		u32 v = (a & ~3u) == 0xF02114 ? (u32)(jhw_gpu_running && jhw_gpu_running()) : (a & ~3u) == 0xF02110 ? jhw_gpu_pc : g_rd32(a & ~3u);
		return (a & 2) ? (v & 0xFFFF) : (v >> 16);
	}
	if (a >= 0xF03000 && a < 0xF04000) return g_rd16(a);
	if (a == 0xF14000) return joy_stick() & (0xFFFEu | (u32)ee_do);
	if (a == 0xF14002) return joy_buts();
	if (a >= 0xF14800 && a < 0xF14804) { ee_clock_out(); return 0xFFFF; }
	if (a >= 0xF15000 && a < 0xF15004) { ee_cs(); return 0xFFFF; }
	if (a >= 0xF1B000 && a < 0xF1D000) return rdw(jhw_dsp_ram + (a - 0xF1B000));
	if (a >= 0xF1A100 && a < 0xF1A200) { u32 v = dsp_regs[(a - 0xF1A100) >> 2]; return (a & 2) ? (v & 0xFFFF) : (v >> 16); }
	return 0;
}

static void wr16(u32 a, u32 v)
{
	v &= 0xFFFF;
	if (a < 0xF00400) {
		if (a == 0xF000E0) { jhw_int1_enable = (u16)(v & 0x1F); jhw_int1_pending &= (u16)~(v >> 8); return; }
		if (a == 0xF000E2) return;
		wrw(tom + (a & 0x3FF), v); return;
	}
	if (a < 0xF00800) { wrw(clut + (a & 0x1FF), v); return; }
	if (a < 0xF02000) return;
	if (a >= 0xF02100 && a < 0xF02300) {
		u32 l = g_rd32(a & ~3u);
		l = (a & 2) ? ((l & 0xFFFF0000u) | v) : ((l & 0xFFFF) | (v << 16));
		if (a >= 0xF02200 && (a & ~3u) != 0xF02238) g_wr32(a & ~3u, l);
		return;
	}
	if (a >= 0xF03000 && a < 0xF04000) { g_wr16(a, (u16)v); return; }
	if (a == 0xF14000) { joy_select = (u16)v; return; }
	if (a == 0xF10000 || a == 0xF10002) { jhw_jpit[(a >> 1) & 1] = (u16)v; return; }   /* DSP timer 1: the music's tick */
	if (a >= 0xF14800 && a < 0xF14804) { ee_clock_in((int)(v & 1)); return; }
	if (a >= 0xF15000 && a < 0xF15004) { ee_cs(); return; }
	if (a >= 0xF1B000 && a < 0xF1D000) { wrw(jhw_dsp_ram + (a - 0xF1B000), v); return; }
	if (a >= 0xF1A100 && a < 0xF1A200) {
		u32 *r = &dsp_regs[(a - 0xF1A100) >> 2];
		*r = (a & 2) ? ((*r & 0xFFFF0000u) | v) : ((*r & 0xFFFF) | (v << 16));
	}
}

u32 jhw_read(u32 a, int size)
{
	a &= 0xFFFFFF;
	if (size == 4) {
		if (a == 0xF02114) return (u32)(jhw_gpu_running && jhw_gpu_running());
		if (a == 0xF02110) return jhw_gpu_pc;
		if ((a >= 0xF02100 && a < 0xF02300) || (a >= 0xF03000 && a < 0xF04000)) return g_rd32(a);
		return (rd16(a) << 16) | rd16(a + 2);
	}
	if (size == 2) return rd16(a & ~1u);
	{ u32 w = rd16(a & ~1u); return (a & 1) ? (w & 0xFF) : (w >> 8); }
}

void jhw_write(u32 a, u32 v, int size)
{
	a &= 0xFFFFFF;
	if (size == 4) {
		if (a == 0xF02110) { jhw_gpu_pc = v; return; }
		if (a == 0xF02114) { if ((v & 1) && jhw_gpu_go) jhw_gpu_go(jhw_gpu_pc); return; }
		if ((a >= 0xF02100 && a < 0xF02300) || (a >= 0xF03000 && a < 0xF04000)) { g_wr32(a, v); return; }
		wr16(a, v >> 16); wr16(a + 2, v);
		return;
	}
	if (size == 2) { wr16(a & ~1u, v); return; }
	if (a >= 0xF14800 && a < 0xF14804) { ee_clock_in((int)(v & 1)); return; }
	if (a >= 0xF15000 && a < 0xF15004) { ee_cs(); return; }
	if (a >= 0xF1B000 && a < 0xF1D000) { jhw_dsp_ram[a - 0xF1B000] = (u8)v; return; }
	if (a >= 0xF03000 && a < 0xF04000) { g_wr8(a, (u8)v); return; }
	if (a == 0xF14000 || a == 0xF14001) { joy_select = (u16)((a & 1) ? ((joy_select & 0xFF00) | (v & 0xFF)) : ((joy_select & 0xFF) | ((v & 0xFF) << 8))); return; }
	{
		u32 w = rd16(a & ~1u);
		w = (a & 1) ? ((w & 0xFF00) | (v & 0xFF)) : ((w & 0xFF) | ((v & 0xFF) << 8));
		wr16(a & ~1u, w);
	}
}

/* ---- Object Processor, whole frame ---- */
#define LBW 720
static u16 lb[LBW];                  /* the line being composed (CRY), stays in the data cache */
/* A line whose first object is an opaque 16-bit bitmap (the maze picture) is not copied: the line keeps a pointer to
 * that bitmap ("base") and copies an 8-pixel block into lb only when a later object draws there (dirty).  Blocks
 * outside the base are filled with the background and count as dirty.  State per visible line:
 * 0 nothing drawn yet (background), 1 everything in lb, 2 base + dirty blocks. */
#define NBLK (LBW / 8)
static u8 ln_state[1], ln_dirty[1][NBLK];
static const u8 *ln_base[1];
static const int cur_ln = 0;
static int op_x0, op_x1;
static u16 op_bg;
static u16 lut[65536];
static int lut_mode = -1;
/* CRY mode: a 32 KB table indexed by CRY >> 2 (Y in 64 steps, the middle of each step): RGB565 keeps at most 6 bits
 * of a channel, and the part of the table a frame uses fits much better into the 8 KB data cache of the 68060 */
int jhw_lut_small = 1;
static u16 lut2[16384];
static const u16 *cv_lut;
static int cv_sh;
/* RGB=ON: a line whose base is a maze screen in RGB565; blocks of it copied into lb go back to CRY through inv[]
 * (lut[inv[x]] == x for every x the table gives, so untouched pixels come out the same; only the HUD's adding is
 * done on a CRY value of the same colour instead of the original one) */
static int ln_rgb;
static u16 inv[65536];
static const u16 *inv_for;
static void inv_build(void)
{
	s32 c;
	inv_for = cv_lut;
	memset(inv, 0, sizeof inv);
	/* of the CRY values giving one RGB565 colour the brightest (largest Y): its hue is the closest one to that colour,
	 * so the HUD's adding to the hue nibbles goes the right way also on dark pixels */
	for (c = 0; c <= (cv_sh ? 16383 : 65535); c++) {
		u16 v = (u16)(c << cv_sh | (cv_sh ? 2 : 0)), r = cv_lut[c];
		if (!inv[r] || (v & 0xFF) > (inv[r] & 0xFF)) inv[r] = v;
	}
}
static int scr_rgb(u32 data)                   /* data of a 16-bit object lies in a maze screen kept in RGB565 */
{
	data &= 0xFFFFFF;
	return data >= JAG_SCR0 && data < JAG_SCR_END && jag_rgb_buf[data >= JAG_SCR1];
}

static void lut_build(int mode)
{
	u32 c;
	for (c = 0; c < 65536; c++) {
		u32 r, g, b;
		if (mode == 1 || (mode == 2 && (c & 1))) {            /* RGB16: R5 B5 G6 */
			r = (c >> 11) << 3; b = ((c >> 6) & 0x1F) << 3; g = (c & 0x3F) << 2;
		} else {
			u32 ci = c >> 8, y = c & 0xFF;
			r = cry_red[ci] * y / 255; g = cry_green[ci] * y / 255; b = cry_blue[ci] * y / 255;
		}
		lut[c] = (u16)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
	}
	for (c = 0; c < 16384; c++) {
		u32 ci = c >> 6, y = (c & 63) << 2 | 2;
		u32 r = cry_red[ci] * y / 255, g = cry_green[ci] * y / 255, b = cry_blue[ci] * y / 255;
		lut2[c] = (u16)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
	}
	lut_mode = mode;
}

int jhw_op_skip;
int jhw_op_intro;   /* the intro runs: the scaled objects and the colours of a whole line the morning way (the new, faster
                    * way changed the rhythm of pictures and steps: the ALIEN word jumped, Amiga 1 15.12.2026) */
int jhw_op_scaled_tail;   /* 1: old way, a scaled object goes on while its remainder is not 0 */
u32 (*jhw_op_clock)(void);
struct jhw_op_prof jhw_op_prof[32];
int jhw_op_prof_kind;          /* 1: jhw_op_prof by kind of object, not by address */
     /* measurements: bit 0 = no object list, bit 1 = no colour conversion, bit 2 = no line buffer fill,
                      * bit 3 = no objects of (bits 4..11) bits per pixel */
static u16 clut16[256];      /* CLUT as words, copied at the start of each picture */
#if defined(__mc68000__)
static u32 rd32m(u32 a) { return *(const u32 *)(jag_ram + (a & 0x1FFFFC)); }
#else
static u32 rd32m(u32 a) { const u8 *p = jag_ram + (a & 0x1FFFFF); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
#endif
static u32 mrd32(u32 a)
{
	if (a < 0x400000) return rd32m(a);
	if (a >= 0x800000 && a - 0x800000 < jag_rom_size) { const u8 *p = jag_rom + (a - 0x800000); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
	return 0;
}

static u8 sat_y[512], sat_n[48];          /* clamp tables: Y + 128 -> 0..255, nibble + 16 -> 0..15 */
static void sat_init(void)
{
	int i;
	if (sat_n[47]) return;
	for (i = 0; i < 512; i++) sat_y[i] = (u8)(i < 128 ? 0 : i > 383 ? 255 : i - 128);
	for (i = 0; i < 48; i++) sat_n[i] = (u8)(i < 16 ? 0 : i > 31 ? 15 : i - 16);
}
static inline u16 cry_add(u32 o, u32 c)       /* RMW: C and R nibbles and Y byte added signed, clamped */
{
	u32 cc = sat_n[(o >> 12) + 16 + (u32)((s16)c >> 12)];
	u32 rr = sat_n[((o >> 8) & 15) + 16 + (u32)((s16)(u16)(c << 4) >> 12)];
	u32 yy = sat_y[(o & 0xFF) + 128 + (u32)(s8)(c & 0xFF)];
	return (u16)(cc << 12 | rr << 8 | yy);
}

#if defined(__mc68000__) && defined(AVP_OP_ASM)
void op_conv_line(u16 *out, const u16 *lb, const u16 *base, const u8 *dirty, const u16 *lut, s32 nblk, u16 *tmp, s32 shift, s32 rawbase);
void op_conv_rgb16(u16 *out, const u16 *lb, const u16 *base, const u8 *dirty, s32 nblk, u16 *tmp);   /* op68k.s */
#endif
static void ln_fill(int a, int b)       /* background into lb[a..b) */
{
	for (; a < b; a++) lb[a] = op_bg;
}
static inline void blk_copy(int b)               /* block b of the base into lb */
{
	const u8 *s = ln_base[cur_ln] + b * 16;
	if (ln_rgb) {
		u16 *d = lb + b * 8;
		int i;
#if defined(__mc68000__)
		const u16 *q = (const u16 *)s;
		for (i = 0; i < 8; i++) d[i] = inv[q[i]];
#else
		for (i = 0; i < 8; i++) d[i] = inv[s[2 * i] << 8 | s[2 * i + 1]];
#endif
	} else
#if defined(__mc68000__)
	{ u32 *d = (u32 *)(lb + b * 8); const u32 *q = (const u32 *)s; d[0] = q[0]; d[1] = q[1]; d[2] = q[2]; d[3] = q[3]; }
#else
	{ int i; for (i = 0; i < 8; i++) lb[b * 8 + i] = (u16)(s[2 * i] << 8 | s[2 * i + 1]); }
#endif
	ln_dirty[cur_ln][b] = 1;
}
static void ln_ensure(int x, int n)       /* pixels x..x+n-1 about to be drawn on a line in state 2 */
{
	int b, b1;
	if (x < op_x0) { n -= op_x0 - x; x = op_x0; }
	if (x + n > op_x1) n = op_x1 - x;
	if (n <= 0) return;
	for (b = x >> 3, b1 = (x + n - 1) >> 3; b <= b1; b++) if (!ln_dirty[cur_ln][b]) blk_copy(b);
}
static void ln_all(void)                  /* the whole line into lb (state 2 -> 1); state 0 -> 1 */
{
	if (ln_state[cur_ln] == 2) ln_ensure(op_x0, op_x1 - op_x0);
	else if (ln_state[cur_ln] == 0) ln_fill(op_x0, op_x1);
	ln_state[cur_ln] = 1;
}

/* RMW with a CLUT colour: per colour a table old C/R byte -> new C/R byte and the Y offset into sat_y (built on first use
 * in a picture) */
static u8 add_cr[256][256], add_ok[256];
static u16 add_y[256], add_c[256];
static void add_prep(u32 p)
{
	u32 c = clut16[p], o;
	add_ok[p] = 1;
	if (add_c[p] == c && add_y[p]) return;           /* same colour as when the table was built */
	add_c[p] = (u16)c;
	for (o = 0; o < 256; o++) add_cr[p][o] = (u8)(cry_add(o << 8, c) >> 8);
	add_y[p] = (u16)(128 + (u32)(s8)(c & 0xFF));
}
#define ADD8(dst, p) do { u32 o_ = (dst); if (!add_ok[p]) add_prep(p); (dst) = (u16)(add_cr[p][o_ >> 8] << 8 | sat_y[(o_ & 0xFF) + add_y[p]]); } while (0)

static void put_pix(int x, u16 c, int trans, int rmw)
{
	if ((unsigned)x >= LBW) return;
	if (trans && c == 0) return;
	if (rmw) {
		u16 o = lb[x];
		int cc = (o >> 12) + ((s16)c >> 12), rr = ((o >> 8) & 15) + ((s16)(u16)(c << 4) >> 12), yy = (o & 0xFF) + (s8)(c & 0xFF);
		cc = cc < 0 ? 0 : cc > 15 ? 15 : cc;
		rr = rr < 0 ? 0 : rr > 15 ? 15 : rr;
		yy = yy < 0 ? 0 : yy > 255 ? 255 : yy;
		lb[x] = (u16)(cc << 12 | rr << 8 | yy);
		return;
	}
	lb[x] = c;
}

/* per-frame state of bitmap objects (instead of the hardware write-back) */
#define MAXOBJ 96
static struct { u32 addr, data, base; int height, rem; u32 rlo, rhi; } st[MAXOBJ];
static int nst;
#define op_collect 0

static int obj_state(u32 a, u32 lo, u32 hi, u32 p2lo)
{
	int i;
	for (i = 0; i < nst; i++) if (st[i].addr == a) return i;
	if (nst == MAXOBJ) return -1;
	st[nst].addr = a; st[nst].data = st[nst].base = (hi >> 11) << 3; st[nst].height = (int)((lo >> 14) & 0x3FF); st[nst].rem = (int)((p2lo >> 16) & 0xFF);
	st[nst].rlo = 0xFFFFFFFFu; st[nst].rhi = 0;
	return nst++;
}

/* Own HUD (jhw_hud_mini): the game draws its HUD picture (320x200, 8 bit) as always, the port shows only parts of
 * it, moved: energy and score top left, the motion tracker where it is, the selected weapon with its ammo bar
 * bottom right; no frame, face, SCORE / SECURITY.  Places measured on the World cartridge (docs/PORTING.md 5l). */
int jhw_hud_mini;
static u8 hud_mini[320 * 200];
static int hud_mini_done;
static u8 hud_row[200];   /* rows of hud_mini with something in them (cleared row by row, not all 64 KB) */
#define TRK_X 6          /* left edge of the halved motion tracker */
#define HUD_FRAME 0xEB   /* colour of the frame lines (also of the score digits) */
#define MAP_ON   0x391F2 /* map_on (byte): the automap is shown */
#define MAP_INFO 0x310D6 /* map_info: pointer to x, y, w, h of the map in the HUD picture */

static void hud_copy(const u8 *src, int x0, int y0, int x1, int y1, int dx, int dy, int mode)
{                     /* mode 0 all, 1 without HUD_FRAME, 2 only HUD_FRAME, 3 only the HUD colours 224-255 */
	int x, y;
	for (y = y0; y <= y1; y++)
		for (x = x0; x <= x1; x++) {
			u8 c = src[y * 320 + x];
			if (!c || (mode == 1 && c == HUD_FRAME) || (mode == 2 && c != HUD_FRAME) || (mode == 3 && c < 224)) continue;
			hud_mini[(y - y0 + dy) * 320 + (x - x0 + dx)] = c; hud_row[y - y0 + dy] = 1;
		}
}

/* digit drawn by the game's print_18 at (x, y) of the HUD picture (foreground colour $E3), found in its font */
static int hud_digit(const u8 *src, int x, int y, int rows, int bits, const u8 *font, int pitch)
{
	int d, r, b;
	for (d = 0; d < 10; d++) {
		for (r = 0; r < rows; r++) {
			int m = 0;
			for (b = 0; b < bits; b++) m = m << 1 | (src[(y + r) * 320 + x + b] == 0xE3);
			if (m != font[r * pitch + d] >> (8 - bits)) break;
		}
		if (r == rows) return d;
	}
	return -1;
}

static int hud_mini_build(u32 base)                    /* 0: not the marine's game HUD, shown as it is */
{
	static const u8 bar_y[4] = { 34, 74, 116, 163 }, ico_y0[4] = { 48, 88, 127, 176 }, ico_y1[4] = { 65, 105, 157, 194 };
	const u8 *src = jag_ram + base;
	int x, y, w, k, sx = 231;
	if (base > 0x200000u - 320u * 200u || src[100 * 320 + 20] != HUD_FRAME || src[100 * 320 + 298] != HUD_FRAME ||
	    src[25 * 320 + 150] != HUD_FRAME || src[100 * 320 + 79] != HUD_FRAME) return 0;   /* its frame lines */
	for (y = 0; y < 200; y++) if (hud_row[y]) { memset(hud_mini + y * 320, 0, 320); hud_row[y] = 0; }
	hud_copy(src, 248, 7, 297, 21, 4, 4, 1);                  /* energy */
	for (x = 151; x < 231; x++)                              /* score: leading zeros are blank, so move it left */
		for (y = 8; y <= 16; y++) if (src[y * 320 + x] == HUD_FRAME) { sx = x; x = 231; break; }
	hud_copy(src, sx, 8, 231, 16, 6, 22, 2);
	/* motion tracker (x 20-108, y 110-199) without the frame lines in it, half its size, in the bottom left corner;
	 * each new pixel takes the highest colour of the 2x2 old ones under it (the HUD colours get brighter upwards,
	 * so thin lines stay) */
	{
		static u8 trk[90 * 89];
		int i, j;
		for (y = 0; y < 90; y++)
			for (x = 0; x < 89; x++) {
				int sx2 = x + 20, sy2 = y + 110;
				u8 c = src[sy2 * 320 + sx2];
				if (c == HUD_FRAME && (sx2 <= 21 || sx2 == 78 || sx2 == 79 || sy2 >= 198)) c = 0;
				trk[y * 89 + x] = c;
			}
		for (j = 0; j < 45; j++)
			for (i = 0; i < 45; i++) {
				int ox = i * 2, oy = j * 2;
				u8 c = trk[oy * 89 + ox], c2;
				if (ox + 1 < 89 && (c2 = trk[oy * 89 + ox + 1]) > c) c = c2;
				if (oy + 1 < 90 && (c2 = trk[(oy + 1) * 89 + ox]) > c) c = c2;
				if (ox + 1 < 89 && oy + 1 < 90 && (c2 = trk[(oy + 1) * 89 + ox + 1]) > c) c = c2;
				if (c) { hud_mini[(155 + j) * 320 + TRK_X + i] = c; hud_row[155 + j] = 1; }
			}
	}
	/* its distance read-out ("15:00": two digits of the 8x9 font, two of the 5-line one) again with the game's
	 * small font, as halved digits cannot be read: the fonts are the game's digfont (RAM $67600) and tinyfont
	 * (cartridge $96B528) */
	if (jag_rom && jag_rom_size > 0x16B528u + 5u * 16u) {
		const u8 *big = jag_ram + 0x67600, *tiny = jag_rom + 0x16B528;
		int dg[4], n, r;
		dg[0] = hud_digit(src, 48, 184, 9, 8, big, 10); dg[1] = hud_digit(src, 58, 184, 9, 8, big, 10);
		dg[2] = hud_digit(src, 70, 188, 5, 3, tiny, 16); dg[3] = hud_digit(src, 74, 188, 5, 3, tiny, 16);
		if (dg[0] >= 0 && dg[1] >= 0 && dg[2] >= 0 && dg[3] >= 0) {
			int x0 = TRK_X + 13;
			for (y = 191; y <= 197; y++) { hud_row[y] = 1; for (x = TRK_X + 5; x <= TRK_X + 38; x++) hud_mini[y * 320 + x] = HUD_FRAME; }   /* the box */
			for (n = 0; n < 4; n++) {
				int dx = x0 + n * 4 + (n >= 2 ? 2 : 0);
				for (r = 0; r < 5; r++) for (x = 0; x < 3; x++)
					if (tiny[r * 16 + dg[n]] & (0x80 >> x)) hud_mini[(192 + r) * 320 + dx + x] = 0xE3;
			}
			hud_mini[193 * 320 + x0 + 8] = hud_mini[195 * 320 + x0 + 8] = 0xE3;   /* the colon */
		}
	}
	if (jag_ram[MAP_ON]) {                                /* the automap (key 8): the GPU draws it into the HUD picture */
		u32 p = (u32)jag_ram[MAP_INFO] << 24 | (u32)jag_ram[MAP_INFO + 1] << 16 | (u32)jag_ram[MAP_INFO + 2] << 8 | jag_ram[MAP_INFO + 3];
		if (p && p < 0x200000u - 8u) {                        /* map_x, map_y, map_w, map_h: the same place in the own HUD */
			int mx = (s16)(jag_ram[p] << 8 | jag_ram[p + 1]), my = (s16)(jag_ram[p + 2] << 8 | jag_ram[p + 3]);
			int mw = (s16)(jag_ram[p + 4] << 8 | jag_ram[p + 5]), mh = (s16)(jag_ram[p + 6] << 8 | jag_ram[p + 7]);
			int x1 = mx + mw - 1, y1 = my + mh - 1;
			if (mx < 0) mx = 0;
			if (my < 0) my = 0;
			if (x1 > 319) x1 = 319;
			if (y1 > 199) y1 = 199;
			if (mx <= x1 && my <= y1) hud_copy(src, mx, my, x1, y1, mx, my, 1);
		}
	}
	k = (int)(jag_ram[0x2F306] << 8 | jag_ram[0x2F307]) - 1;  /* cur_wepno, 1..4 */
	if (k >= 0 && k < 4) {
		int iy = 199 - (ico_y1[k] - ico_y0[k]);             /* in the bottom right corner */
		hud_copy(src, 245, ico_y0[k], 297, ico_y1[k], 266, iy, 3);   /* without the coloured box of the selected one */
		w = iy - 11;                                          /* its ammo bar above it */
		hud_copy(src, 249, bar_y[k], 297, bar_y[k] + 7, 270, w, 1);
	}
	return 1;
}

int jhw_hud_mini_bench(void) { return hud_mini_build(0x57C00); }   /* measurements (op_test) */

/* Smoother scaled objects (jhw_op_smooth, an addition to the original): the intro moves its big words in steps
 * (ALIEN: 8 pixels and 1/32 of scale every ~3.4 frames).  Per scaled object the last two steps are kept; a picture
 * shows the position and scale between them, by the VBlanks since the step (jhw_vbl), so the word glides one step
 * behind the game.  Changes larger than a step of such an animation, and steps that move the object up or down
 * (PREDATOR flies in diagonally: its height cannot be shown in between), are shown at once. */
int jhw_op_smooth;
u32 jhw_vbl;
static u32 op_pic;                 /* pictures composed (the values are worked out once per picture) */
static struct { u32 addr, pic, t, per; s32 x, y, hs, vs, px, phs, pvs, dx, dhs, dvs; } sm[8];
static void smooth_obj(u32 a, int ypos, int *xpos, int *hs, int *vs)
{
	int i, f;
	for (i = 0; i < 8 && sm[i].addr && sm[i].addr != a; i++) ;
	if (i == 8) return;
	if (!sm[i].addr) {
		sm[i].addr = a; sm[i].y = ypos; sm[i].x = sm[i].px = sm[i].dx = *xpos; sm[i].hs = sm[i].phs = sm[i].dhs = *hs; sm[i].vs = sm[i].pvs = sm[i].dvs = *vs;
		sm[i].t = jhw_vbl; sm[i].per = 1; sm[i].pic = op_pic;
		return;
	}
	if (sm[i].pic != op_pic) {         /* first line of this object in this picture */
		sm[i].pic = op_pic;
		if (*xpos != sm[i].x || *hs != sm[i].hs || *vs != sm[i].vs || ypos != sm[i].y) {   /* the game made a step */
			int big = ypos != sm[i].y || *xpos - sm[i].x > 40 || sm[i].x - *xpos > 40 || *hs - sm[i].hs > 8 || sm[i].hs - *hs > 8 || *vs - sm[i].vs > 8 || sm[i].vs - *vs > 8;
			u32 per = jhw_vbl - sm[i].t;
			sm[i].px = big ? *xpos : sm[i].dx; sm[i].phs = big ? *hs : sm[i].dhs; sm[i].pvs = big ? *vs : sm[i].dvs;   /* from what is shown */
			sm[i].per = per < 1 ? 1 : per > 8 ? 8 : per;
			sm[i].t = jhw_vbl; sm[i].x = *xpos; sm[i].y = ypos; sm[i].hs = *hs; sm[i].vs = *vs;
		}
		f = (int)((jhw_vbl - sm[i].t) * 256u / sm[i].per); if (f > 256) f = 256;
		sm[i].dx = sm[i].px + (((sm[i].x - sm[i].px) * f) >> 8);
		sm[i].dhs = sm[i].phs + (((sm[i].hs - sm[i].phs) * f) >> 8);
		sm[i].dvs = sm[i].pvs + (((sm[i].vs - sm[i].pvs) * f) >> 8);
	}
	if (*xpos == sm[i].x && *hs == sm[i].hs && *vs == sm[i].vs) { *xpos = sm[i].dx; *hs = sm[i].dhs; *vs = sm[i].dvs; }
}

static void op_bitmap(u32 a, u32 lo, u32 hi, int scaled, int vc, int draw)
{
	u32 p1lo = mrd32(a + 12), p1hi = mrd32(a + 8);
	u32 p2lo = scaled ? mrd32(a + 20) : 0;
	int ypos = (int)((lo >> 3) & 0x7FF);
	int k, i, xpos, depth, pitch, dwidth, iwidth, index, reflect, rmw, trans, firstpix, hscale, vscale, bpp, ppp, skip, step;
	u32 data;
	if (ypos > vc) return;
	xpos = (int)(p1lo & 0xFFF); if (xpos & 0x800) xpos -= 0x1000;
	depth = (int)((p1lo >> 12) & 7); pitch = (int)((p1lo >> 15) & 7); dwidth = (int)((p1lo >> 18) & 0x3FF);
	iwidth = (int)((p1lo >> 28) | ((p1hi & 0x3F) << 4)); index = (int)((p1hi >> 6) & 0x7F);
	reflect = (int)((p1hi >> 13) & 1); rmw = (int)((p1hi >> 14) & 1); trans = (int)((p1hi >> 15) & 1); firstpix = (int)((p1hi >> 17) & 0x3F);
	hscale = scaled ? (int)(p2lo & 0xFF) : 32; vscale = scaled ? (int)((p2lo >> 8) & 0xFF) : 32;
	if (scaled && jhw_op_smooth && !op_collect && hscale && vscale) smooth_obj(a, ypos, &xpos, &hscale, &vscale);
	if (draw && depth <= 5 && !(jhw_op_skip & 0x10000)) {
		/* nothing of it in the visible part of the line (menus: 1-bit objects at x 320; the intro's words before they
		 * come in): gone at once, without looking up its state - nothing it would draw could be seen */
		int wpx = iwidth * (64 >> depth) - (depth < 5 ? firstpix >> depth : 0), lo0;
		if (scaled) wpx = wpx * (hscale ? hscale : 1) / 32;
		lo0 = reflect ? xpos - wpx + 1 : xpos;
		if (wpx <= 0 || lo0 >= op_x1 || lo0 + wpx <= op_x0) return;
	}
	k = obj_state(a, lo, hi, p2lo);
	if (k < 0) return;
	if (st[k].height == 0 && (!scaled || st[k].rem == 0 || !jhw_op_scaled_tail)) return;   /* scaled: nothing once its rows are used up (garbage rows under the title logo) */
	data = st[k].data;
#ifdef OP_COUNT
	if (draw) { extern long op_cnt[8][3]; op_cnt[depth][0]++; op_cnt[depth][1] += iwidth; op_cnt[depth][2] += scaled; }
#endif
	if (draw && (jhw_op_skip & 8) && (1 << depth) == ((jhw_op_skip >> 4) & 0xFF)) draw = 0;   /* measurements: skip one depth */
	if (draw && pitch == 0 && depth <= 3 && !scaled && data + 8u <= 0x200000u && !(jhw_op_skip & 0x4000)) {
		/* PITCH 0: every phrase of the line is the same one; all 0 and colour 0 not drawn -> nothing on this line
		 * (the full-screen 1-bit layer of the game, ~2 ms a picture on the 68060 before) */
		const u8 *q = jag_ram + data;
		u32 b0 = depth == 3 ? 0 : (((u32)index << 1) & ~((1u << (1 << depth)) - 1) & 0xFF);
		if (!(q[0] | q[1] | q[2] | q[3] | q[4] | q[5] | q[6] | q[7]) && (trans || (rmw && clut16[b0] == 0))) draw = 0;
	}
	if (draw && !scaled && depth <= 5 && !(jhw_op_skip & 0x10000)) {
		/* nothing of it in the visible part of the line (menus: 1-bit objects at x 320, 280 lines): not drawn, and the
		 * line's base is not made whole for it */
		int wpx = iwidth * (64 >> depth) - (depth < 5 ? firstpix >> depth : 0), lo0 = reflect ? xpos - wpx + 1 : xpos;
		if (wpx <= 0 || lo0 >= op_x1 || lo0 + wpx <= op_x0) draw = 0;
	}
	if (draw && depth <= 5) {
		static u16 src[LBW * 2];
		int ns = 0, lazy;
		bpp = 1 << depth; ppp = 64 / bpp;
		skip = depth < 5 ? firstpix >> depth : 0;
		(void)ppp;
		if (ln_state[cur_ln] == 0 && !scaled && !reflect && bpp == 16 && !trans && !rmw && pitch == 1 && skip == 0 && !(xpos & 7) &&
		    !(iwidth & 1) && xpos + iwidth * 4 <= LBW && data + (u32)iwidth * 8u <= 0x200000u && xpos < op_x1 && xpos + iwidth * 4 > op_x0) {
			int bx1 = xpos + iwidth * 4, v0 = op_x0 >> 3, v1 = (op_x1 + 7) >> 3, i0 = xpos >> 3, i1 = bx1 >> 3;   /* the base of the line */
			ln_state[cur_ln] = 2;
			ln_base[cur_ln] = jag_ram + data - 2u * (u32)xpos;
			ln_rgb = scr_rgb(data);
			if (i0 < v0) i0 = v0;
			if (i1 > v1) i1 = v1;
			if (i0 > v0) { memset(ln_dirty[cur_ln] + v0, 1, (size_t)(i0 - v0)); ln_fill(v0 * 8, i0 * 8); }   /* outside the base */
			memset(ln_dirty[cur_ln] + i0, 0, (size_t)(i1 - i0));
			if (i1 < v1) { memset(ln_dirty[cur_ln] + i1, 1, (size_t)(v1 - i1)); ln_fill(i1 * 8, v1 * 8); }
			goto drawn;
		}
		lazy = !scaled && !reflect && xpos >= 0 && xpos + iwidth * (64 / bpp) - skip <= LBW && skip == 0
		       && (bpp == 8 || bpp == 1 || (bpp == 16 && trans && !rmw && pitch == 1 && !(jhw_op_skip & 0x20000)));
		if (scaled && bpp == 16 && !rmw && !reflect && pitch == 1 && data + (u32)iwidth * 8u <= 0x200000u && !scr_rgb(data)
		    && !(jhw_op_skip & 0x80000)) {
			/* scaled 16-bit (the intro's big words): source pixel skip + o * 32 / hscale for output pixel o, kept as a
			 * running remainder instead of a division per pixel; straight from RAM; only blocks it draws on are made */
			const u8 *sp = jag_ram + data;
			int hs = hscale ? hscale : 1, n = iwidth * 4 - skip, total = n * hs / 32, o0 = 0, o1 = total;
			int lz = ln_state[cur_ln] == 2;
			u8 *dirty = ln_dirty[cur_ln];
			if (ln_state[cur_ln] == 0) ln_all();
			if (xpos + o0 < op_x0) o0 = op_x0 - xpos;     /* only the visible part: no test per pixel */
			if (xpos + o1 > op_x1) o1 = op_x1 - xpos;
			if (o0 < o1 && !(jhw_op_skip & 0x100000) && !jhw_op_intro) {
				/* source pixel after o outputs: skip + o * 32 / hs, remainder o * 32 % hs; whole step q, part r */
				int idx = skip + o0 * 32 / hs, acc = o0 * 32 % hs, q = 32 / hs, r = 32 % hs, o, x = xpos + o0;
				u16 *d = lb + x;
				if (lz && !trans) {                     /* opaque: blocks it covers whole need no base */
					int b0 = x >> 3, b1 = (xpos + o1 - 1) >> 3;
					if ((x & 7) && !dirty[b0]) blk_copy(b0);
					if (((xpos + o1) & 7) && !dirty[b1]) blk_copy(b1);
					memset(dirty + b0, 1, (size_t)(b1 - b0 + 1));
					lz = 0;
				}
#if defined(__mc68000__)
				{
					const u16 *s16 = (const u16 *)sp;
					if (hs == 32 && !trans) memcpy(d, s16 + idx, (size_t)(o1 - o0) * 2);
					else if (!trans)
						for (o = o1 - o0; o > 0; o--) { *d++ = s16[idx]; idx += q; acc += r; if (acc >= hs) { acc -= hs; idx++; } }
					else
						for (o = o0; o < o1; o++, x++) {
							u32 c = s16[idx];
							if (c) { if (lz && !dirty[x >> 3]) blk_copy(x >> 3); lb[x] = (u16)c; }
							idx += q; acc += r; if (acc >= hs) { acc -= hs; idx++; }
						}
				}
#else
				(void)d;
				for (o = o0; o < o1; o++, x++) {
					u32 c = (u32)sp[2 * idx] << 8 | sp[2 * idx + 1];
					if (c || !trans) { if (lz && !dirty[x >> 3]) blk_copy(x >> 3); lb[x] = (u16)c; }
					idx += q; acc += r; if (acc >= hs) { acc -= hs; idx++; }
				}
#endif
			} else if (o0 < o1) {                           /* the old way (OPSKIP 0x100000), for comparisons */
				int o, idx = skip, acc = 0, x = xpos;
				for (o = 0; o < total; o++, x++) {
					if (x >= op_x0 && x < op_x1) {
						u32 c = (u32)sp[2 * idx] << 8 | sp[2 * idx + 1];
						if (c || !trans) { if (lz && !dirty[x >> 3]) blk_copy(x >> 3); lb[x] = (u16)c; }
					}
					acc += 32;
					while (acc >= hs) { acc -= hs; idx++; }
				}
			}
			goto drawn;
		}
		/* an 8-bit sprite whose left edge is off the screen (the weapon in the hand sways to x -1 while walking: it
		 * went the general way, 12.6 ms a picture instead of 1.7, and made the line whole): clipped on the left */
		if (!scaled && !reflect && xpos < 0 && bpp == 8 && trans && !rmw && pitch == 1 && skip == 0
		    && data + (u32)iwidth * 8u <= 0x200000u && xpos + iwidth * 8 <= LBW && !(jhw_op_skip & 0x8000)) {
			const u8 *sp = jag_ram + data;
			int n = iwidth * 8, lz, i0 = op_x0 - xpos, i1 = op_x1 - xpos;
			u8 *dirty = ln_dirty[cur_ln];
			if (ln_state[cur_ln] == 0) ln_all();
			lz = ln_state[cur_ln] == 2;
			if (i0 < 0) i0 = 0;
			if (i1 > n) i1 = n;
			for (i = i0; i < i1; i++) {
				u32 p = sp[i];
				if (p) { int px = xpos + i; if (lz && !dirty[px >> 3]) blk_copy(px >> 3); lb[px] = clut16[p]; }
			}
			goto drawn;
		}
		if (ln_state[cur_ln] != 2 || !lazy) ln_all();
		if (!scaled && !reflect && xpos >= 0 && xpos + iwidth * (64 / bpp) - skip <= LBW && bpp <= 16) {
			/* fast path: one pass from RAM into the line buffer */
			u16 *dp = lb + xpos - skip;                     /* dp[t] = pixel t of the line; t < skip not drawn */
			int t = 0;
			if (bpp == 16 && !trans && !rmw && pitch == 1 && data + (u32)iwidth * 8u <= 0x200000u) {
				if (scr_rgb(data)) {                        /* a maze screen in RGB565: back to CRY */
					const u8 *sp = jag_ram + data + (u32)skip * 2u;
					int n = iwidth * 4 - skip;
					if (inv_for != cv_lut) inv_build();
					for (i = 0; i < n; i++) lb[xpos + i] = inv[sp[2 * i] << 8 | sp[2 * i + 1]];
				} else {
#if defined(__mc68000__)
				memcpy(lb + xpos, jag_ram + data + (u32)skip * 2u, (size_t)(iwidth * 4 - skip) * 2);   /* big endian: words as they are */
#else
				const u8 *sp = jag_ram + data + (u32)skip * 2u;
				int n = iwidth * 4 - skip;
				for (i = 0; i < n; i++) lb[xpos + i] = (u16)(sp[2 * i] << 8 | sp[2 * i + 1]);
#endif
				}
			} else if (bpp == 16 && trans && !rmw && pitch == 1 && skip == 0 && data + (u32)iwidth * 8u <= 0x200000u
			           && !scr_rgb(data) && !(jhw_op_skip & 0x20000)) {
				/* 16-bit pictures drawn where not 0 (menus, intro): long words straight from RAM, 0 skipped */
				const u8 *sp = jag_ram + data;
				int n = iwidth * 8, x = (int)(dp - lb), lz = ln_state[cur_ln] == 2;
				u8 *dirty = ln_dirty[cur_ln];
				for (i = 0; i < n; i += 4) {
#if defined(__mc68000__)
					u32 v = *(const u32 *)(sp + i);
#else
					u32 v = (u32)sp[i] << 24 | (u32)sp[i + 1] << 16 | (u32)sp[i + 2] << 8 | sp[i + 3];
#endif
					int px;
					if (!v) continue;
					px = x + (i >> 1);
					if (lz) {
						int b = px >> 3, b2 = (px + 1) >> 3;
						if (px >= op_x0 && px < op_x1 && !dirty[b]) blk_copy(b);
						if (b2 != b && px + 1 < op_x1 && px + 1 >= op_x0 && !dirty[b2]) blk_copy(b2);
					}
					if (v >> 16) lb[px] = (u16)(v >> 16);
					if (v & 0xFFFF) lb[px + 1] = (u16)v;
				}
			} else if (bpp == 16) {
				for (i = 0; i < iwidth; i++) {
					u32 pa = data + (u32)i * 8u * (u32)pitch, w0 = mrd32(pa), w1 = mrd32(pa + 4);
					u16 px[4];
					int j;
					px[0] = (u16)(w0 >> 16); px[1] = (u16)w0; px[2] = (u16)(w1 >> 16); px[3] = (u16)w1;
					for (j = 0; j < 4; j++, t++) {
						u32 c = px[j], o;
						int cc, rr, yy;
						if (t < skip || (trans && c == 0)) continue;
						if (!rmw) { dp[t] = (u16)c; continue; }
						if (c == 0) continue;
						o = dp[t];
						cc = (int)(o >> 12) + ((s16)c >> 12); rr = (int)((o >> 8) & 15) + ((s16)(u16)(c << 4) >> 12); yy = (int)(o & 0xFF) + (s8)(c & 0xFF);
						cc = cc < 0 ? 0 : cc > 15 ? 15 : cc; rr = rr < 0 ? 0 : rr > 15 ? 15 : rr; yy = yy < 0 ? 0 : yy > 255 ? 255 : yy;
						dp[t] = (u16)(cc << 12 | rr << 8 | yy);
					}
				}
			} else if (bpp == 8 && skip == 0 && trans && rmw && pitch == 1 && data + (u32)iwidth * 8u <= 0x200000u) {
				/* the in-game HUD: 8-bit, transparent, added to the picture; 83% of its long words are 0 */
				int n = iwidth * 2, lz = ln_state[cur_ln] == 2, x = (int)(dp - lb);
				u8 *dirty = ln_dirty[cur_ln];
				const u8 *hsrc = jag_ram + data;
#if defined(__mc68000__)
				const u32 *sp, *se;
#endif
				if (jhw_hud_mini && iwidth == 40 && (int)((lo >> 14) & 0x3FF) == 200 && data - st[k].base < 320u * 200u) {
					if (!hud_mini_done) hud_mini_done = hud_mini_build(st[k].base) ? 1 : 2;
					if (hud_mini_done == 1) { hsrc = hud_mini + (data - st[k].base); if (!hud_row[(data - st[k].base) / 320u]) n = 0; }
				}
#if defined(__mc68000__)
				sp = (const u32 *)hsrc; se = sp + n;
#endif
				for (i = 0; i < n; i++, x += 4) {
					u32 v, p;
					u16 *d;
#if defined(__mc68000__)
					while (sp < se && !*sp) sp++;          /* 83% of the long words are 0 */
					if (sp == se) break;
					i = (int)(sp - (const u32 *)hsrc); x = (int)(dp - lb) + 4 * i;
					v = *sp++;
#else
					v = (u32)hsrc[4 * i] << 24 | (u32)hsrc[4 * i + 1] << 16 | (u32)hsrc[4 * i + 2] << 8 | hsrc[4 * i + 3];
					if (!v) continue;
#endif
					d = lb + x;
					if (lz && x >= op_x0 && x < op_x1 && !dirty[x >> 3]) blk_copy(x >> 3);
					if ((p = v >> 24)) ADD8(d[0], p);
					if ((p = (v >> 16) & 0xFF)) ADD8(d[1], p);
					if ((p = (v >> 8) & 0xFF)) ADD8(d[2], p);
					if ((p = v & 0xFF)) ADD8(d[3], p);
				}
			} else if (bpp == 8 && skip == 0 && trans && !rmw && pitch == 1 && data + (u32)iwidth * 8u <= 0x200000u
			           && !(jhw_op_skip & 0x8000)) {
				/* 8-bit sprites drawn where not 0 (the weapon in the hand): long words straight from RAM, 0 skipped */
				const u8 *sp = jag_ram + data;
				int n = iwidth * 8, x = (int)(dp - lb), lz = ln_state[cur_ln] == 2;
				u8 *dirty = ln_dirty[cur_ln];
				for (i = 0; i < n; i += 4) {
#if defined(__mc68000__)
					u32 v = *(const u32 *)(sp + i), p;
#else
					u32 v = (u32)sp[i] << 24 | (u32)sp[i + 1] << 16 | (u32)sp[i + 2] << 8 | sp[i + 3], p;
#endif
					u16 *d;
					int px;
					if (!v) continue;
					px = x + i;
					if (lz) {
						int b = px >> 3, b2 = (px + 3) >> 3;
						if (px >= op_x0 && px < op_x1 && !dirty[b]) blk_copy(b);
						if (b2 != b && px + 3 < op_x1 && px + 3 >= op_x0 && !dirty[b2]) blk_copy(b2);
					}
					d = lb + px;
					if ((p = v >> 24)) d[0] = clut16[p];
					if ((p = (v >> 16) & 0xFF)) d[1] = clut16[p];
					if ((p = (v >> 8) & 0xFF)) d[2] = clut16[p];
					if ((p = v & 0xFF)) d[3] = clut16[p];
				}
			} else if (skip == 0 && (bpp == 8 || bpp == 1)) {  /* the in-game overlays: 8-bit HUD, 1-bit layer */
				u32 base = bpp == 8 ? 0 : (((u32)index << 1) & ~1u & 0xFF);
				u16 *d = dp;
				for (i = 0; i < iwidth; i++) {
					u32 pa = data + (u32)i * 8u * (u32)pitch;
					int h;
					for (h = 0; h < 2; h++, d += 32 / bpp) {
						u32 v;
						int j;
						if ((int)(d - lb) >= op_x1 || (int)(d - lb) + 32 / bpp <= op_x0) continue;   /* not in the visible part */
						v = mrd32(pa + 4u * (u32)h);
						if (v == 0 && (trans || (rmw && clut16[bpp == 8 ? 0 : base] == 0))) continue;   /* nothing drawn */
						if (ln_state[cur_ln] == 2) ln_ensure((int)(d - lb), 32 / bpp);
						if (bpp == 8) {
							for (j = 0; j < 4; j++) {
								u32 pix = (v >> (24 - 8 * j)) & 0xFF, c;
								if (trans && pix == 0) continue;
								c = clut16[pix];
								if (!rmw) d[j] = (u16)c;
								else if (c) d[j] = cry_add(d[j], c);
							}
						} else {
							u32 c0 = trans ? 0 : clut16[base], c1 = clut16[base | 1];
							if (rmw) {
								/* the tables of the colour looked up once for 32 pixels; a phrase of one colour (the fade
								 * layer of the duct changes: the whole screen, every line, 25 ms a picture on the 68060
								 * pixel by pixel) in a straight loop */
								u32 m, cc = v == 0 ? c0 : v == 0xFFFFFFFFu ? c1 : 0;
								if (cc) {
									u32 pp = v ? base | 1 : base;
									const u8 *cr, *yt;
									if (!add_ok[pp]) add_prep(pp);
									cr = add_cr[pp]; yt = sat_y + add_y[pp];
									for (j = 0; j < 32; j++) { u32 o = d[j]; d[j] = (u16)(cr[o >> 8] << 8 | yt[o & 0xFF]); }
								} else if (v != 0 && v != 0xFFFFFFFFu) {
									if (c0) for (j = 0, m = ~v; m; j++, m <<= 1) if (m & 0x80000000u) ADD8(d[j], base);
									if (c1) for (j = 0, m = v; m; j++, m <<= 1) if (m & 0x80000000u) ADD8(d[j], base | 1);
								}
							} else for (j = 0; j < 32; j++) {
								if ((v >> (31 - j)) & 1) d[j] = (u16)c1;
								else if (!trans) d[j] = (u16)c0;
							}
						}
					}
				}
			} else {
				u32 base = bpp == 8 ? 0 : (((u32)index << 1) & ~((1u << bpp) - 1) & 0xFF), mask = (1u << bpp) - 1;
				for (i = 0; i < iwidth; i++) {
					u32 pa = data + (u32)i * 8u * (u32)pitch;
					int h;
					for (h = 0; h < 2; h++) {
						u32 v = mrd32(pa + 4u * (u32)h);
						int j;
						if (v == 0 && trans) { t += 32 / bpp; continue; }      /* 32 bits of transparent pixels */
						for (j = 32 - bpp; j >= 0; j -= bpp, t++) {
							u32 pix = (v >> j) & mask, c, o;
							int cc, rr, yy;
							if (t < skip || (trans && pix == 0)) continue;
							c = clut16[base | pix];
							if (!rmw) { dp[t] = (u16)c; continue; }
							if (c == 0) continue;               /* adding 0 changes nothing */
							o = dp[t];
							cc = (int)(o >> 12) + ((s16)c >> 12); rr = (int)((o >> 8) & 15) + ((s16)(u16)(c << 4) >> 12); yy = (int)(o & 0xFF) + (s8)(c & 0xFF);
							cc = cc < 0 ? 0 : cc > 15 ? 15 : cc; rr = rr < 0 ? 0 : rr > 15 ? 15 : rr; yy = yy < 0 ? 0 : yy > 255 ? 255 : yy;
							dp[t] = (u16)(cc << 12 | rr << 8 | yy);
						}
					}
				}
			}
		} else {
		if (bpp == 16) {
			for (i = 0; i < iwidth && ns < LBW * 2 - 64; i++) {
				u32 pa = data + (u32)i * 8u * (u32)pitch;
				u32 w0 = mrd32(pa), w1 = mrd32(pa + 4);
				src[ns++] = (u16)(w0 >> 16); src[ns++] = (u16)w0; src[ns++] = (u16)(w1 >> 16); src[ns++] = (u16)w1;
			}
		} else if (bpp == 32) {
			for (i = 0; i < iwidth && ns < LBW * 2 - 64; i++) {
				u32 pa = data + (u32)i * 8u * (u32)pitch;
				src[ns++] = (u16)(mrd32(pa) >> 16); src[ns++] = (u16)(mrd32(pa + 4) >> 16);
			}
		} else {                                            /* 1..8 bpp through the CLUT (copied once per picture) */
			u32 base = bpp == 8 ? 0 : (((u32)index << 1) & ~((1u << bpp) - 1) & 0xFF), mask = (1u << bpp) - 1;
			for (i = 0; i < iwidth && ns < LBW * 2 - 64; i++) {
				u32 pa = data + (u32)i * 8u * (u32)pitch;
				u32 w[2];
				int j, h;
				w[0] = mrd32(pa); w[1] = mrd32(pa + 4);
				for (h = 0; h < 2; h++) {
					u32 v = w[h];
					for (j = 32 - bpp; j >= 0; j -= bpp) {
						u32 pix = (v >> j) & mask;
						src[ns++] = (trans && pix == 0) ? 0 : clut16[base | pix];
					}
				}
			}
		}
		step = reflect ? -1 : 1;
		if (!scaled) {
			int x = xpos, n = ns - skip;
			if (step == 1 && xpos >= 0 && xpos + n <= LBW) {    /* inside the line buffer: straight loops */
				const u16 *sp = src + skip;
				u16 *dp = lb + xpos;
				if (!trans && !rmw) memcpy(dp, sp, (size_t)n * 2);
				else if (!rmw) { for (i = 0; i < n; i++) if (sp[i]) dp[i] = sp[i]; }
				else for (i = 0; i < n; i++) {
					u32 c = sp[i], o;
					int cc, rr, yy;
					if (trans && c == 0) continue;
					o = dp[i];
					cc = (int)(o >> 12) + ((s16)c >> 12); rr = (int)((o >> 8) & 15) + ((s16)(u16)(c << 4) >> 12); yy = (int)(o & 0xFF) + (s8)(c & 0xFF);
					cc = cc < 0 ? 0 : cc > 15 ? 15 : cc;
					rr = rr < 0 ? 0 : rr > 15 ? 15 : rr;
					yy = yy < 0 ? 0 : yy > 255 ? 255 : yy;
					dp[i] = (u16)(cc << 12 | rr << 8 | yy);
				}
			} else for (i = skip; i < ns; i++, x += step) put_pix(x, src[i], trans, rmw);
		} else {
			if (hscale == 0) hscale = 1;                    /* as jagpc (checked against BigPEmu) */
			int o, total = (ns - skip) * hscale / 32, x = xpos;
			for (o = 0; o < total; o++, x += step) put_pix(x, src[skip + o * 32 / hscale], trans, rmw);
		}
		}
	}
drawn:
	if (!scaled) { st[k].data += (u32)dwidth * 8; st[k].height--; }
	else {
		if (vscale == 0) vscale = 0xFF;
		while (st[k].rem < 0x20) { st[k].rem += vscale; if (st[k].height) st[k].height--; st[k].data += (u32)dwidth * 8; }
		st[k].rem -= 0x20;
	}
}

static void op_line(int vc, int draw)
{
	u32 a = (((u32)rdw(tom + 0x22) << 16) | rdw(tom + 0x20)) & 0xFFFFF8;
	int guard = 0;
	while (guard++ < 2000) {
		u32 hi = mrd32(a), lo = mrd32(a + 4);
		int type = (int)(lo & 7);
		u32 link = ((lo >> 24) | ((hi & 0x7FF) << 8)) << 3;
		if (type == 0 || type == 1) {
			if (jhw_op_clock) {                         /* measurements: time per object */
				u32 t0 = jhw_op_clock();
				int i;
				op_bitmap(a, lo, hi, type, vc, draw);
				t0 = jhw_op_clock() - t0;
				u32 key = a;
				if (jhw_op_prof_kind) {                 /* by kind: scaled, refl/rmw/trans, depth, iwidth */
					u32 p1hi = mrd32(a + 8), p1lo = mrd32(a + 12);
					key = (u32)type << 31 | (p1hi & 0xE000u) << 12 | ((p1lo >> 12) & 7) << 16 | ((p1lo >> 28) | ((p1hi & 0x3F) << 4));
				}
				for (i = 0; i < 32 && jhw_op_prof[i].calls && jhw_op_prof[i].addr != key; i++) ;
				if (i < 32) { jhw_op_prof[i].addr = key; jhw_op_prof[i].ticks += t0; jhw_op_prof[i].calls++; }
			} else op_bitmap(a, lo, hi, type, vc, draw);
			a = link;
		}
		else if (type == 2) a += 8;
		else if (type == 3) {
			int ypos = (int)((lo >> 3) & 0x7FF), cc = (int)((lo >> 14) & 7), take = 0;
			if (cc == 0) take = ypos == vc || ypos == 0x7FF;
			else if (cc == 1) take = ypos > vc;
			else if (cc == 2) take = ypos < vc;
			a = take ? link : a + 8;
		} else break;
	}
}

int jhw_op_frame(u16 *out, int pitch_words, int w, int h, int x0, int vc0)
{
	u16 vm = jhw_vmode();
	int mode = ((vm >> 1) & 3) == 3 ? 1 : (vm & 0x100) ? 2 : 0;
	int line, last = vc0 / 2 + h;
	u16 bg;
	if (!(vm & 1)) return 0;
	if (mode != lut_mode && !op_collect) lut_build(mode);     /* op_collect: only the list is walked, no colours */
	bg = (vm & 0x80) ? rdw(tom + 0x58) : 0;
	nst = 0;
	hud_mini_done = 0;
	if (!op_collect) op_pic++;
	{ int i; for (i = 0; i < 256; i++) clut16[i] = rdw(clut + i * 2); }
	memset(add_ok, 0, sizeof add_ok);
	sat_init();
	/* 1: compose all lines in CRY (only the visible part of each line is filled with the background; pixels outside it
	 *    are never shown); 2: convert to RGB565.  Two passes keep the 128 KB colour table out of the cache while the
	 *    objects are drawn. */
	op_bg = bg; op_x0 = x0; op_x1 = x0 + w;
	cv_lut = lut; cv_sh = 0;
	if (jhw_lut_small && lut_mode == 0) { cv_lut = lut2; cv_sh = 2; }
	jag_rgb_lut = lut_mode == 0 ? cv_lut : NULL; jag_rgb_sh = cv_sh;   /* RGB=ON: the maze writes through this table */
	if (jag_rgb && jag_rgb_lut && inv_for != cv_lut && !op_collect) inv_build();
	for (line = 0; line < last; line++) {
		int vc = line * 2, draw = vc >= vc0;
		ln_state[0] = 0; ln_rgb = 0;
		if (draw && (x0 & 7) && !op_collect) ln_all();   /* blocks must start at x0: no base */
		if (!(jhw_op_skip & 1)) op_line(vc, draw);
		if (draw && !(jhw_op_skip & 2) && !op_collect) {
			u16 *o = out + (line - vc0 / 2) * pitch_words - x0;
			const u16 *s = lb;
			int x, st = ln_state[0];
			const u16 *L = cv_lut; const int sh = cv_sh;
			if (st == 0) { u16 c = L[bg >> sh]; for (x = x0; x < x0 + w; x++) o[x] = c; }
#if defined(__mc68000__) && defined(AVP_OP_ASM)
			else if (st == 1 && lut_mode == 1 && !ln_rgb && !(jhw_op_skip & 0x40000) && !jhw_op_intro
			         && !(((u32)(o + x0) | (u32)w) & 15) && !(x0 & 7)) {   /* RGB16, whole line in lb: no table either */
				static u16 tmp1[16];
				static u8 ones[NBLK];
				if (!ones[0]) memset(ones, 1, sizeof ones);
				op_conv_rgb16(o + x0, lb + x0, lb + x0, ones, w >> 3, (u16 *)(((u32)tmp1 + 15) & ~15u));
			}
#endif
			else if (st == 1) for (x = x0; x < x0 + w; x++) o[x] = L[s[x] >> sh];
#if defined(__mc68000__) && defined(AVP_OP_ASM)
			else if (!(((u32)(o + x0) | (u32)w) & 15) && !(x0 & 7)) {   /* whole blocks, 16-aligned output: MOVE16 */
				static u16 tmp[16];
				u16 *t = (u16 *)(((u32)tmp + 15) & ~15u);
				if (lut_mode == 1 && !ln_rgb && !(jhw_op_skip & 0x40000))   /* RGB16 screens (intro, menus): no table */
					op_conv_rgb16(o + x0, lb + x0, (const u16 *)ln_base[0] + x0, ln_dirty[0] + (x0 >> 3), w >> 3, t);
				else
				op_conv_line(o + x0, lb + x0, (const u16 *)ln_base[0] + x0, ln_dirty[0] + (x0 >> 3), L, w >> 3, t, sh, ln_rgb);
			}
#endif
			else {
				const u8 *dirty = ln_dirty[0];
				const u8 *bs = ln_base[0];
				int b;
				for (b = x0 >> 3; b < (x0 + w) >> 3; b++) {
					x = b * 8;
					if (dirty[b]) {
						o[x] = L[s[x] >> sh]; o[x + 1] = L[s[x + 1] >> sh]; o[x + 2] = L[s[x + 2] >> sh]; o[x + 3] = L[s[x + 3] >> sh];
						o[x + 4] = L[s[x + 4] >> sh]; o[x + 5] = L[s[x + 5] >> sh]; o[x + 6] = L[s[x + 6] >> sh]; o[x + 7] = L[s[x + 7] >> sh];
					} else if (ln_rgb) {                  /* RGB=ON: the base is RGB565 already */
#if defined(__mc68000__)
						const u32 *q = (const u32 *)((const u16 *)bs + x);
						u32 *d = (u32 *)(o + x);
						d[0] = q[0]; d[1] = q[1]; d[2] = q[2]; d[3] = q[3];
#else
						const u8 *q = bs + 2 * x;
						int i;
						for (i = 0; i < 8; i++) o[x + i] = (u16)(q[2 * i] << 8 | q[2 * i + 1]);
#endif
					} else {
#if defined(__mc68000__)
						const u16 *q = (const u16 *)bs + x;
						o[x] = L[q[0] >> sh]; o[x + 1] = L[q[1] >> sh]; o[x + 2] = L[q[2] >> sh]; o[x + 3] = L[q[3] >> sh];
						o[x + 4] = L[q[4] >> sh]; o[x + 5] = L[q[5] >> sh]; o[x + 6] = L[q[6] >> sh]; o[x + 7] = L[q[7] >> sh];
#else
						const u8 *q = bs + 2 * x;
						int i;
						for (i = 0; i < 8; i++) o[x + i] = L[(q[2 * i] << 8 | q[2 * i + 1]) >> sh];
#endif
					}
				}
				for (x = (x0 + w) & ~7; x < x0 + w; x++)
					o[x] = dirty[x >> 3] ? L[s[x] >> sh] : ln_rgb ? (u16)(bs[2 * x] << 8 | bs[2 * x + 1]) : L[(u16)(bs[2 * x] << 8 | bs[2 * x + 1]) >> sh];
			}
		}
	}
	return 1;
}

/* The Jaguar memory the picture jhw_op_frame(.., w, h, x0, vc0) would read, as sorted, merged ranges [a, b) of
 * 16-byte multiples (rng: pairs, at most max), RAM below $200000 only (the ROM does not change).  Same walk as the
 * picture, without drawing (~1/20 of its time).  Returns the number of ranges, -1 if they do not fit. */
/* A cheap signature of what decides the picture apart from the pixels: the list pointer, VMODE, border colour,
 * 1 KB of the object list from the pointer and the CLUT (16.12.2026: a level being loaded shows the same picture for
 * 10 s; composing it again 24 times a second took 15% of the loading) */
u32 jhw_op_sig(void)
{
	u32 olp = (((u32)rdw(tom + 0x22) << 16) | rdw(tom + 0x20)) & 0xFFFFF8, h = olp ^ (u32)rdw(tom + 0x28) << 7 ^ (u32)rdw(tom + 0x2A) << 13;
	const u32 *p;
	int i;
	if (olp + 1024 <= 0x200000u)
		for (p = (const u32 *)(jag_ram + olp), i = 0; i < 256; i++) h = (h << 5 | h >> 27) ^ p[i];
	for (p = (const u32 *)clut, i = 0; i < 128; i++) h = (h << 5 | h >> 27) ^ p[i];
	return h;
}
