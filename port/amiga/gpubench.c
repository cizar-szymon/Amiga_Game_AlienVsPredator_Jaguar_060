/* gpubench - AvP (Jaguar) maze renderer (GPU code translated to C) timed on the Amiga.
 *   gpubench RAMDUMP ROM [FRAMES]
 * Runs InitMaze, checks the first frame against the screen in the dump ($95C00, drawn by BigPEmu),
 * then times FRAMES runs of DrawScreen with and without the blitter work (ReadEClock). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <exec/types.h>
#include <exec/io.h>
#include <devices/timer.h>
#include <proto/exec.h>
#include <proto/timer.h>
#include <mmu/context.h>
#include <mmu/mmutags.h>
#include <proto/mmu.h>
#include "../src/jag_gpu.h"
#include "../src/maze_fast.h"
extern int gpu_blit_asm;

struct Library *MMUBase;
/* WT: frame buffers ($95000-$DDFFF of the Jaguar RAM) write-through instead of copyback (no line fill on a write miss) */
static u32 wt_lo, wt_len, wt_old;
static int wt_set(u8 *ram)
{
	struct MMUContext *c;
	if (!(MMUBase = OpenLibrary((CONST_STRPTR)"mmu.library", 43))) { printf("no mmu.library\n"); return 0; }
	c = DefaultContext();
	wt_lo = (u32)ram + 0x95000; wt_len = 0xDE000 - 0x95000;
	if (wt_lo & 0xFFF) { printf("RAM not page aligned\n"); return 0; }
	wt_old = GetProperties(c, wt_lo, TAG_DONE);
	CacheClearU();
	if (!SetProperties(c, 0, MAPP_COPYBACK | MAPP_CACHEINHIBIT, wt_lo, wt_len, TAG_DONE) || !RebuildTree(c)) { printf("SetProperties failed\n"); return 0; }
	printf("frame buffers write-through (were $%08lX)\n", (unsigned long)wt_old);
	return 1;
}
static void wt_restore(void)
{
	struct MMUContext *c;
	if (!MMUBase) return;
	c = DefaultContext();
	if (wt_len) { CacheClearU(); SetProperties(c, wt_old & (MAPP_COPYBACK | MAPP_CACHEINHIBIT), MAPP_COPYBACK | MAPP_CACHEINHIBIT, wt_lo, wt_len, TAG_DONE); RebuildTree(c); }
	CloseLibrary(MMUBase); MMUBase = NULL;
}

void gpu_code_overlays(void);

unsigned long __stack = 65536;
extern void __stkinit(void);
void (*const gpubench_stack_swap)(void) = __stkinit;

struct Device *TimerBase;
static struct timerequest tr;

static u8 *load(const char *name, u32 *size)
{
	FILE *f = fopen(name, "rb");
	u8 *b;
	long n;
	if (!f) { printf("cannot open %s\n", name); exit(20); }
	fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
	b = malloc((size_t)n + 16);
	if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { printf("cannot read %s\n", name); exit(20); }
	fclose(f);
	if (size) *size = (u32)n;
	return b;
}
static u32 be32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static void put32(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }

extern u32 (*gpu_clock)(void);
extern u32 gpu_blit_px; extern long gpu_blits;
static u32 eclock_freq;
static u32 now_ticks(void)
{
	struct EClockVal ev;
	eclock_freq = ReadEClock(&ev);
	return ev.ev_lo;
}
/* time of the C routines (DrawCeiling = overlay 1, DrawWalls = overlay 2) inside DrawScreen */
static u32 nat_t[3], nat_n[3], nat_b[3], nat_p[3];
static int timed_native(u32 pc)
{
	extern int gpu_overlay;
	int k = gpu_overlay == 1 ? 0 : gpu_overlay == 2 ? 1 : 2, r;
	u32 t0 = now_ticks(); long b0 = gpu_blits; u32 p0 = gpu_blit_px;
	r = maze_native_hook(pc);
	nat_t[k] += now_ticks() - t0; nat_n[k]++; nat_b[k] += gpu_blits - b0; nat_p[k] += gpu_blit_px - p0;
	return r;
}
static u32 ms_x100(u32 ticks, int frames)   /* hundredths of a ms per frame */
{
	/* ticks * 100000 / freq / frames without 64-bit: freq ~709379 */
	u32 per = ticks / (u32)frames;
	return (u32)(((per / 64u) * 100000u) / (eclock_freq / 64u));
}

