/* jagpc - reference Jaguar machine for AvP on PC: the whole cartridge program on an emulated 68000 (Musashi),
 * blitter and GPU from port/src (jag_gpu.c, JRISC interpreter jag_gpuint.c), Object Processor per line,
 * pad matrix, 93C46 EEPROM, VBlank interrupt.  No DSP (sound) yet: DSP RAM is plain memory.
 *
 * Usage: jagpc [-rom FILE] [-frames N] [-shots DIR] [-at F1,F2,...] [-script "F:+key,F:-key,..."] [-log]
 * Keys for -script: up down left right a b c pause option 0..9 star hash
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "m68k.h"
#include "../src/jag_gpu.h"
#include "../src/cry_tab.h"

#define RAM_SIZE 0x200000
#define ROM_SIZE 0x400000
#include "../src/gpu_blob.h"
#include "../src/jpeg_cache.h"
static u8 ram[RAM_SIZE];
static u8 rom[ROM_SIZE];
static u8 tom[0x400];                 /* $F00000-$F003FF video regs */
static u8 clut[0x200];                /* $F00400 */
static u8 jerry_dsp_ram[0x2000];      /* $F1B000-$F1CFFF */
static u32 dsp_regs[0x40];            /* $F1A100.. */
static u32 gpu_pc_reg;
static u16 int1_enable, int1_pending;
static int log_on;
static long frame;
#define OUTH_HW 300
#include "../src/jag_hw.h"
#include "../src/maze_fast.h"
static long hwop_from = -1; static u16 hwop_buf[OUTH_HW * 400];
static long gpu_per_line = 1700, dump_frame = -1, ramdump_frame = -1;
static const char *ramdump_name;
static long opdump_n; static long opdump_frames[16]; static const char *opdump_prefix;   /* -opdump f1,f2,.. prefix: RAM + TOM + CLUT for port/test/op_test */

static void die(const char *m, u32 a)
{
	fprintf(stderr, "jagpc: %s %08X at PC %06X frame %ld\n", m, a, m68k_get_reg(NULL, M68K_REG_PPC), frame);
	exit(2);
}

/* ---- pad ------------------------------------------------------------------------------------- */
enum { K_UP, K_DOWN, K_LEFT, K_RIGHT, K_A, K_B, K_C, K_PAUSE, K_OPTION, K_0, K_1, K_2, K_3, K_4, K_5, K_6, K_7, K_8, K_9, K_STAR, K_HASH, K_N };
static int keys[K_N];
static u16 joy_select = 0xFFFF;

/* matrix (KEYS bits in readpad): row0 Up Down Left Right / B0 Pause B1 A; row1 * 7 4 1 / B1 B;
 * row2 0 8 5 2 / B1 C; row3 # 9 6 3 / B1 Option. Active low. */
static u16 joy_read_stick(void)
{
	u16 v = 0xFFFF;
	static const int m[4][4] = { { K_UP, K_DOWN, K_LEFT, K_RIGHT }, { K_STAR, K_7, K_4, K_1 }, { K_0, K_8, K_5, K_2 }, { K_HASH, K_9, K_6, K_3 } };
	int r, j;
	for (r = 0; r < 4; r++)
		if (!(joy_select & (1 << r)))
			for (j = 0; j < 4; j++) if (keys[m[r][j]]) v &= (u16)~(0x100 << j);
	return v;
}
static u16 joy_read_buts(void)
{
	u16 v = 0xFFEF;                   /* bit 4 = 0: PAL */
	if (!(joy_select & 1)) { if (keys[K_PAUSE]) v &= ~1; if (keys[K_A]) v &= ~2; }
	if (!(joy_select & 2) && keys[K_B]) v &= ~2;
	if (!(joy_select & 4) && keys[K_C]) v &= ~2;
	if (!(joy_select & 8) && keys[K_OPTION]) v &= ~2;
	return v;
}

/* ---- EEPROM 93C46 (64 words) ------------------------------------------------------------------- */
static u16 ee[64];
static int ee_bits, ee_cmd, ee_out_bits, ee_do = 1, ee_wen, ee_wcount, ee_waddr;
static u32 ee_out;
static const char *ee_file = "jagpc_eeprom.bin";
static const char *jc_file; static int jc_new_file;

static void ee_save(void)
{
	FILE *f = fopen(ee_file, "wb");
	int i;
	if (!f) return;
	for (i = 0; i < 64; i++) { fputc(ee[i] >> 8, f); fputc(ee[i] & 255, f); }
	fclose(f);
}
static void ee_cs(void)                      /* any access to GPIO_1: chip select pulse = new command */
{
	if (ee_wcount == 16) {                    /* write completed */
		if (ee_wen) { ee[ee_waddr] = (u16)ee_out; ee_save(); }
	}
	ee_bits = 0; ee_cmd = 0; ee_out_bits = 0; ee_wcount = -1; ee_do = 1;
}
static void ee_clock_in(int bit)
{
	if (ee_wcount >= 0) {                     /* data of a WRITE */
		if (ee_wcount < 16) { ee_out = (ee_out << 1) | (u32)bit; ee_wcount++; }
		return;
	}
	if (ee_bits == 0 && !bit) return;         /* wait for the start bit */
	ee_cmd = (ee_cmd << 1) | bit;
	if (++ee_bits < 9) return;
	{
		int op = (ee_cmd >> 6) & 3, addr = ee_cmd & 63;
		ee_bits = 0;
		if (op == 2) { ee_out = ee[addr]; ee_out_bits = 16; ee_do = 0; }         /* READ: dummy 0 first */
		else if (op == 1) { ee_waddr = addr; ee_wcount = 0; ee_out = 0; }      /* WRITE */
		else if (op == 0) { if ((addr >> 4) == 3) ee_wen = 1; else if ((addr >> 4) == 0) ee_wen = 0; }
		ee_cmd = 0;
	}
}
static void ee_clock_out(void)
{
	if (ee_out_bits > 0) { ee_do = (int)((ee_out >> 15) & 1); ee_out <<= 1; ee_out_bits--; }
	else ee_do = 1;
}

/* ---- memory for the 68000 ---------------------------------------------------------------------- */
static u32 rd16(u32 a);
unsigned int m68k_read_memory_8(unsigned int a);
void m68k_write_memory_8(unsigned int a, unsigned int v);
static void watch(u32 a, u32 v, int n);
static void wr16(u32 a, u32 v);
static u32 tom_rd16(u32 a)
{
	if (a < 0xF00400) {
		if (a == 0xF00004) return 0;                          /* HC */
		if (a == 0xF00006) return 0;                          /* VC (not used by the game loop) */
		if (a == 0xF000E0) return int1_pending;
		return (u32)(tom[a & 0x3FF] << 8 | tom[(a & 0x3FF) + 1]);
	}
	if (a < 0xF00600) return (u32)(clut[a & 0x1FF] << 8 | clut[(a & 0x1FF) + 1]);
	if (a >= 0xF02100 && a < 0xF02300) { u32 v = (a & ~3u) == 0xF02114 ? (u32)(gpu_interp_running() || gpu_blob_cur) : g_rd32(a & ~3u); return (a & 2) ? (v & 0xFFFF) : (v >> 16); }
	if (a >= 0xF03000 && a < 0xF04000) return g_rd16(a);
	if (a >= 0xF00800 && a < 0xF02000) return 0;             /* line buffers */
	die("read TOM", a); return 0;
}
static void tom_wr16(u32 a, u32 v)
{
	if (a < 0xF00400) {
		if (a == 0xF000E0) { int1_enable = v & 0x1F; int1_pending &= (u16)~(v >> 8); return; }
		if (a == 0xF000E2) return;                            /* INT2: resume */
		tom[a & 0x3FF] = (u8)(v >> 8); tom[(a & 0x3FF) + 1] = (u8)v; return;
	}
	if (a < 0xF00600) { clut[a & 0x1FF] = (u8)(v >> 8); clut[(a & 0x1FF) + 1] = (u8)v; return; }
	if (a >= 0xF03000 && a < 0xF04000) { g_wr16(a, (u16)v); return; }
	if (a >= 0xF00800 && a < 0xF02000) return;
	if (a >= 0xF02100 && a < 0xF02300) {
		u32 l = (a >= 0xF02200) ? g_rd32(a & ~3u) : 0;
		l = (a & 2) ? ((l & 0xFFFF0000u) | (v & 0xFFFF)) : ((l & 0xFFFF) | (v << 16));
		if (a >= 0xF02200 && (a & ~3u) != 0xF02238) { g_wr32(a & ~3u, l); return; }
		die("16-bit write to GPU / blitter control", a);
	}
	die("write TOM", a);
}

