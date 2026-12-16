/* runtime of the translated GPU programs outside the maze (see gpu_blob.h) */
#include <string.h>
#include "gpu_blob.h"

u32 gpu_blob_pc;
const GpuBlob *gpu_blob_cur;
volatile int gpu_yield_req;

/* the first difference between GPU RAM and a translated program's code (diagnostics: why it is not found) */
int gpu_blob_first_diff(const GpuBlob *b, u32 *off, u8 *want, u8 *have)
{
	const u8 *c = b->code;
	int i, j;
	for (i = 0; i < b->nrg; i++) {
		for (j = 0; j < b->rg[i][1]; j++)
			if (gpu_ram[b->rg[i][0] + j] != c[j]) { *off = b->rg[i][0] + j; *want = c[j]; *have = gpu_ram[b->rg[i][0] + j]; return 1; }
		c += b->rg[i][1];
	}
	return 0;
}
/* the bytes of region i of b equal GPU RAM */
static int rg_same(const GpuBlob *b, int i)
{
	const u8 *c = b->code;
	int k;
	for (k = 0; k < i; k++) c += b->rg[k][1];
	return !memcmp(gpu_ram + b->rg[i][0], c, b->rg[i][1]);
}
/* the translated program whose code is in GPU RAM for a start at pc.  jpeg16 is two GPU programs of exp_jpeg (the
 * cartridge, $BE48): the JPEG decoder at $F03000-$F03973 and the colour conversion at $F03A00, which the 68k loads
 * only after the first JPEG - for that first one the bytes at $F03A00 are still another program's, and the whole
 * picture went to the interpreter (1.8 s, the game stopped; 16.12.2026).  A start of jpeg16 needs only its own part. */
const GpuBlob *gpu_blob_find_pc(u32 pc)
{
	const GpuBlob *b;
	for (b = gpu_blobs; b->name; b++) {
		int i, ok = 1;
		for (i = 0; i < b->nrg && ok; i++) ok = rg_same(b, i);
		if (ok) return b;
	}
	for (b = gpu_blobs; b->name; b++)
		if (!strcmp(b->name, "jpeg16") && b->nrg == 2 && b->rg[0][0] == 0 && b->rg[1][0] == 0xA00) {
			u32 o = pc - 0xF03000u;
			int i = o < (u32)b->rg[0][1] ? 0 : (o >= 0xA00u && o < 0xA00u + b->rg[1][1]) ? 1 : -1;
			if (i >= 0 && rg_same(b, i)) return b;
		}
	return NULL;
}
const GpuBlob *gpu_blob_find(void) { return gpu_blob_find_pc(0); }

void (*gpu_blob_end_hook)(int r);           /* a translated program ended (r > 0) or left for the interpreter (r < 0) */
static int after(int r)
{
	if (r == 0) return 0;                   /* polling: go on later */
	gpu_blob_cur = NULL;
	if (gpu_blob_end_hook) gpu_blob_end_hook(r);
	return r;
}

int gpu_blob_go(const GpuBlob *b, u32 pc)
{
	gpu_blob_cur = b;
	return after(b->run(pc));
}

int gpu_blob_continue(void)
{
	if (!gpu_blob_cur) return 1;
	return after(gpu_blob_cur->run(gpu_blob_pc));
}
