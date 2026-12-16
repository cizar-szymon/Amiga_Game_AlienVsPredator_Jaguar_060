/* Run the GPU interpreter from an Amiga DUMPGO snapshot and compare with a second snapshot:
 * gpurun BEFORE ROM N AFTER  (N instructions; snapshot = RAM 2 MB, GPU RAM 4 KB, TOM 1 KB, GpuState BE @+0x1400) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/jag_gpu.h"
#include "../src/jag_hw.h"
#define RS 0x200000
static u8 a[RS + 0x1800], b[RS + 0x1800], rom[0x400000];
static u32 be(const u8 *p) { return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void load_regs(const u8 *p, GpuState *g)
{
	int i;
	for (i = 0; i < 32; i++) g->r[i] = be(p + i * 4), g->a[i] = be(p + 128 + i * 4);
	g->z = (int)be(p + 256); g->n = (int)be(p + 260); g->c = (int)be(p + 264);
	g->acc = be(p + 268); g->remain = be(p + 272); g->stop = (int)be(p + 276);
}
int main(int argc, char **argv)
{
	FILE *f;
	long n = atol(argv[3]), i;
	GpuState want;
	f = fopen(argv[1], "rb"); fread(a, 1, sizeof a, f); fclose(f);
	f = fopen(argv[2], "rb"); fread(rom, 1, sizeof rom, f); fclose(f);
	f = fopen(argv[4], "rb"); fread(b, 1, sizeof b, f); fclose(f);
	gpu_init_runtime(a, rom, sizeof rom);
	jag_rom_c00 = 1;
	jhw_tom = a + RS + 0x1000;
	memcpy(gpu_ram, a + RS, 0x1000);
	load_regs(a + RS + 0x1400, &gpu);
	gpu_interp_start(0xF03000);
	printf("start icount amiga %lu, after: pc %06lX icount %lu\n", (unsigned long)be(a + RS + 0x1604), (unsigned long)be(b + RS + 0x1600), (unsigned long)be(b + RS + 0x1604));
	if (!n) n = (long)(be(b + RS + 0x1604) - be(a + RS + 0x1604));
	{ long t = 0; i = 0; while (t < n && i == 0) { long c0 = gpu_int_icount; i = gpu_interp_slice(1000000); t += gpu_int_icount - c0; } printf("ran %ld\n", t); }
	printf("PC run %ld instr -> %ld, pc %06lX\n", n, i, (unsigned long)gpu_int_pc);
	load_regs(b + RS + 0x1400, &want);
	for (i = 0; i < 32; i++) {
		if (gpu.r[i] != want.r[i]) printf("r%ld pc %08lX amiga %08lX\n", i, (unsigned long)gpu.r[i], (unsigned long)want.r[i]);
		if (gpu.a[i] != want.a[i]) printf("a%ld pc %08lX amiga %08lX\n", i, (unsigned long)gpu.a[i], (unsigned long)want.a[i]);
	}
	if (gpu.z != want.z || gpu.n != want.n || gpu.c != want.c) printf("flags pc %d%d%d amiga %d%d%d\n", gpu.z, gpu.n, gpu.c, want.z, want.n, want.c);
	{ long d = 0, first = -1; for (i = 0x1000; i < RS; i++) if (a[i] != b[i]) { d++; if (first < 0) first = i; }
	  printf("RAM differs in %ld bytes, first %06lX\n", d, first); }
	{ long d = 0, first = -1; for (i = 0; i < 0x1000; i++) if (gpu_ram[i] != b[RS + i]) { d++; if (first < 0) first = i; }
	  printf("GPU RAM differs in %ld bytes, first F03%03lX\n", d, first); }
	f = fopen("gpurun_out.bin", "wb"); fwrite(a, 1, RS, f); fclose(f);
	return 0;
}