static long gpu_go_n;
static void gio_note(u32 a, u32 v, int size, int w)
{
	static u32 seen[64]; static int ns;
	int i;
	if (!getenv("JAGPC_GIO")) return;
	for (i = 0; i < ns; i++) if (seen[i] == (a | (u32)w << 31)) return;
	if (ns < 64) seen[ns++] = a | (u32)w << 31;
	fprintf(stderr, "GPU io %s %06X = %X (%d) go %ld frame %ld\n", w ? "W" : "R", a, v, size, gpu_go_n, frame);
}
static u32 gio_rd32(u32 a) { u32 v = (rd16(a) << 16) | rd16(a + 2); gio_note(a, v, 4, 0); return v; }
static int gio_wr32(u32 a, u32 v)
{
	gio_note(a, v, 4, 1);
	if ((a >= 0xF00000 && a < 0xF00600) || (a >= 0xF10000 && a < 0xF20000)) { wr16(a, v >> 16); wr16(a + 2, v & 0xFFFF); return 1; }
	return 0;
}

static u32 gio_rd(u32 a, int size) { u32 v = size == 1 ? m68k_read_memory_8(a) : rd16(a); gio_note(a, v, size, 0); return v; }
static int gio_wr(u32 a, u32 v, int size)
{
	gio_note(a, v, size, 1);
	if (!((a >= 0xF00000 && a < 0xF00600) || (a >= 0xF10000 && a < 0xF20000))) return 0;
	if (size == 1) m68k_write_memory_8(a, v); else wr16(a, v);
	return 1;
}

static long gpu_lines;            /* lines the current GPU program has been running */
static u32 gpu_caller; static long gpu_go_icount, gpu_go_frame;
static int gpu_stats;
static const char *blob_fb_name;   /* program that fell back to the interpreter: log its jump targets */
static void blob_jump_log(u32 t) { if (blob_fb_name && t >= 0xF03000 && t < 0xF04000) fprintf(stderr, "[blob] %s: not translated at %06X (interpreter jump)\n", blob_fb_name, t); }
static int use_blob;            /* -blob: translated programs (gpu_blobs.c); -blobcheck: compare each with the interpreter */
static long gpu_blob_runs, gpu_blob_fallback, gpu_blob_checked, gpu_blob_diff;
static u8 blob_ra[RAM_SIZE], blob_rb[RAM_SIZE];
static int blob_run_sync(int interp, const GpuBlob *b, u32 pc)
{
	long n = 0;
	int r;
	if (!interp) {
		r = gpu_blob_go(b, pc);
		while (r == 0 && n++ < 1000) r = gpu_blob_continue();
		if (r > 0) return 0;
		if (r == 0) { gpu_blob_cur = NULL; return 1; }
		pc = gpu_blob_pc;
	}
	gpu_interp_start(pc);
	while ((r = gpu_interp_slice(100000000)) == 0 && n++ < 1000) ;
	gpu_interp_stop();
	return r < 0 ? 2 : r == 0 ? 3 : 0;
}
static void blob_verify(const GpuBlob *b, u32 pc)
{
	extern u8 gpu_ram[];
	static u8 g0[0x1000], ga[0x1000];
	static u32 bl0[0x40], bla[0x40];
	GpuState s0 = gpu, sa;
	u32 k, d = 0, first = 0;
	int ea, eb;
	memcpy(g0, gpu_ram, 0x1000); memcpy(bl0, gpu_blit_regs, sizeof bl0);
	memcpy(blob_ra, ram, RAM_SIZE); jag_ram = blob_ra;
	ea = blob_run_sync(1, b, pc);
	memcpy(ga, gpu_ram, 0x1000); sa = gpu; memcpy(bla, gpu_blit_regs, sizeof bla);
	memcpy(gpu_ram, g0, 0x1000); gpu = s0; memcpy(gpu_blit_regs, bl0, sizeof bl0);
	memcpy(blob_rb, ram, RAM_SIZE); jag_ram = blob_rb;
	eb = blob_run_sync(0, b, pc);
	for (k = 0; k < RAM_SIZE; k++) if (blob_ra[k] != blob_rb[k]) { if (!d) first = k; d++; }
	for (k = 0; k < 0x1000; k++) if (ga[k] != gpu_ram[k]) d++;
	if (memcmp(sa.r, gpu.r, sizeof sa.r) || memcmp(sa.a, gpu.a, sizeof sa.a)) d++;
	gpu_blob_checked++;
	if (d) gpu_blob_diff++;
	fprintf(stderr, "[blob] %s pc %06X frame %ld: interp %d, C %d (fallback %d), %u bytes differ (first RAM $%06X)\n", b->name, pc, frame, ea, eb,
		eb == 0 && gpu_blob_cur == NULL ? 0 : 1, d, first);
	jag_ram = ram; memcpy(gpu_ram, g0, 0x1000); gpu = s0; memcpy(gpu_blit_regs, bl0, sizeof bl0);
}
/* JAGPC_MEMTRACK=1 (build with -DGPU_MEMTRACK): per maze frame, RAM pages (256 B) the GPU code + blitter read / write,
 * how many of the read pages the 68k changed since the last frame (upload to another renderer) and how many pages
 * written by the GPU the 68k reads afterwards (download besides the picture) */
#ifdef GPU_MEMTRACK
static int mt_on = -1;
static u8 mt_68w[0x2000], mt_gwr[0x2000], mt_back[0x2000], mt_ever_r[0x2000], mt_ever_w[0x2000], mt_ever_rom[0x4000];
static long mt_frames, mt_sum_r, mt_sum_up, mt_sum_w, mt_sum_back, mt_max_up, mt_max_back, mt_sum_upw;
static void mt68(u32 a, int w)
{
	u32 pg;
	if (mt_on <= 0) return;
	a &= 0xFFFFFF;
	if (a >= 0x400000) return;
	pg = (a & 0x1FFFFF) >> 8;
	if (w) { mt_68w[pg] = 1; mt_gwr[pg] = 0; }
	else if (mt_gwr[pg]) mt_back[pg] = 1;
}
static void mt_frame(void)
{
	long r = 0, up = 0, w = 0, back = 0, upw = 0; int k;
	for (k = 0; k < 0x2000; k++) {
		if (gmt_r[k]) { r++; mt_ever_r[k] = 1; if (mt_68w[k]) up++; }
		if (gmt_w[k]) { w++; mt_ever_w[k] = 1; mt_gwr[k] = 1; }
		if (mt_68w[k]) upw++;
		if (mt_back[k]) back++;
	}
	for (k = 0; k < 0x4000; k++) if (gmt_rom[k]) mt_ever_rom[k] = 1;
	if (frame >= mt_on) {
		mt_frames++; mt_sum_r += r; mt_sum_up += up; mt_sum_w += w; mt_sum_back += back; mt_sum_upw += upw;
		if (up > mt_max_up) mt_max_up = up;
		if (back > mt_max_back) mt_max_back = back;
		if (getenv("JAGPC_MEMTRACKV")) fprintf(stderr, "[mt] frame %ld: read %ld KB (68k-changed %ld KB, 68k wrote %ld KB in all), written %ld KB, read back by 68k %ld KB\n",
			frame, r / 4, up / 4, upw / 4, w / 4, back / 4);
	}
	memset(gmt_r, 0, sizeof gmt_r); memset(gmt_w, 0, sizeof gmt_w); memset(mt_68w, 0, sizeof mt_68w); memset(mt_back, 0, sizeof mt_back);
}
static void mt_report(void)
{
	long er = 0, ew = 0, erom = 0; int k;
	for (k = 0; k < 0x2000; k++) { er += mt_ever_r[k]; ew += mt_ever_w[k]; }
	for (k = 0; k < 0x4000; k++) erom += mt_ever_rom[k];
	if (!mt_frames) return;
	fprintf(stderr, "[mt] %ld maze frames from frame %d: per frame read %ld KB, of them changed by the 68k %ld KB (max %ld), 68k wrote %ld KB, "
		"GPU wrote %ld KB, 68k read back %ld KB (max %ld)\n", mt_frames, mt_on, mt_sum_r / mt_frames / 4, mt_sum_up / mt_frames / 4, mt_max_up / 4,
		mt_sum_upw / mt_frames / 4, mt_sum_w / mt_frames / 4, mt_sum_back / mt_frames / 4, mt_max_back / 4);
	fprintf(stderr, "[mt] whole run: GPU read %ld KB of RAM, wrote %ld KB of RAM, read %ld KB of ROM\n", er / 4, ew / 4, erom / 4);
	for (k = 0; k < 0x2000; ) {          /* RAM ranges read by the GPU */
		int e = k;
		if (!mt_ever_r[k]) { k++; continue; }
		while (e < 0x2000 && mt_ever_r[e]) e++;
		fprintf(stderr, "[mt] read RAM %06X-%06X (%d KB)%s\n", k << 8, e << 8, (e - k) / 4, mt_ever_w[k] ? " also written" : "");
		k = e;
	}
}
#else
#define mt68(a, w) ((void)0)
#endif
/* JAGPC_JPEGDIFF: what exp_jpeg's GPU program (jpeg16) takes and changes - RAM before the start, compared when the
 * 68k sees the end mark $12345678 in $F03F54 (16.12.2026: can its output be remembered and copied?) */
