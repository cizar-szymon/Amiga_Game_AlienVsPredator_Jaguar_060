/* gpu_test - run the GPU code translated to C (gpu_code.c) on a BigPEmu RAM dump: InitMaze, then DrawScreen,
 * and compare the frame at gpu_build_scrn with a reference RAM image (from tools/jagemu/gpusim or the dump).
 *   gpu_test RAMDUMP ROM.j64 REF.bin REFADDR [-out OUT.bin] [-loops N]
 * exit code 0 = identical */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../src/jag_gpu.h"
#include "../src/maze_fast.h"

void gpu_code_overlays(void);

static u8 *load(const char *name, u32 *size)
{
	FILE *f = fopen(name, "rb");
	u8 *b;
	long n;
	if (!f) { fprintf(stderr, "cannot open %s\n", name); exit(2); }
	fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
	b = malloc((size_t)n);
	if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { fprintf(stderr, "cannot read %s\n", name); exit(2); }
	fclose(f);
	if (size) *size = (u32)n;
	return b;
}
static u32 be32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static void put32(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }

/* -statecheck: the whole GPU-visible state when DrawCeiling returns ($F03060) and after DrawScreen */
typedef struct { u8 *ram; u8 gram[0x1000]; u32 r[32], a[32], blit[0x40]; int got; } Snap;
static Snap snap[2][2];   /* [run: 0 GPU code, 1 native][0 at $F03060, 1 at the end] */
static int run_no;
static void take(Snap *s)
{
	if (!s->ram) s->ram = malloc(0x200000);
	memcpy(s->ram, jag_ram, 0x200000); memcpy(s->gram, gpu_ram, 0x1000);
	memcpy(s->r, gpu.r, sizeof s->r); memcpy(s->a, gpu.a, sizeof s->a); memcpy(s->blit, gpu_blit_regs, sizeof s->blit);
	s->got = 1;
}
static int probe_fn(u32 pc)
{
	if (pc == 0xF03060) { take(&snap[run_no][0]); return 0; }
	return run_no ? maze_native_hook(pc) : 0;
}
static int compare(const Snap *x, const Snap *y, const char *what)
{
	int bad = 0, i;
	long rd = 0, rfirst = -1;
	if (!x->got || !y->got) { printf("%s: no snapshot\n", what); return 1; }
	for (i = 0; i < 0x200000; i++) if (x->ram[i] != y->ram[i]) { if (rfirst < 0) rfirst = i; rd++; }
	if (rd) { printf("%s: RAM %ld bytes differ (first $%lX)\n", what, rd, rfirst); bad = 1; }
	for (i = 0; i < 0x1000; i += 4) if (memcmp(x->gram + i, y->gram + i, 4)) { printf("%s: GPU RAM $%X %02X%02X%02X%02X / %02X%02X%02X%02X\n", what, 0xF03000 + i,
		x->gram[i], x->gram[i + 1], x->gram[i + 2], x->gram[i + 3], y->gram[i], y->gram[i + 1], y->gram[i + 2], y->gram[i + 3]); bad = 1; }
	for (i = 0; i < 32; i++) if (x->a[i] != y->a[i]) { printf("%s: alt r%d %08lX / %08lX\n", what, i, (unsigned long)x->a[i], (unsigned long)y->a[i]); bad = 1; }
	for (i = 0; i < 0x40; i++) if (x->blit[i] != y->blit[i]) { printf("%s: blitter $%X %08lX / %08lX\n", what, 0xF02200 + 4 * i, (unsigned long)x->blit[i], (unsigned long)y->blit[i]); bad = 1; }
	for (i = 0; i < 32; i++) if (x->r[i] != y->r[i] && (what[0] == 'e')) printf("%s: (main register, not compared) r%d %08lX / %08lX\n", what, i, (unsigned long)x->r[i], (unsigned long)y->r[i]);
	return bad;
}

