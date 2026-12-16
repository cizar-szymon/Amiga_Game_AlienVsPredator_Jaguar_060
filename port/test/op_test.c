/* Object Processor test: loads a state written by jagpc -opdump (RAM 2 MB, TOM 1 KB, CLUT 512 B) and draws it with
 * jhw_op_frame.  PC and Amiga (port/amiga/build_opbench.sh).
 *   op_test STATE.op [-full] [-ref REF.raw] [-save OUT.raw] [-ppm OUT.ppm] [-list VC] [-n N]
 * -full: the game area as SCREEN=FULL (320x228 from half-line 96), else the window (400x300 from 0).
 * -ref: compare with a picture saved by -save (RGB565 big endian words); -n: time N pictures (Amiga: EClock). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/jag_hw.h"

#ifdef __amigaos__
#include <proto/exec.h>
#include <proto/timer.h>
#include <devices/timer.h>
struct Device *TimerBase;
static struct timerequest tr;
static unsigned long now_ticks(void) { struct EClockVal e; ReadEClock(&e); return e.ev_lo; }
#define TICKS_PER_MS 709
#else
#include <time.h>
static unsigned long now_ticks(void) { return (unsigned long)clock(); }
#define TICKS_PER_MS (CLOCKS_PER_SEC / 1000)
#endif

static u8 tom_buf[0x400], clut_buf[0x200];
static u16 pic_raw[400 * 300 + 8], *pic;   /* 16-aligned (MOVE16 output) */

static u32 r32(u32 a) { return (u32)jag_ram[a] << 24 | (u32)jag_ram[a + 1] << 16 | (u32)jag_ram[a + 2] << 8 | jag_ram[a + 3]; }

static void list_objects(int vc)
{
	u32 a = ((u32)(tom_buf[0x22] << 8 | tom_buf[0x23]) << 16 | (u32)(tom_buf[0x20] << 8 | tom_buf[0x21])) & 0xFFFFF8;
	int n = 0;
	printf("object list at $%06lX, VMODE $%04X\n", (unsigned long)a, tom_buf[0x28] << 8 | tom_buf[0x29]);
	while (n++ < 200 && a < 0x200000) {
		u32 hi = r32(a), lo = r32(a + 4);
		int type = (int)(lo & 7);
		u32 link = ((lo >> 24) | ((hi & 0x7FF) << 8)) << 3;
		if (type == 0 || type == 1) {
			u32 p1hi = r32(a + 8), p1lo = r32(a + 12);
			int xpos = (int)(p1lo & 0xFFF); if (xpos & 0x800) xpos -= 0x1000;
			printf("  $%06lX bitmap%s y %ld h %ld data $%06lX x %d depth %ld pitch %ld dwidth %ld iwidth %ld index %ld refl %ld rmw %ld trans %ld first %ld\n",
				(unsigned long)a, type ? " scaled" : "", (long)((lo >> 3) & 0x7FF), (long)((lo >> 14) & 0x3FF), (unsigned long)((hi >> 11) << 3),
				xpos, (long)((p1lo >> 12) & 7), (long)((p1lo >> 15) & 7), (long)((p1lo >> 18) & 0x3FF),
				(long)((p1lo >> 28) | ((p1hi & 0x3F) << 4)), (long)((p1hi >> 6) & 0x7F), (long)((p1hi >> 13) & 1),
				(long)((p1hi >> 14) & 1), (long)((p1hi >> 15) & 1), (long)((p1hi >> 17) & 0x3F));
			a = link;
		} else if (type == 2) { printf("  $%06lX gpu\n", (unsigned long)a); a += 8; }
		else if (type == 3) {
			int ypos = (int)((lo >> 3) & 0x7FF), cc = (int)((lo >> 14) & 7);
			printf("  $%06lX branch cc %d y %d -> $%06lX\n", (unsigned long)a, cc, ypos, (unsigned long)link);
			int take = cc == 0 ? (ypos == vc || ypos == 0x7FF) : cc == 1 ? ypos > vc : cc == 2 ? ypos < vc : 0;
			a = take ? link : a + 8;   /* the path of half-line vc */
		} else { printf("  $%06lX stop\n", (unsigned long)a); break; }
	}
}