static u8 *jd_ram, jd_gpu[0x1000]; static int jd_on = -1, jd_pend; static long jd_n;
static void jd_begin(void)
{
	extern u8 gpu_ram[];
	if (!jd_ram) jd_ram = malloc(RAM_SIZE);
	memcpy(jd_ram, ram, RAM_SIZE); memcpy(jd_gpu, gpu_ram, 0x1000); jd_pend = 1;
}
static void jd_end(void)
{
	extern u8 gpu_ram[];
	u32 k, lo = 0xFFFFFFFF, hi = 0, nch = 0, runs = 0, glo = 0xFFFF, ghi = 0;
	int inrun = 0;
	jd_pend = 0;
	for (k = 0; k < RAM_SIZE; k++) if (ram[k] != jd_ram[k]) { nch++; if (k < lo) lo = k; hi = k + 1; if (!inrun) runs++; inrun = 1; } else inrun = 0;
	for (k = 0; k < 0x1000; k++) if (gpu_ram[k] != jd_gpu[k]) { if (k < glo) glo = k; ghi = k + 1; }
#define G32(o) ((u32)jd_gpu[o] << 24 | (u32)jd_gpu[(o) + 1] << 16 | (u32)jd_gpu[(o) + 2] << 8 | jd_gpu[(o) + 3])
	if (getenv("JAGPC_JPEGDUMP")) {   /* DIR: the picture (dst, wid x hei x 4) and GPU RAM $A00-$F7F of every exp_jpeg */
		char nm[512]; FILE *o; u32 dst = G32(0xF44), len = ((ram[0x2EF5E] << 8) | ram[0x2EF5F]) * ((ram[0x2EF60] << 8) | ram[0x2EF61]) * 4;
		sprintf(nm, "%s/jpeg%03ld.bin", getenv("JAGPC_JPEGDUMP"), jd_n);
		if ((o = fopen(nm, "wb")) && dst + len <= RAM_SIZE) { fwrite(ram + dst, 1, len, o); fwrite(gpu_ram + 0xA00, 1, 0x580, o); }
		if (o) fclose(o);
	}
	fprintf(stderr, "[jpeg] %ld frame %ld: src %06X dst %06X wblk %u bwi %08X typ %u dq %u wid %u hei %u | RAM changed %u bytes in %u runs %06X-%06X | GPU RAM changed %03X-%03X\n",
	        jd_n++, frame, G32(0xF40), G32(0xF44), G32(0xF4C), G32(0xF50), ram[0x2EF65], (ram[0x2EF5C] << 8) | ram[0x2EF5D],
	        (ram[0x2EF5E] << 8) | ram[0x2EF5F], (ram[0x2EF60] << 8) | ram[0x2EF61], nch, runs, lo, hi, glo, ghi);
}
static long dumpgo = -1;
static int use_gpu2c; static long gpu_runs_c;
static const char *dumpgo_name;
static void gpu_go(void)
{
	if (getenv("JAGPC_GOLIST")) fprintf(stderr, "go %ld pc %06X 68k %06X frame %ld\n", gpu_go_n, gpu_pc_reg, m68k_get_reg(NULL, M68K_REG_PPC), frame);
	if (getenv("JAGPC_DUMPALL") && gpu_go_n < 200) {   /* JAGPC_DUMPALL=dir: the same dump at each of the first 200 GPU starts */
		extern u8 gpu_ram[];
		char fn[300]; FILE *o;
		snprintf(fn, sizeof fn, "%s/go%ld.bin", getenv("JAGPC_DUMPALL"), gpu_go_n);
		if ((o = fopen(fn, "wb"))) { fwrite(ram, 1, RAM_SIZE, o); fwrite(gpu_ram, 1, 0x1000, o); fwrite(tom, 1, 0x400, o); fclose(o); }
	}
	if (gpu_go_n++ == dumpgo) {    /* same layout as the Amiga DUMPGO=: RAM, GPU RAM, TOM */
		extern u8 gpu_ram[];
		FILE *o = fopen(dumpgo_name, "wb");
		if (o) { fwrite(ram, 1, RAM_SIZE, o); fwrite(gpu_ram, 1, 0x1000, o); fwrite(tom, 1, 0x400, o); fclose(o); fprintf(stderr, "GPU start %ld dumped (frame %ld)\n", dumpgo, frame); }
	}
	if (getenv("JAGPC_PATCHGO") && gpu_go_n - 1 == atol(getenv("JAGPC_PATCHGO"))) {   /* "N file lo hi": copy RAM lo-hi from a dump */
		long n; char fn[256]; unsigned lo, hi;
		if (sscanf(getenv("JAGPC_PATCHGO"), "%ld %255s %x %x", &n, fn, &lo, &hi) == 4) {
			FILE *o = fopen(fn, "rb");
			if (o) { fseek(o, lo, SEEK_SET); fread(ram + lo, 1, hi - lo, o); fclose(o); fprintf(stderr, "patched %X-%X from %s\n", lo, hi, fn); }
		}
	}
	if (getenv("JAGPC_BASECMP")) {
		extern u8 gpu_ram[];
		int k, d = 0, d16 = 0;
		for (k = 0; k < 0x220; k++) if (gpu_ram[k] != ram[0x18F70 + k]) { d++; if (k < 16) d16++; }
		fprintf(stderr, "frame %ld GO %06X: base differs in %d bytes (%d in first 16), overlay %d (last load %06X, %X B)\n", frame, gpu_pc_reg, d, d16, gpu_overlay, gpu_overlay_last_src, gpu_overlay_last_len);
	}
	if (getenv("JAGPC_STK")) {
		u32 sp = m68k_get_reg(NULL, M68K_REG_SP) & 0x1FFFFF; int k;
		fprintf(stderr, "frame %ld GO %06X sp %06X:", frame, gpu_pc_reg, sp);
		for (k = 0; k < 200 && sp + 4 * k < 0x7548; k++) { u32 a = sp + 4 * k; fprintf(stderr, " %08X", (ram[a] << 24) | (ram[a + 1] << 16) | (ram[a + 2] << 8) | ram[a + 3]); }
		fprintf(stderr, "\n");
	}
	gpu_lines = 0; gpu_caller = m68k_get_reg(NULL, M68K_REG_PPC); gpu_go_icount = gpu_int_icount; gpu_go_frame = frame;
	if (log_on) fprintf(stderr, "frame %ld: GPU start %06X (68k %06X)\n", frame, gpu_pc_reg, m68k_get_reg(NULL, M68K_REG_PPC));
	gpu_blob_cur = NULL; blob_fb_name = NULL; gpu_int_jump_hook = NULL;
	if (use_gpu2c && gpu_maze_code_ready(gpu_pc_reg)) {   /* maze code: translated C, runs to its end at once */
		gpu_runs_c++;
#ifdef GPU_MEMTRACK
		if (mt_on < 0) mt_on = getenv("JAGPC_MEMTRACK") ? atoi(getenv("JAGPC_MEMTRACK")) : 0;
		if (mt_on > 0 && gpu_pc_reg == 0xF03000) mt_frame();
#endif
		jag_rgb_begin();
		if (gpu_pc_reg == 0xF031A2) maze_tex_reset();      /* InitMaze: a level starts */
		gpu_run(gpu_pc_reg);
		jag_rgb_end();
		return;
	}
	if (use_blob) {
		const GpuBlob *b = getenv("JAGPC_BLOBFULL") ? gpu_blob_find() : gpu_blob_find_pc(gpu_pc_reg);
		if (getenv("JAGPC_GOLIST")) fprintf(stderr, "go blob %s\n", b ? b->name : "-");
		if (jd_on < 0) jd_on = getenv("JAGPC_JPEGDIFF") != NULL;
		if (!b && getenv("JAGPC_BLOBMISS")) {
			const GpuBlob *q; u32 off; u8 w, h;
			for (q = gpu_blobs; q->name; q++) if (gpu_blob_first_diff(q, &off, &w, &h)) {
				u32 n = 0, k; const u8 *c = q->code; int i, j;
				for (i = 0; i < q->nrg; i++) { for (j = 0; j < q->rg[i][1]; j++) if (gpu_ram[q->rg[i][0] + j] != c[j]) n++; c += q->rg[i][1]; }
				k = n; fprintf(stderr, "[blobmiss] pc %06X: %s differs in %u bytes, first at $F03%03X: want %02X have %02X\n", gpu_pc_reg, q->name, k, off, w, h);
			}
		}
		if (jd_on && gpu_pc_reg == 0xF03000 && m68k_get_reg(NULL, M68K_REG_PPC) == 0xBEC0) jd_begin();   /* exp_jpeg, any engine */
		if (jc_on && b && gpu_pc_reg == 0xF03000 && (!strcmp(b->name, "jpeg16") || !strcmp(b->name, "jpeg")) && jc_start()) return;   /* a remembered picture */
		if (b && use_blob == 2) blob_verify(b, gpu_pc_reg);
		else if (b) {
			int r;
			gpu_blob_runs++;
			r = gpu_blob_go(b, gpu_pc_reg);
			if (r >= 0) return;
			gpu_blob_fallback++;
			fprintf(stderr, "[blob] %s from %06X: not translated at %06X (frame %ld)\n", b->name, gpu_pc_reg, gpu_blob_pc, frame);
			blob_fb_name = b->name; gpu_int_jump_hook = blob_jump_log;
			gpu_interp_start(gpu_blob_pc);
			return;
		}
	}
	gpu_interp_start(gpu_pc_reg);
}