int main(int argc, char **argv)
{
	u8 *ram, *orig, *ref;
	const u8 *rom;
	u32 romsize, build, refaddr, i, g5, g6;
	const char *out = NULL;
	long diff = 0, first = -1;
	int a, loops = 1, l, statecheck = 0, native = 0;
	clock_t t0;
	if (argc < 5) { fprintf(stderr, "usage: gpu_test RAMDUMP ROM REF REFADDR [-out F] [-loops N]\n"); return 2; }
	orig = load(argv[1], NULL);
	rom = load(argv[2], &romsize);
	ref = load(argv[3], NULL);
	refaddr = (u32)strtoul(argv[4], NULL, 16);
	for (a = 5; a < argc; a++) {
		if (!strcmp(argv[a], "-out")) out = argv[++a];
		else if (!strcmp(argv[a], "-loops")) loops = atoi(argv[++a]);
		else if (!strcmp(argv[a], "-slow")) gpu_blit_slow = 1;
		else if (!strcmp(argv[a], "-native")) native = atoi(argv[++a]);
		else if (!strcmp(argv[a], "-poison")) maze_native_poison = 1;
		else if (!strcmp(argv[a], "-statecheck")) statecheck = 1;
	}
	ram = malloc(0x200000);
	if (statecheck) { loops = 2; maze_native_set(native ? native : 1); gpu_native_fn = probe_fn; gpu_probe_pc = 0xF03060; }
	else maze_native_set(native);
	t0 = clock();
	for (l = 0; l < loops; l++) {
		memcpy(ram, orig, 0x200000);
		gpu_init_runtime(ram, rom, romsize);
		if (statecheck) { memset(gpu_ram, 0, 0x1000); memset(gpu_blit_regs, 0, sizeof gpu_blit_regs); memset(&gpu, 0, sizeof gpu); }
		gpu_code_overlays();
		gpu_load_base(be32(ram + 0x7F60), 0x220);
		g5 = be32(ram + 0x7F94); g6 = be32(ram + 0x7F98);
		put32(ram + 0x7F94, be32(ram + 0x2F1C0));
		put32(ram + 0x7F98, be32(ram + 0x2F1C4));
		gpu_run(0xF031A2);                         /* InitMaze */
		put32(ram + 0x7F94, g5); put32(ram + 0x7F98, g6);
		if (statecheck) run_no = l;
		gpu_run(0xF03000);                         /* DrawScreen */
		if (statecheck) take(&snap[l][1]);
	}
	if (statecheck) {
		int bad = compare(&snap[0][0], &snap[1][0], "after DrawCeiling") | compare(&snap[0][1], &snap[1][1], "end");
		printf("statecheck: %s, %ld native calls, %ld blits through the model\n", bad ? "DIFFERENT" : "same", maze_native_calls, maze_native_slow);
		printf("wall kinds:"); for (i = 0; i < 11; i++) printf(" %ld", maze_wall_kinds[i]); printf("\n");
		if (bad) return 1;
	}
	if (loops > 1) printf("%.2f ms per frame (PC)\n", 1000.0 * (double)(clock() - t0) / CLOCKS_PER_SEC / loops);
	build = be32(ram + 0x7FBC);
	for (i = 0; i < 320 * 228; i++) {
		if (ram[build + 2 * i] != ref[refaddr + 2 * i] || ram[build + 2 * i + 1] != ref[refaddr + 2 * i + 1]) {
			if (first < 0) first = (long)i;
			diff++;
		}
	}
	if (out) { FILE *f = fopen(out, "wb"); fwrite(ram, 1, 0x200000, f); fclose(f); }
	printf("frame: %ld of %d pixels differ", diff, 320 * 228);
	if (first >= 0) printf(" (first at x %ld y %ld)", first % 320, first / 320);
	printf(", %ld blits (%ld fast), %ld div by 0\n", gpu_blits, gpu_blits_fast, gpu_div0);
	return diff ? 1 : 0;
}