int main(int argc, char **argv)
{
	const char *ref = NULL, *save = NULL, *ppm = NULL;
	int i, full = 0, list = 0, n = 0, w, h, vc0, ok;
	FILE *f;
	if (argc < 2) { printf("op_test STATE.op [-full] [-ref REF.raw] [-save OUT.raw] [-ppm OUT.ppm] [-list VC] [-n N]\n"); return 20; }
	for (i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "-full")) full = 1;
		else if (!strcmp(argv[i], "-list") && i + 1 < argc) list = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-ref") && i + 1 < argc) ref = argv[++i];
		else if (!strcmp(argv[i], "-save") && i + 1 < argc) save = argv[++i];
		else if (!strcmp(argv[i], "-ppm") && i + 1 < argc) ppm = argv[++i];
		else if (!strcmp(argv[i], "-n") && i + 1 < argc) n = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-hudmini")) {         /* own HUD; the cartridge for its small font */
			static u8 rom[0x400000];
			FILE *rf = fopen("private/rom/Alien vs Predator (World).j64", "rb");
			jhw_hud_mini = 1;
			if (rf) { jag_rom_size = (u32)fread(rom, 1, sizeof rom, rf); jag_rom = rom; fclose(rf); }
		}
		else if (!strcmp(argv[i], "-lutfull")) { extern int jhw_lut_small; jhw_lut_small = 0; }
		else if (!strcmp(argv[i], "-skip") && i + 1 < argc) jhw_op_skip = (int)strtol(argv[++i], 0, 0);
	}
	pic = (u16 *)(((size_t)pic_raw + 15) & ~(size_t)15);
	jag_ram = malloc(0x200000 + 16);
	if (!jag_ram) { printf("out of memory\n"); return 20; }
	f = fopen(argv[1], "rb");
	if (!f || fread(jag_ram, 1, 0x200000, f) != 0x200000 || fread(tom_buf, 1, 0x400, f) != 0x400 || fread(clut_buf, 1, 0x200, f) != 0x200) {
		printf("%s: cannot read\n", argv[1]); return 20;
	}
	fclose(f);
	jhw_tom = tom_buf; jhw_clut = clut_buf;
	if (full) { w = 320; h = 228; vc0 = 96; } else { w = 400; h = 300; vc0 = 0; }
	if (list) list_objects(list);
#ifdef __amigaos__
	if (OpenDevice((STRPTR)"timer.device", UNIT_MICROHZ, (struct IORequest *)&tr, 0)) { printf("no timer\n"); return 20; }
	TimerBase = tr.tr_node.io_Device;