/* JAGPC_OVERDRAW: how much of the floor / ceiling the walls cover (screen after DrawCeiling vs after DrawWalls) */
static u8 od_snap[320 * 228 * 2];
static long od_frames, od_changed, od_total, od_rows[228];
static int overdraw_hook(u32 pc)
{
	extern int gpu_overlay;
	int ov = gpu_overlay, r = maze_native_hook(pc);
	u32 build = ((u32)ram[0x7FBC] << 24 | (u32)ram[0x7FBD] << 16 | (u32)ram[0x7FBE] << 8 | ram[0x7FBF]) & 0x1FFFFF;
	if (!r || build + sizeof od_snap > RAM_SIZE) return r;
	if (ov == 1) memcpy(od_snap, ram + build, sizeof od_snap);
	else if (ov == 2) {
		u32 i;
		od_frames++;
		for (i = 0; i < 320 * 228; i++) {
			od_total++;
			if (ram[build + 2 * i] != od_snap[2 * i] || ram[build + 2 * i + 1] != od_snap[2 * i + 1]) { od_changed++; od_rows[i / 320]++; }
		}
		if (od_frames % 200 == 0) {
			int y;
			fprintf(stderr, "[overdraw] %ld frames: walls change %ld%% of the picture after DrawCeiling; rows:", od_frames, od_changed * 100 / od_total);
			for (y = 0; y < 228; y += 12) fprintf(stderr, " %ld", od_rows[y] * 100 / (od_frames * 320));
			fprintf(stderr, "\n");
		}
	}
	return r;
}

static void gpu_slice(long n)
{
	long before = gpu_int_icount;
	int r = gpu_interp_slice(n);
	gpu_lines++;
	if (r == 1 && gpu_stats) {
		extern u8 gpu_ram[];
		fprintf(stderr, "GPUT %06X %06X total %ld frames %ld-%ld\n", gpu_pc_reg, gpu_caller, gpu_int_icount - gpu_go_icount, gpu_go_frame, frame);
		fprintf(stderr, "GPU %06X from 68k %06X: %ld lines, instr %ld, frame %ld, first word %02X%02X%02X%02X\n", gpu_pc_reg, gpu_caller, gpu_lines,
			gpu_int_icount - before, frame, gpu_ram[0], gpu_ram[1], gpu_ram[2], gpu_ram[3]);
	}
	if (r < 0) { extern u8 gpu_ram[]; FILE *f = fopen("gpu_fail_ram.bin", "wb"); if (f) { fwrite(gpu_ram, 1, 0x1000, f); fclose(f); } die("GPU program failed", gpu_pc_reg); }
}

static u32 jerry_rd16(u32 a)
{
	if (a == 0xF14000) return joy_read_stick() & (0xFFFE | (u32)ee_do);
	if (a == 0xF14002) return joy_read_buts();
	if (a >= 0xF14800 && a < 0xF14804) { ee_clock_out(); return 0xFFFF; }
	if (a >= 0xF15000 && a < 0xF15004) { ee_cs(); return 0xFFFF; }
	if (a >= 0xF1B000 && a < 0xF1D000) return (u32)(jerry_dsp_ram[a - 0xF1B000] << 8 | jerry_dsp_ram[a - 0xF1B000 + 1]);
	if (a >= 0xF1A100 && a < 0xF1A200) { u32 v = dsp_regs[(a - 0xF1A100) >> 2]; return (a & 2) ? (v & 0xFFFF) : (v >> 16); }
	if (a >= 0xF10000 && a < 0xF10100) return 0;
	die("read JERRY", a); return 0;
}
static void jerry_wr16(u32 a, u32 v)
{
	if (a == 0xF14000) { joy_select = (u16)v; return; }
	if (a == 0xF14002) return;
	if (a >= 0xF14800 && a < 0xF14804) { ee_clock_in((int)(v & 1)); return; }
	if (a >= 0xF15000 && a < 0xF15004) { ee_cs(); return; }
	if (a >= 0xF1B000 && a < 0xF1D000) { jerry_dsp_ram[a - 0xF1B000] = (u8)(v >> 8); jerry_dsp_ram[a - 0xF1B000 + 1] = (u8)v; return; }
	if (a >= 0xF1A100 && a < 0xF1A200) {
		u32 *r = &dsp_regs[(a - 0xF1A100) >> 2];
		*r = (a & 2) ? ((*r & 0xFFFF0000u) | (v & 0xFFFF)) : ((*r & 0xFFFF) | (v << 16));
		return;
	}
	if (a >= 0xF10000 && a < 0xF10100) return;              /* timers, JINTCTRL, DAC */
	die("write JERRY", a);
}

#define HWS 4096
static int hw_stats;
static u32 hws_pc[HWS], hws_addr[HWS]; static unsigned long hws_n[HWS]; static char hws_w[HWS];
static void hw_note(u32 a, int w)
{
	u32 pc;
	int i;
	if (!hw_stats) return;
	a &= 0xFFFFFF;
	if (!(a < 0x4000 || (a >= 0xBFD000 && a < 0xC00000) || a >= 0xF00000)) return;
	pc = m68k_get_reg(NULL, M68K_REG_PPC);
	for (i = 0; i < HWS && hws_n[i]; i++) if (hws_pc[i] == pc && hws_addr[i] == a && hws_w[i] == w) { hws_n[i]++; return; }
	if (i < HWS) { hws_pc[i] = pc; hws_addr[i] = a; hws_w[i] = (char)w; hws_n[i] = 1; }
}
static u32 rd16(u32 a)
{
	a &= 0xFFFFFE;
	if (a < 0x400000) { a &= 0x1FFFFF; return (u32)(ram[a] << 8 | ram[a + 1]); }
	if (a >= 0x800000 && a < 0xC00000) { a -= 0x800000; return (u32)(rom[a] << 8 | rom[a + 1]); }
	if (a >= 0xF00000 && a < 0xF10000) return tom_rd16(a);
	if (a >= 0xF10000 && a < 0xF20000) return jerry_rd16(a);
	if (a >= 0xE00000 && a < 0xE20000) return 0xFFFF;         /* BIOS */
	die("read16", a); return 0;
}
static void wr16(u32 a, u32 v)
{
	a &= 0xFFFFFE;
	if (a < 0x400000) { a &= 0x1FFFFF; ram[a] = (u8)(v >> 8); ram[a + 1] = (u8)v; return; }
	if (a >= 0xF00000 && a < 0xF10000) { tom_wr16(a, v); return; }
	if (a >= 0xF10000 && a < 0xF20000) { jerry_wr16(a, v); return; }
	if (a >= 0x800000 && a < 0xC00000) return;               /* ROM */
	die("write16", a);
}