int main(int argc, char **argv)
{
	u8 *ram, *orig;
	const u8 *rom;
	u32 romsize, build, i, g5, g6, t0, t1;
	long diff = 0;
	int frames = argc > 3 && argv[3][0] != 'V' ? atoi(argv[3]) : 20, f, native = 0;
	for (f = 3; f < argc; f++) if (!strcmp(argv[f], "NATIVE")) native = 1;

	if (argc < 3) { printf("usage: gpubench RAMDUMP ROM [FRAMES]\n"); return 5; }
	if (OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_ECLOCK, (struct IORequest *)&tr, 0)) { printf("no timer.device\n"); return 20; }
	TimerBase = tr.tr_node.io_Device;
	orig = load(argv[1], NULL);
	rom = load(argv[2], &romsize);
	{ u8 *raw = malloc(0x200000 + 4096); ram = (u8 *)(((u32)raw + 4095) & ~4095u); }
	memcpy(ram, orig, 0x200000);
	if (argc > 4 && !strcmp(argv[4], "WT") && !wt_set(ram)) { wt_restore(); return 20; }
	gpu_init_runtime(ram, rom, romsize);
	gpu_code_overlays();
	gpu_load_base(be32(ram + 0x7F60), 0x220);
	g5 = be32(ram + 0x7F94); g6 = be32(ram + 0x7F98);
	put32(ram + 0x7F94, be32(ram + 0x2F1C0));
	put32(ram + 0x7F98, be32(ram + 0x2F1C4));
	gpu_run(0xF031A2);
	put32(ram + 0x7F94, g5); put32(ram + 0x7F98, g6);

	if (argc > 3 && !strncmp(argv[3], "VIEWS=", 6)) {
		/* self-test: every view drawn with the asm loops and with the C loops, frames compared; timing of both */
		extern int gpu_blit_asm;
		u32 nv, v, bad = 0, ta = 0, tc = 0;
		u8 *views = load(argv[3] + 6, &nv), *base = malloc(0x200000), *fa = malloc(320 * 228 * 2);
		nv /= 20;
		memcpy(base, ram, 0x200000);
		for (v = 0; v < nv; v++) {
			static const u16 off[5] = { 0x30, 0x34, 0x38, 0x28, 0x2C };
			int m, k;
			u32 b;
			for (m = 0; m < 2; m++) {
				memcpy(ram, base, 0x200000);
				for (k = 0; k < 5; k++) put32(ram + 0x7F80 + off[k], be32(views + v * 20 + k * 4));
				if (native) maze_native_set(m ? 3 : 0); else gpu_blit_asm = !m;
				t0 = now_ticks(); gpu_run(0xF03000); t1 = now_ticks();
				if (m) tc += t1 - t0; else ta += t1 - t0;
				b = be32(ram + 0x7FBC);
				if (!m) memcpy(fa, ram + b, 320 * 228 * 2);
				else if (memcmp(fa, ram + b, 320 * 228 * 2)) { bad++; if (bad < 10) printf("view %lu differs\n", (unsigned long)v); }
			}
		}
		maze_native_set(0);
		printf(native ? "views: %lu of %lu identical (C routines = GPU code); GPU code %lu.%02lu ms, with C routines %lu.%02lu ms per frame\n"
		              : "views: %lu of %lu identical (asm = C); asm %lu.%02lu ms, C %lu.%02lu ms per frame\n", (unsigned long)(nv - bad), (unsigned long)nv,
			(unsigned long)(ms_x100(ta, (int)nv) / 100), (unsigned long)(ms_x100(ta, (int)nv) % 100),
			(unsigned long)(ms_x100(tc, (int)nv) / 100), (unsigned long)(ms_x100(tc, (int)nv) % 100));
		wt_restore();
		CloseDevice((struct IORequest *)&tr);
		return bad ? 10 : 0;
	}

	gpu_blits = 0;
	t0 = now_ticks();
	gpu_run(0xF03000);
	t1 = now_ticks();
	build = be32(ram + 0x7FBC);
	for (i = 0; i < 320 * 228 * 2; i++) if (ram[build + i] != orig[0x95C00 + i]) diff++;
	printf("first frame: %ld bytes differ from BigPEmu, %ld blits (%ld fast), %lu.%02lu ms\n", diff, gpu_blits, gpu_blits_fast,
		(unsigned long)(ms_x100(t1 - t0, 1) / 100), (unsigned long)(ms_x100(t1 - t0, 1) % 100));

	t0 = now_ticks();
	for (f = 0; f < frames; f++) gpu_run(0xF03000);
	t1 = now_ticks();
	printf("DrawScreen with blitter:    %lu.%02lu ms per frame (%d frames)\n",
		(unsigned long)(ms_x100(t1 - t0, frames) / 100), (unsigned long)(ms_x100(t1 - t0, frames) % 100), frames);

	if (native) {
		maze_native_set(1);
		memset(ram + build, 0x55, 320 * 228 * 2);
		gpu_run(0xF03000);
		diff = 0;
		for (i = 0; i < 320 * 228 * 2; i++) if (ram[build + i] != orig[0x95C00 + i]) diff++;
		t0 = now_ticks();
		for (f = 0; f < frames; f++) gpu_run(0xF03000);
		t1 = now_ticks();
		printf("with C DrawCeiling: frame %ld bytes differ from BigPEmu, %lu.%02lu ms per frame, %ld calls, %ld blits through the model\n", diff,
			(unsigned long)(ms_x100(t1 - t0, frames) / 100), (unsigned long)(ms_x100(t1 - t0, frames) % 100), maze_native_calls, maze_native_slow);
		{
			extern int maze_span2;
			maze_span2 = 0;
			t0 = now_ticks();
			for (f = 0; f < frames; f++) gpu_run(0xF03000);
			t1 = now_ticks();
			maze_span2 = 1;
			printf("  same, spans by two avp_tex16 calls: %lu.%02lu ms per frame\n",
				(unsigned long)(ms_x100(t1 - t0, frames) / 100), (unsigned long)(ms_x100(t1 - t0, frames) % 100));
		}
		gpu_blit_asm = 2;
		t0 = now_ticks();
		for (f = 0; f < frames; f++) gpu_run(0xF03000);
		t1 = now_ticks();
		gpu_blit_asm = 1;
		printf("  same, texture spans without pixels: %lu.%02lu ms per frame\n",
			(unsigned long)(ms_x100(t1 - t0, frames) / 100), (unsigned long)(ms_x100(t1 - t0, frames) % 100));
		maze_native_set(3);
		memset(ram + build, 0x55, 320 * 228 * 2);
		gpu_run(0xF03000);
		diff = 0;
		for (i = 0; i < 320 * 228 * 2; i++) if (ram[build + i] != orig[0x95C00 + i]) diff++;
		t0 = now_ticks();
		for (f = 0; f < frames; f++) gpu_run(0xF03000);
		t1 = now_ticks();
		printf("with C DrawCeiling + DrawWalls: frame %ld bytes differ from BigPEmu, %lu.%02lu ms per frame\n", diff,
			(unsigned long)(ms_x100(t1 - t0, frames) / 100), (unsigned long)(ms_x100(t1 - t0, frames) % 100));
		gpu_blit_off = 1;
		t0 = now_ticks();
		for (f = 0; f < frames; f++) gpu_run(0xF03000);
		t1 = now_ticks();
		gpu_blit_off = 0;
		printf("  same, without blitter: %lu.%02lu ms per frame\n",
			(unsigned long)(ms_x100(t1 - t0, frames) / 100), (unsigned long)(ms_x100(t1 - t0, frames) % 100));
		{   int b, k;
			for (b = 0; b < 2; b++) {
				memset(nat_t, 0, sizeof nat_t); memset(nat_n, 0, sizeof nat_n); memset(nat_b, 0, sizeof nat_b); memset(nat_p, 0, sizeof nat_p);
				gpu_native_fn = timed_native; gpu_blit_off = b;
				t0 = now_ticks();
				for (f = 0; f < frames; f++) gpu_run(0xF03000);
				t1 = now_ticks();
				gpu_native_fn = maze_native_hook; gpu_blit_off = 0;
				printf("  %s: whole %lu.%02lu ms", b ? "without blitter" : "with blitter", (unsigned long)(ms_x100(t1 - t0, frames) / 100), (unsigned long)(ms_x100(t1 - t0, frames) % 100));
				for (k = 0; k < 2; k++) printf(", %s %lu.%02lu ms (%lu calls)", k ? "DrawWalls" : "DrawCeiling",
					(unsigned long)(ms_x100(nat_t[k], frames) / 100), (unsigned long)(ms_x100(nat_t[k], frames) % 100), (unsigned long)(nat_n[k] / frames)), printf(" [%lu blits %lu px]", (unsigned long)(nat_b[k] / frames), (unsigned long)(nat_p[k] / frames));
				
				printf(", rest %lu.%02lu ms\n", (unsigned long)(ms_x100(t1 - t0 - nat_t[0] - nat_t[1], frames) / 100), (unsigned long)(ms_x100(t1 - t0 - nat_t[0] - nat_t[1], frames) % 100));
			}
		}
		maze_native_set(0);
	}
	gpu_blit_slow = 1;
	t0 = now_ticks();
	for (f = 0; f < 3; f++) gpu_run(0xF03000);
	t1 = now_ticks();
	printf("DrawScreen, pixel-wise blitter (old): %lu.%02lu ms per frame\n",
		(unsigned long)(ms_x100(t1 - t0, 3) / 100), (unsigned long)(ms_x100(t1 - t0, 3) % 100));
	gpu_blit_slow = 0;

	{
		static const char *nm[3] = { "floor/ceiling spans", "wall columns", "sprites" };
		int k;
		for (k = 0; k < 3; k++) {
			gpu_blit_skip = 1 << k;
			t0 = now_ticks();
			for (f = 0; f < frames; f++) gpu_run(0xF03000);
			t1 = now_ticks();
			printf("  without %-20s %lu.%02lu ms per frame\n", nm[k],
				(unsigned long)(ms_x100(t1 - t0, frames) / 100), (unsigned long)(ms_x100(t1 - t0, frames) % 100));
		}
		gpu_blit_skip = 0;
		gpu_blit_pad = 1;
		t0 = now_ticks();
		for (f = 0; f < frames; f++) gpu_run(0xF03000);
		t1 = now_ticks();
		printf("  columns with pitch 656 (test) %lu.%02lu ms per frame\n",
			(unsigned long)(ms_x100(t1 - t0, frames) / 100), (unsigned long)(ms_x100(t1 - t0, frames) % 100));
		gpu_blit_pad = 2;
		t0 = now_ticks();
		for (f = 0; f < frames; f++) gpu_run(0xF03000);
		t1 = now_ticks();
		printf("  columns reading rows (test)   %lu.%02lu ms per frame\n",
			(unsigned long)(ms_x100(t1 - t0, frames) / 100), (unsigned long)(ms_x100(t1 - t0, frames) % 100));
		gpu_blit_pad = 0;
	}
	{
		extern int gpu_blit_asm;
		gpu_blit_asm = 2;
		t0 = now_ticks();
		for (f = 0; f < frames; f++) gpu_run(0xF03000);
		t1 = now_ticks();
		printf("  texture blits set up, no pixels %lu.%02lu ms per frame\n",
			(unsigned long)(ms_x100(t1 - t0, frames) / 100), (unsigned long)(ms_x100(t1 - t0, frames) % 100));
		gpu_blit_asm = 1;
	}
	gpu_blit_off = 1;
	t0 = now_ticks();
	for (f = 0; f < frames; f++) gpu_run(0xF03000);
	t1 = now_ticks();
	printf("DrawScreen without blitter: %lu.%02lu ms per frame (GPU code only)\n",
		(unsigned long)(ms_x100(t1 - t0, frames) / 100), (unsigned long)(ms_x100(t1 - t0, frames) % 100));

	wt_restore();
	CloseDevice((struct IORequest *)&tr);
	return diff ? 10 : 0;
}