#endif
	ok = jhw_op_frame(pic, w, w, h, 0, vc0);
	printf("%s: %s %dx%d%s", argv[1], full ? "full" : "window", w, h, ok ? "" : " (video off)");
	if (ref) {
		static u16 rp[400 * 300];
		long d = 0, first = -1;
		f = fopen(ref, "rb");
		if (!f || fread(rp, 2, (size_t)(w * h), f) != (size_t)(w * h)) { printf("\n%s: cannot read\n", ref); return 20; }
		fclose(f);
		for (i = 0; i < w * h; i++) {
			u16 a = (u16)(((u8 *)&rp[i])[0] << 8 | ((u8 *)&rp[i])[1]);
			if (a != pic[i]) { if (first < 0) first = i; d++; }
		}
		if (d) printf(", %ld px differ from the reference (first x %ld y %ld)", d, first % w, first / w);
		else printf(", same as the reference");
	}
	if (n > 0) {
		unsigned long t0 = now_ticks(), t;
		for (i = 0; i < n; i++) jhw_op_frame(pic, w, w, h, 0, vc0);
		t = now_ticks() - t0;
		printf(", %lu us per picture", (unsigned long)(t * 1000 / TICKS_PER_MS / (unsigned long)n));
		{
			static const int skip[6] = { 1, 2, 8 | 8 << 4, 8 | 1 << 4, 0x4000, 0x8000 };
			static const char *nm[6] = { "no list", "no colours", "no 8-bit", "no 1-bit", "old 1-bit layer", "old 8-bit sprite" };
			int m, k;
			for (m = 0; m < 6; m++) {
				jhw_op_skip = skip[m];
				t0 = now_ticks();
				for (k = 0; k < n; k++) jhw_op_frame(pic, w, w, h, 0, vc0);
				t = now_ticks() - t0;
				printf(", %s %lu", nm[m], (unsigned long)(t * 1000 / TICKS_PER_MS / (unsigned long)n));
			}
			jhw_op_skip = 0;
			jhw_op_frame(pic, w, w, h, 0, vc0);
		}
	}
	if (n > 0 && jhw_hud_mini) {   /* building the own HUD alone */
		extern int jhw_hud_mini_bench(void);
		unsigned long t0 = now_ticks(), t; int k;
		for (k = 0; k < n; k++) jhw_hud_mini_bench();
		t = now_ticks() - t0;
		printf(", own HUD build %lu us", (unsigned long)(t * 1000 / TICKS_PER_MS / (unsigned long)n));
	}
	if (n > 0) {   /* time per object */
		int k;
		jhw_op_clock = (u32 (*)(void))now_ticks;
		memset(jhw_op_prof, 0, sizeof jhw_op_prof);
		for (k = 0; k < n; k++) jhw_op_frame(pic, w, w, h, 0, vc0);
		jhw_op_clock = 0;
		for (k = 0; k < 32 && jhw_op_prof[k].addr; k++)
			if (jhw_op_prof[k].ticks * 1000 / TICKS_PER_MS / (unsigned long)n > 50)
				printf("\n  object $%06lX: %lu us, %lu calls", (unsigned long)jhw_op_prof[k].addr,
					(unsigned long)(jhw_op_prof[k].ticks * 1000 / TICKS_PER_MS / (unsigned long)n), (unsigned long)(jhw_op_prof[k].calls / (unsigned long)n));
	}
	if (n > 0) {   /* memory speed: sum 64 KB of the HUD layer by longs, bytes; copy 146 KB */
		unsigned long t0, t;
		volatile u32 sum = 0;
		int k, j;
		const u32 *p = (const u32 *)(jag_ram + 0x57C00);
		t0 = now_ticks();
		for (k = 0; k < n; k++) { u32 s2 = 0; for (j = 0; j < 16000; j++) s2 += p[j]; sum += s2; }
		t = now_ticks() - t0;
		printf(", read 64 KB %lu us", (unsigned long)(t * 1000 / TICKS_PER_MS / (unsigned long)n));
		t0 = now_ticks();
		for (k = 0; k < n; k++) { u32 s2 = 0; for (j = 0; j < 16000; j++) s2 += p[j * 4 & 0x3FFF]; sum += s2; }
		t = now_ticks() - t0;
		printf(", read 16 KB x4 %lu us", (unsigned long)(t * 1000 / TICKS_PER_MS / (unsigned long)n));
		t0 = now_ticks();
		for (k = 0; k < n; k++) memcpy(jag_ram + 0x100000, jag_ram + 0x95C00, 146 * 1024);
		t = now_ticks() - t0;
		printf(", copy 146 KB %lu us", (unsigned long)(t * 1000 / TICKS_PER_MS / (unsigned long)n));
	}
	printf("\n");
	if (save) {
		f = fopen(save, "wb");
		for (i = 0; i < w * h; i++) { fputc(pic[i] >> 8, f); fputc(pic[i] & 0xFF, f); }
		fclose(f);
	}
	if (ppm) {
		f = fopen(ppm, "wb");
		fprintf(f, "P6\n%d %d\n255\n", w, h);
		for (i = 0; i < w * h; i++) { u16 c = pic[i]; fputc((c >> 11) << 3, f); fputc(((c >> 5) & 63) << 2, f); fputc((c & 31) << 3, f); }
		fclose(f);
	}
#ifdef __amigaos__
	CloseDevice((struct IORequest *)&tr);
#endif
	return 0;
}