unsigned int m68k_read_memory_8(unsigned int a)
{
	a &= 0xFFFFFF;
	hw_note(a, 0);
	mt68(a, 0);
	if (a < 0x400000) return ram[a & 0x1FFFFF];
	if (a >= 0x800000 && a < 0xC00000) return rom[a - 0x800000];
	return (a & 1) ? (rd16(a) & 0xFF) : (rd16(a) >> 8);
}
unsigned int m68k_read_memory_16(unsigned int a) { hw_note(a, 0); mt68(a, 0); return rd16(a); }
unsigned int m68k_read_memory_32(unsigned int a)
{
	a &= 0xFFFFFF;
	hw_note(a, 0);
	mt68(a, 0);
	if (a == 0xF02114) return (gpu_interp_running() || gpu_blob_cur) ? 1u : 0u;
	if (a >= 0xF02100 && a < 0xF02300) return g_rd32(a);
	if (a == 0xF03F54 && jd_pend && g_rd32(a) == 0x12345678u) jd_end();
	if (a >= 0xF03000 && a < 0xF04000) return g_rd32(a);
	return (rd16(a) << 16) | rd16(a + 2);
}
unsigned long m68k_scr_writes8;
void m68k_write_memory_8(unsigned int a, unsigned int v)
{
	if ((a & 0xFFFFFF) >= 0x95C00u && (a & 0xFFFFFF) < 0xDD000u) m68k_scr_writes8++;
	watch(a, v, 1);
	a &= 0xFFFFFF;
	hw_note(a, 1);
	mt68(a, 1);
	if (a < 0x400000) { ram[a & 0x1FFFFF] = (u8)v; return; }
	if (a >= 0xF03000 && a < 0xF04000) { g_wr8(a, (u8)v); return; }
	if (a >= 0xF1B000 && a < 0xF1D000) { jerry_dsp_ram[a - 0xF1B000] = (u8)v; return; }
	if (a >= 0xF14800 && a < 0xF14804) { ee_clock_in((int)(v & 1)); return; }
	if (a >= 0xF15000 && a < 0xF15004) { ee_cs(); return; }
	if (a == 0xF14000 || a == 0xF14001) { joy_select = (u16)((a & 1) ? ((joy_select & 0xFF00) | v) : ((joy_select & 0xFF) | (v << 8))); return; }
	if (a >= 0xF00000 && a < 0xF00600) { u32 w = rd16(a & ~1u); w = (a & 1) ? ((w & 0xFF00) | (v & 0xFF)) : ((w & 0xFF) | (v << 8)); wr16(a & ~1u, w); return; }
	die("write8", a);
}
static u32 watch_lo = 1, watch_hi = 0;   /* JAGPC_WATCH=lo-hi: log 68k writes */
static void watch(u32 a, u32 v, int n)
{
	if ((a & 0xFFFFFF) >= watch_lo && (a & 0xFFFFFF) < watch_hi) {
		static int k;
		if (k++ < 40) fprintf(stderr, "watch frame %ld PC %06X: %06X <- %X (%d) a6 %06X sp %06X\n", frame, m68k_get_reg(NULL, M68K_REG_PPC), a & 0xFFFFFF, v, n, m68k_get_reg(NULL, M68K_REG_A6), m68k_get_reg(NULL, M68K_REG_SP));
	}
}
unsigned long m68k_scr_writes;
#define SCR68(a) do { u32 a_ = (a) & 0xFFFFFF; if (a_ >= 0x95C00u && a_ < 0xDD000u) m68k_scr_writes++; } while (0)
void m68k_write_memory_16(unsigned int a, unsigned int v) { SCR68(a); watch(a, v, 2); hw_note(a, 1); mt68(a, 1); wr16(a, v); }
void m68k_write_memory_32(unsigned int a, unsigned int v)
{
	SCR68(a);
	watch(a, v, 4);
	a &= 0xFFFFFF;
	hw_note(a, 1);
	mt68(a, 1);
	if (a >= 0xF02100 && a < 0xF02300) {
		if (a == 0xF02110) { gpu_pc_reg = v; return; }
		if (a == 0xF02114) { if (v & 1) gpu_go(); return; }
		g_wr32(a, v); return;
	}
	if (a >= 0xF03000 && a < 0xF04000) { g_wr32(a, v); return; }
	wr16(a, v >> 16); wr16(a + 2, v & 0xFFFF);
}
unsigned int m68k_read_disassembler_16(unsigned int a) { return rd16(a); }
unsigned int m68k_read_disassembler_32(unsigned int a) { return (rd16(a) << 16) | rd16(a + 2); }

int avp_int_ack(int level) { (void)level; return 64; }    /* TOM supplies vector 64 ($100) */
/* JAGPC_GZ=check: at the cart's gunzip ($803112) run the native inflate on a copy and compare at the return;
 * JAGPC_GZ=native: native inflate instead of the cart's code */
#include "../src/avp_inflate.h"
#include "../src/avp_quick.h"
static int gz_mode = -1;
static u8 *gz_copy;
static u32 gz_ret, gz_sp, gz_dst0, gz_rc;
static long gz_n, gz_bad;
void avp_insn_hook(unsigned int pc)
{
	static long tr_pc = -2, tr_n;
	if (tr_pc == -2) { const char *e = getenv("JAGPC_TRACEPC"); tr_pc = e ? strtol(e, NULL, 16) : -1; }
	if ((long)pc == tr_pc && tr_n++ < 400000) {
		u32 sp = m68k_get_reg(NULL, M68K_REG_SP) & 0x1FFFFF, k;
		fprintf(stderr, "trace frame %ld PC %06X d0-d7", frame, pc);
		for (k = 0; k < 8; k++) fprintf(stderr, " %X", m68k_get_reg(NULL, (m68k_register_t)(M68K_REG_D0 + k)));
		fprintf(stderr, " a0-a7");
		for (k = 0; k < 8; k++) fprintf(stderr, " %X", m68k_get_reg(NULL, (m68k_register_t)(M68K_REG_A0 + k)));
		fprintf(stderr, " ret");
		for (k = 0; k < 4; k++) fprintf(stderr, " %X", (u32)(ram[sp + 4 * k] << 24 | ram[sp + 4 * k + 1] << 16 | ram[sp + 4 * k + 2] << 8 | ram[sp + 4 * k + 3]));
		fprintf(stderr, "\n");
	}
	if (pc == 0x8000 && getenv("JAGPC_QUICK")) {   /* QUICK start (avp_quick.h): =0 marine, 4 alien, 8 predator */
		static int done;
		if (!done) { done = 1; fprintf(stderr, "[quick] patched %d\n", avp_quick_patch(ram, atoi(getenv("JAGPC_QUICK")))); }
	}
	if (gz_mode < 0) { const char *e = getenv("JAGPC_GZ"); gz_mode = !e ? 0 : !strcmp(e, "native") ? 2 : 1; }
	if (!gz_mode) return;
	if (pc == 0x803112) {
		u32 sp = m68k_get_reg(NULL, M68K_REG_SP) & 0x1FFFFF;
		u32 ret = (u32)(ram[sp] << 24 | ram[sp + 1] << 16 | ram[sp + 2] << 8 | ram[sp + 3]);
		gz_n++;
		if (gz_mode == 2) {
			int r = avp_gunzip(ram, rom, ROM_SIZE);
			fprintf(stderr, "[gz] native #%ld src %06X: %d (err %u), out %u\n", gz_n, (u32)(ram[0x7FF4] << 24 | ram[0x7FF5] << 16 | ram[0x7FF6] << 8 | ram[0x7FF7]), r, avp_gz_last_err,
				(u32)(ram[0x7FFC] << 24 | ram[0x7FFD] << 16 | ram[0x7FFE] << 8 | ram[0x7FFF]));
			m68k_set_reg(M68K_REG_D0, (unsigned)r);
			m68k_set_reg(M68K_REG_SP, m68k_get_reg(NULL, M68K_REG_SP) + 4);
			m68k_set_reg(M68K_REG_PC, ret);
			return;
		}
		if (!gz_copy) gz_copy = malloc(RAM_SIZE);
		memcpy(gz_copy, ram, RAM_SIZE);
		gz_dst0 = (u32)(ram[0x7FF8] << 24 | ram[0x7FF9] << 16 | ram[0x7FFA] << 8 | ram[0x7FFB]) & 0x1FFFFF;
		gz_rc = (u32)avp_gunzip(gz_copy, rom, ROM_SIZE);
		gz_ret = ret; gz_sp = sp + 4;
		return;
	}
	if (gz_ret && pc == gz_ret && (m68k_get_reg(NULL, M68K_REG_SP) & 0x1FFFFF) == gz_sp) {
		u32 len = (u32)(ram[0x7FFC] << 24 | ram[0x7FFD] << 16 | ram[0x7FFE] << 8 | ram[0x7FFF]), k, d = 0;
		u32 clen = (u32)(gz_copy[0x7FFC] << 24 | gz_copy[0x7FFD] << 16 | gz_copy[0x7FFE] << 8 | gz_copy[0x7FFF]);
		int v;
		for (k = 0; k < len && gz_dst0 + k < RAM_SIZE; k++) if (ram[gz_dst0 + k] != gz_copy[gz_dst0 + k]) d++;
		fprintf(stderr, "[gz] #%ld dst %06X len %u (native %u), d0 %04X (native %u), bytes differ %u;", gz_n, gz_dst0, len, clen,
			(unsigned)(m68k_get_reg(NULL, M68K_REG_D0) & 0xFFFF), gz_rc, d);
		for (v = 0x7FF4; v < 0x8000; v += 4)
			fprintf(stderr, " $%X %08X/%08X", v, (u32)(ram[v] << 24 | ram[v + 1] << 16 | ram[v + 2] << 8 | ram[v + 3]),
				(u32)(gz_copy[v] << 24 | gz_copy[v + 1] << 16 | gz_copy[v + 2] << 8 | gz_copy[v + 3]));
		fprintf(stderr, "\n");
		if (d || len != clen) gz_bad++;
		gz_ret = 0;
	}
}

/* ---- Object Processor -------------------------------------------------------------------------- */
#define LBW 720
static u16 linebuf[LBW];
#define OUT_W 400
#define OUT_H 300
static u8 outrgb[OUT_H][OUT_W][3];

static u32 rd32(u32 a) { return (rd16(a) << 16) | rd16(a + 2); }
static void wr32(u32 a, u32 v) { wr16(a, v >> 16); wr16(a + 2, v & 0xFFFF); }
static uint64_t rdph(u32 a) { return ((uint64_t)rd32(a) << 32) | rd32(a + 4); }
static void wrph(u32 a, uint64_t v) { wr32(a, (u32)(v >> 32)); wr32(a + 4, (u32)v); }

static void put_pix(int x, u16 c, int trans, int rmw)
{
	if (x < 0 || x >= LBW) return;
	if (trans && c == 0) return;
	if (rmw) {                                   /* CRY add: C and R signed 4 bits, Y signed 8 bits, saturated */
		u16 o = linebuf[x];
		int cc = (o >> 12) + ((s16)(c << 0) >> 12), rr = ((o >> 8) & 15) + ((s16)(c << 4) >> 12), yy = (o & 0xFF) + (s8)(c & 0xFF);
		cc = cc < 0 ? 0 : cc > 15 ? 15 : cc;
		rr = rr < 0 ? 0 : rr > 15 ? 15 : rr;
		yy = yy < 0 ? 0 : yy > 255 ? 255 : yy;
		linebuf[x] = (u16)(cc << 12 | rr << 8 | yy);
		return;
	}
	linebuf[x] = c;
}

static void op_bitmap(u32 a, uint64_t p0, uint64_t p1, uint64_t p2, int scaled, int vc)
{
	int ypos = (int)((p0 >> 3) & 0x7FF), height = (int)((p0 >> 14) & 0x3FF);
	u32 data = (u32)((p0 >> 43) & 0x1FFFFF) << 3;
	int xpos = (int)(p1 & 0xFFF), depth = (int)((p1 >> 12) & 7), pitch = (int)((p1 >> 15) & 7);
	int dwidth = (int)((p1 >> 18) & 0x3FF), iwidth = (int)((p1 >> 28) & 0x3FF), index = (int)((p1 >> 38) & 0x7F);
	int reflect = (int)((p1 >> 45) & 1), rmw = (int)((p1 >> 46) & 1), trans = (int)((p1 >> 47) & 1);
	int firstpix = (int)((p1 >> 49) & 0x3F);
	int hscale = scaled ? (int)(p2 & 0xFF) : 32, vscale = scaled ? (int)((p2 >> 8) & 0xFF) : 32, rem = scaled ? (int)((p2 >> 16) & 0xFF) : 0;
	int bpp, ppp, n, i, skip, x, step;
	u32 pa;
	if (xpos & 0x800) xpos -= 0x1000;
	if (ypos > vc) return;
	if (height == 0 && (!scaled || rem == 0)) return;
	if (depth > 5) return;
	bpp = 1 << depth;
	ppp = 64 / bpp;
	n = iwidth * ppp;
	skip = depth < 5 ? firstpix >> depth : 0;
	if (hscale == 0) hscale = 1;
	step = reflect ? -1 : 1;
	pa = data;
	{
		/* source pixels of this line */
		static u16 src[LBW * 4];
		int ns = 0;
		for (i = 0; i < iwidth && ns < LBW * 4 - 64; i++) {
			uint64_t ph = rdph(pa + (u32)i * 8u * (u32)pitch);   /* pitch 0 repeats the phrase */
			int k;
			for (k = 0; k < ppp; k++) {
				u32 pix = (u32)((ph >> (64 - bpp * (k + 1))) & (((uint64_t)1 << bpp) - 1));
				u16 c;
				if (bpp == 16) c = (u16)pix;
				else if (bpp == 32) c = (u16)(pix >> 16);             /* not used by the game */
				else {
					int ci = (int)((((u32)index << 1) & ~((1u << bpp) - 1) & 0xFF) | pix);
					if (bpp == 8) ci = (int)pix;
					c = (u16)(clut[ci * 2] << 8 | clut[ci * 2 + 1]);
					if (trans && pix == 0) c = 0; else if (c == 0 && trans) c = 0;
					if (trans && pix == 0) { src[ns++] = 0; continue; }
					if (c == 0) c = 0;                                /* colour 0 not transparent if pix != 0 */
				}
				src[ns++] = c;
			}
		}
		(void)n;
		if (!scaled) {
			for (i = skip, x = xpos; i < ns; i++, x += step) put_pix(x, src[i], trans, rmw);
		} else {
			int o, total = (ns - skip) * hscale / 32;
			for (o = 0, x = xpos; o < total; o++, x += step) put_pix(x, src[skip + o * 32 / hscale], trans, rmw);
		}
	}
	/* write back like the hardware */
	if (!scaled) {
		data += (u32)dwidth * 8;
		height--;
	} else {
		if (vscale == 0) vscale = 0xFF;
		if (rem < 0x20) {
			while (rem < 0x20) { rem += vscale; if (height) height--; data += (u32)dwidth * 8; }
		}
		rem -= 0x20;
		p2 = (p2 & ~((uint64_t)0xFF << 16)) | ((uint64_t)(rem & 0xFF) << 16);
		wrph(a + 16, p2);
	}
	p0 = (p0 & ~(((uint64_t)0x1FFFFF << 43) | ((uint64_t)0x3FF << 14))) | ((uint64_t)(data >> 3) << 43) | ((uint64_t)(height & 0x3FF) << 14);
	wrph(a, p0);
}

static int op_dump;
static void op_line(int vc)
{
	u32 olp = rd16(0xF00020) | (rd16(0xF00022) << 16);         /* word-swapped */
	u32 a = olp & 0xFFFFF8;
	int guard = 0;
	while (guard++ < 2000) {
		uint64_t p0 = rdph(a);
		int type = (int)(p0 & 7);
		u32 link = (u32)((p0 >> 24) & 0x7FFFF) << 3;
		if (op_dump && type < 2) {
			uint64_t p1 = rdph(a + 8);
			fprintf(stderr, "vc %d obj %06X type %d ypos %d h %d data %06X link %06X | x %d depth %d pitch %d dw %d iw %d idx %d refl %d rmw %d trans %d first %d",
				vc, a, type, (int)((p0 >> 3) & 0x7FF), (int)((p0 >> 14) & 0x3FF), (u32)((p0 >> 43) & 0x1FFFFF) << 3, link,
				(int)(p1 & 0xFFF), (int)((p1 >> 12) & 7), (int)((p1 >> 15) & 7), (int)((p1 >> 18) & 0x3FF), (int)((p1 >> 28) & 0x3FF),
				(int)((p1 >> 38) & 0x7F), (int)((p1 >> 45) & 1), (int)((p1 >> 46) & 1), (int)((p1 >> 47) & 1), (int)((p1 >> 49) & 0x3F));
			if (type == 1) { uint64_t p2 = rdph(a + 16); fprintf(stderr, " hs %d vs %d rem %d", (int)(p2 & 0xFF), (int)((p2 >> 8) & 0xFF), (int)((p2 >> 16) & 0xFF)); }
			fprintf(stderr, "\n");
		}
		if (type == 0) { op_bitmap(a, p0, rdph(a + 8), 0, 0, vc); a = link; }
		else if (type == 1) { op_bitmap(a, p0, rdph(a + 8), rdph(a + 16), 1, vc); a = link; }
		else if (type == 2) a += 8;                                /* GPU object: ignored */
		else if (type == 3) {
			int ypos = (int)((p0 >> 3) & 0x7FF), cc = (int)((p0 >> 14) & 7), take = 0;
			if (cc == 0) take = ypos == vc || ypos == 0x7FF;
			else if (cc == 1) take = ypos > vc;
			else if (cc == 2) take = ypos < vc;
			a = take ? link : a + 8;
		} else break;                                              /* stop (4) and anything else */
	}
}

static void cry_rgb(u16 c, u8 *o)
{
	u16 vm = (u16)rd16(0xF00028);
	int mode = (vm >> 1) & 3;
	if (mode == 3 || (vm & 0x100 && (c & 1))) {        /* RGB16: R5 B5 G6 */
		o[0] = (u8)((c >> 11) << 3); o[1] = (u8)((c & 0x3F) << 2); o[2] = (u8)(((c >> 6) & 0x1F) << 3);
		return;
	}
	int ci = c >> 8, y = c & 0xFF;
	o[0] = (u8)(cry_red[ci] * y / 255);
	o[1] = (u8)(cry_green[ci] * y / 255);
	o[2] = (u8)(cry_blue[ci] * y / 255);
}

static void write_shot(const char *dir, long f)
{
	char name[512];
	FILE *o;
	sprintf(name, "%s/frame%05ld.ppm", dir, f);
	o = fopen(name, "wb");
	if (!o) { perror(name); return; }
	fprintf(o, "P6\n%d %d\n255\n", OUT_W, OUT_H);
	fwrite(outrgb, 1, sizeof outrgb, o);
	fclose(o);
	fprintf(stderr, "shot %s VMODE %04X\n", name, rd16(0xF00028));
}

/* ---- main loop ---------------------------------------------------------------------------------- */
static int key_by_name(const char *s)
{
	static const char *n[K_N] = { "up", "down", "left", "right", "a", "b", "c", "pause", "option", "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "star", "hash" };
	int i;
	for (i = 0; i < K_N; i++) if (!strcmp(s, n[i])) return i;
	fprintf(stderr, "unknown key %s\n", s); exit(1);
}

int main(int argc, char **argv)
{
	const char *romname = "private/rom/Alien vs Predator (World).j64", *shots = NULL, *at = NULL, *script = NULL;
	long frames = 300, f;
	int i;
	FILE *fp;
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-blitslow")) { extern int gpu_blit_slow; gpu_blit_slow = 1; }   /* pixel-wise blitter model only */
		else if (!strcmp(argv[i], "-rom") && i + 1 < argc) romname = argv[++i];
		else if (!strcmp(argv[i], "-frames") && i + 1 < argc) frames = atol(argv[++i]);
		else if (!strcmp(argv[i], "-shots") && i + 1 < argc) shots = argv[++i];
		else if (!strcmp(argv[i], "-at") && i + 1 < argc) at = argv[++i];
		else if (!strcmp(argv[i], "-script") && i + 1 < argc) script = argv[++i];
		else if (!strcmp(argv[i], "-eeprom") && i + 1 < argc) ee_file = argv[++i];
		else if (!strcmp(argv[i], "-log")) log_on = 1;
		else if (!strcmp(argv[i], "-gpustats")) gpu_stats = 1;
		else if (!strcmp(argv[i], "-gpu2c")) use_gpu2c = 1;
		else if (!strcmp(argv[i], "-rgb")) jag_rgb = 1;        /* maze screens in RGB565 (needs -gpu2c) */
		else if (!strcmp(argv[i], "-blob")) use_blob = 1;
		else if (!strcmp(argv[i], "-blobcheck")) use_blob = 2;
		else if (!strcmp(argv[i], "-dumpgo") && i + 2 < argc) { dumpgo = atol(argv[++i]); dumpgo_name = argv[++i]; }
		else if (!strcmp(argv[i], "-hwstats")) hw_stats = 1;
		else if (!strcmp(argv[i], "-hwop") && i + 1 < argc) hwop_from = atol(argv[++i]);
		else if (!strcmp(argv[i], "-opdump") && i + 2 < argc) {
			char *q = argv[++i];
			while (*q && opdump_n < 16) { opdump_frames[opdump_n++] = strtol(q, &q, 10); if (*q == ',') q++; }
			opdump_prefix = argv[++i];
		}
		else if (!strcmp(argv[i], "-ramdump") && i + 2 < argc) { ramdump_frame = atol(argv[++i]); ramdump_name = argv[++i]; }
		else if (!strcmp(argv[i], "-oplist") && i + 1 < argc) dump_frame = atol(argv[++i]);
		else if (!strcmp(argv[i], "-gpuline") && i + 1 < argc) gpu_per_line = atol(argv[++i]);
		else { fprintf(stderr, "unknown option %s\n", argv[i]); return 1; }
	}
	fp = fopen(romname, "rb");
	if (!fp) { perror(romname); return 1; }
	if (fread(rom, 1, ROM_SIZE, fp) != ROM_SIZE) { fprintf(stderr, "ROM must be 4 MB\n"); return 1; }
	fclose(fp);
	memset(ee, 0xFF, sizeof ee);
	if (getenv("JAGPC_JPEGCACHE")) {   /* "FILE" or "FILE:CHECK": unpacked pictures remembered in FILE (added to it at the end) */
		static char jn[512]; FILE *f; long n; u8 *d;
		strncpy(jn, getenv("JAGPC_JPEGCACHE"), sizeof jn - 1);
		{ char *c = strstr(jn, ":CHECK"); if (c) { *c = 0; jc_check = 1; } }
		gpu_blob_end_hook = jc_end_hook;
		if ((f = fopen(jn, "rb")) != NULL) {
			fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
			d = malloc(n); if (d && fread(d, 1, n, f) == (size_t)n) { int k = jc_load(d, (u32)n); if (k < 0) jc_new_file = 1; fprintf(stderr, "[jpegcache] %s: %d pictures\n", jn, k); }
			free(d); fclose(f);
		}
		jc_file = jn;
	} else jc_on = 0;
	fp = fopen(ee_file, "rb");
	if (fp) { for (i = 0; i < 64; i++) { int h = fgetc(fp), l = fgetc(fp); if (l < 0) break; ee[i] = (u16)(h << 8 | l); } fclose(fp); }
	ee_wcount = -1;

	gpu_init_runtime(ram, rom, ROM_SIZE);
	gpu_io_rd32 = gio_rd32; gpu_io_wr32 = gio_wr32; gpu_io_rd = gio_rd; gpu_io_wr = gio_wr;
	gpu_overlay_any = 1;
	gpu_code_overlays();
	m68k_init();
	if (getenv("JAGPC_NATIVE")) { maze_native_set(atoi(getenv("JAGPC_NATIVE"))); maze_native_poison = getenv("JAGPC_NATIVE_POISON") != NULL;
		if (getenv("JAGPC_OVERDRAW")) gpu_native_fn = overdraw_hook; }
	if (getenv("JAGPC_TEXCOLS")) maze_tex_cols = atoi(getenv("JAGPC_TEXCOLS"));             /* 0: no wall texture copies by columns */
	if (getenv("JAGPC_GPUNATIVE")) { extern int gpu_native; gpu_native = atoi(getenv("JAGPC_GPUNATIVE")); }   /* 0: intro / menu GPU programs as translated GPU code */
	if (getenv("JAGPC_FLOORDEFER")) maze_floor_defer = atoi(getenv("JAGPC_FLOORDEFER"));   /* 0: floor drawn before the walls */
	if (getenv("JAGPC_WATCH")) sscanf(getenv("JAGPC_WATCH"), "%x-%x", &watch_lo, &watch_hi);
	if (getenv("JAGPC_DIRTY")) { int k; for (k = 0x1000; k < 0x7548; k++) ram[k] = (u8)(0xA5 ^ k); }
	m68k_set_cpu_type(getenv("JAGPC_020") ? M68K_CPU_TYPE_68020 : M68K_CPU_TYPE_68000);
	m68k_pulse_reset();
	m68k_set_reg(M68K_REG_SR, 0x2700);
	m68k_set_reg(M68K_REG_A7, 0x4000);
	m68k_set_reg(M68K_REG_PC, rd32(0x800404));

	for (f = 0; f < frames; f++) {
		int line;
		frame = f;
		if (script) {                                   /* "F:+key" / "F:-key" */
			const char *s = script;
			while (*s) {
				long sf = strtol(s, (char **)&s, 10);
				char name[16]; int k = 0, down;
				if (*s != ':') break;
				s++; down = *s++ == '+';
				while (*s && *s != ',' && k < 15) name[k++] = *s++;
				name[k] = 0;
				if (*s == ',') s++;
				if (sf == f) keys[key_by_name(name)] = down;
			}
		}
		if (getenv("JAGPC_POKE")) {                     /* "F:ADDR=WORD,..." (hex address and value), tests only */
			const char *s = getenv("JAGPC_POKE");
			while (*s) {
				long pf = strtol(s, (char **)&s, 10); unsigned long pa, pv;
				if (*s++ != ':') break;
				pa = strtoul(s, (char **)&s, 16);
				if (*s++ != '=') break;
				pv = strtoul(s, (char **)&s, 16);
				if (*s == ',') s++;
				if (pf == f && pa + 1 < RAM_SIZE) { ram[pa] = (u8)(pv >> 8); ram[pa + 1] = (u8)pv; }
			}
		}
		{   /* JAGPC_SMOOTH=1: the intro's words smoothed as on the Amiga (VBlank = frame); JAGPC_OPSKIP=n: jhw_op_skip */
			extern int jhw_op_smooth, jhw_op_skip; extern u32 jhw_vbl; static int once;
			if (!once) { once = 1; if (getenv("JAGPC_SMOOTH")) jhw_op_smooth = 1; if (getenv("JAGPC_OPSKIP")) jhw_op_skip = (int)strtol(getenv("JAGPC_OPSKIP"), 0, 0); }
			jhw_vbl = (u32)f;
		}
		if (hwop_from >= 0 && f >= hwop_from) { jhw_tom = tom; jhw_clut = clut; if (!jhw_op_frame(hwop_buf, 400, 400, 300, 0, 0)) memset(hwop_buf, 0, sizeof hwop_buf); }
		if (hwop_from >= 0 && f >= hwop_from && getenv("JAGPC_HWDUMP")) {   /* every picture of jhw_op_frame into one file (RGB=ON tests) */
			static FILE *hd; if (!hd) hd = fopen(getenv("JAGPC_HWDUMP"), "wb");
			if (hd) fwrite(hwop_buf, 2, 400 * 300, hd);
		}
		for (line = 0; line < 313; line++) {
			int vc = line * 2;
			u32 vi = rd16(0xF0004E);
			u16 vmode = (u16)rd16(0xF00028);
			m68k_execute(851);
			if (gpu_blob_cur) { const char *nm = gpu_blob_cur->name; if (gpu_blob_continue() < 0) { fprintf(stderr, "[blob] %s: not translated at %06X (frame %ld, after polling)\n", nm, gpu_blob_pc, frame); blob_fb_name = nm; gpu_int_jump_hook = blob_jump_log; gpu_interp_start(gpu_blob_pc); } }
			else if (gpu_interp_running()) gpu_slice(gpu_per_line);
			if (vc >= 0 && vc < OUT_H * 2 && (vmode & 1)) {
				int x;
				u16 bg = (vmode & 0x80) ? (u16)rd16(0xF00058) : 0;
				for (x = 0; x < LBW; x++) linebuf[x] = bg;
				op_dump = dump_frame == f && (line == 60 || line == 150 || line == 250);
				op_line(vc);
				for (x = 0; x < OUT_W; x++) cry_rgb(linebuf[x], outrgb[line][x]);
			}
			if ((u32)vc == (vi & ~1u)) {
				int1_pending |= 1;
				if (int1_enable & 1) m68k_set_irq(2);
			}
			if (!(int1_pending & int1_enable)) m68k_set_irq(0);
		}
		if (hwop_from >= 0 && f >= hwop_from && (rd16(0xF00028) & 1)) {
			long d = 0, first = -1; int y, x;
			for (y = 0; y < 300; y++) for (x = 0; x < 400; x++) {
				u16 c = hwop_buf[y * 400 + x], r = (u16)(((outrgb[y][x][0] >> 3) << 11) | ((outrgb[y][x][1] >> 2) << 5) | (outrgb[y][x][2] >> 3));
				if (c != r) { if (first < 0) first = y * 400 + x; d++; }
			}
			if (d) {   /* again from the end-of-frame state: a difference only there = mid-frame change */
				long d2 = 0;
				jhw_op_frame(hwop_buf, 400, 400, 300, 0, 0);
				for (y = 0; y < 300; y++) for (x = 0; x < 400; x++) {
					u16 c = hwop_buf[y * 400 + x], r = (u16)(((outrgb[y][x][0] >> 3) << 11) | ((outrgb[y][x][1] >> 2) << 5) | (outrgb[y][x][2] >> 3));
					d2 += c != r;
				}
				fprintf(stderr, "hwop frame %ld: end state %ld px; ", f, d2);
				if (shots) {
					char nm[512]; FILE *o; sprintf(nm, "%s/hwop%05ld.ppm", shots, f); o = fopen(nm, "wb");
					fprintf(o, "P6\n400 300\n255\n");
					for (y = 0; y < 300; y++) for (x = 0; x < 400; x++) { u16 c = hwop_buf[y * 400 + x]; fputc((c >> 11) << 3, o); fputc(((c >> 5) & 63) << 2, o); fputc((c & 31) << 3, o); }
					fclose(o); write_shot(shots, f);
				}
			}
			if (d) fprintf(stderr, "hwop frame %ld: %ld px differ (first x %ld y %ld)\n", f, d, first % 400, first / 400);
			else if (f % 200 == 0) fprintf(stderr, "hwop frame %ld: same\n", f);
		}
		if (shots && at) {
			char buf[32]; const char *s = at;
			while (*s) {
				int k = 0;
				while (*s && *s != ',' && k < 31) buf[k++] = *s++;
				buf[k] = 0; if (*s == ',') s++;
				if (atol(buf) == f) write_shot(shots, f);
			}
		}
		{ long k; for (k = 0; k < opdump_n; k++) if (f == opdump_frames[k]) {
			char nm[512]; FILE *o; sprintf(nm, "%s%05ld.op", opdump_prefix, f); o = fopen(nm, "wb");
			if (o) { fwrite(ram, 1, RAM_SIZE, o); fwrite(tom, 1, 0x400, o); fwrite(clut, 1, 0x200, o); fclose(o); fprintf(stderr, "OP state written to %s\n", nm); }
		} }
		if (f == ramdump_frame) { FILE *o = fopen(ramdump_name, "wb"); if (o) { fwrite(ram, 1, RAM_SIZE, o); fclose(o); fprintf(stderr, "RAM written to %s\n", ramdump_name); } }
		if (log_on && f % (getenv("JAGPC_PCEVERY") ? atoi(getenv("JAGPC_PCEVERY")) : 50) == 0) fprintf(stderr, "frame %ld PC %06X\n", f, m68k_get_reg(NULL, M68K_REG_PC));
	}
	if (jc_file) {   /* the new pictures added to the file */
		FILE *o; long nw = 0; u32 n; const u8 *r;
		fprintf(stderr, "[jpegcache] copied %ld, unpacked %ld (new %ld), checked %ld, different %ld\n", jc_hits, jc_misses, jc_new, jc_checked, jc_bad);
		if ((r = jc_next_new(&n)) != NULL) {
			o = fopen(jc_file, jc_new_file ? "wb" : "ab");
			if (o) { if (ftell(o) == 0) fwrite(JC_MAGIC, 1, 8, o); do { fwrite(r, 1, n, o); nw++; } while ((r = jc_next_new(&n)) != NULL); fclose(o); }
			fprintf(stderr, "[jpegcache] %ld pictures added to %s\n", nw, jc_file);
		}
	}
	if (hw_stats) {
		FILE *o = fopen("hwstats.txt", "w");
		for (i = 0; i < HWS && hws_n[i]; i++) fprintf(o, "%06X %c %06X %lu\n", hws_pc[i], hws_w[i] ? 'W' : 'R', hws_addr[i], hws_n[i]);
		fclose(o);
	}
#ifdef GPU_MEMTRACK
	mt_report();
#endif
	if (maze_native_mask) fprintf(stderr, "native maze routines: %ld calls, %ld blits through the model\n", maze_native_calls, maze_native_slow);
	if (maze_native_mask) fprintf(stderr, "wall textures by columns: %ld built, %ld found changed, %ld pixels\n", maze_tex_built, maze_tex_stale, maze_tex_px);
	if (maze_native_mask) fprintf(stderr, "floor / ceiling after the walls: %ld pixels noted, %ld drawn\n", maze_fd_px, maze_fd_px_drawn);
	{ extern unsigned long gpu_scr_stores; fprintf(stderr, "screen writes: 68k %lu (+%lu bytes), GPU stores %lu\n", m68k_scr_writes, m68k_scr_writes8, gpu_scr_stores); }
	{ extern unsigned long gpu_map_lazy_n, gpu_map_made_n; if (gpu_map_lazy_n) fprintf(stderr, "automap: %lu expansions noted, %lu carried out after all\n", gpu_map_lazy_n, gpu_map_made_n); }
	fprintf(stderr, "done %ld frames, PC %06X, GPU instructions %ld, translated GPU runs %ld, blobs %ld (to interpreter %ld), checked %ld (differ %ld)\n", frames, m68k_get_reg(NULL, M68K_REG_PC), gpu_int_icount, gpu_runs_c, gpu_blob_runs, gpu_blob_fallback, gpu_blob_checked, gpu_blob_diff);
	return 0;
}
