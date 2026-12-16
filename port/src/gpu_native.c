/* gpu_native.c - GPU programs of AvP's intro and menus written for the host CPU (68060), called from the translated
 * programs (gpu_blobs.c, hooks set by tools/gpu2c_blob.py) at the start of their heavy part.  Each one does what the
 * GPU code does to memory the rest of the game can see (screens in RAM); GPU-local line buffers and the blitter
 * registers of the intermediate blits are not reproduced.  gpu_native = 0: the translated GPU code (comparison). */
#include "jag_gpu.h"

int gpu_native = 1;
int gpu_native_yield;   /* platform with a GPU time model (Amiga GPUTIME): a native step returns before its end */
long gpu_native_calls;
unsigned long gpu_native_px;      /* pixels the blitter would have copied for the native routines */
unsigned long gpu_native_longs;   /* long words done by the native loops (the work the GPU would have done: its time) */

#define M1 0x7BDF7BDFu           /* >> 1 */
#define M2 0x39CF39CFu           /* >> 2 */
#define M3 0x18C718C7u           /* >> 3 */
#define M4 0x08430843u           /* >> 4 */

/* brightness level 0..16 of two RGB16 pixels (a long), as the 17 loop bodies of the title programs */
static inline u32 fade(u32 v, int k)
{
	u32 t, u, w;
	switch (k) {
	case 0: return 0;
	case 1: return (v >> 4) & M4;
	case 2: return (v >> 3) & M3;
	case 3: t = (v >> 3) & M3; return t + ((t >> 1) & M4);
	case 4: return (v >> 2) & M2;
	case 5: t = (v >> 2) & M2; return t + ((t >> 2) & M4);
	case 6: t = (v >> 2) & M2; return t + ((t >> 1) & M3);
	case 7: t = (v >> 2) & M2; u = (t >> 1) & M3; return t + u + ((u >> 1) & M3);
	case 8: return (v >> 1) & M1;
	case 9: t = (v >> 1) & M1; return t + ((t >> 3) & M4);
	case 10: t = (v >> 1) & M1; return t + ((t >> 2) & M3);
	case 11: t = (v >> 1) & M1; u = (t >> 2) & M3; return t + u + ((u >> 1) & M4);
	case 12: t = (v >> 1) & M1; return t + ((t >> 1) & M2);
	case 13: t = (v >> 1) & M1; u = (t >> 1) & M2; return t + u + ((u >> 2) & M4);
	case 14: t = (v >> 1) & M1; u = (t >> 1) & M2; w = (u >> 1) & M3; return t + u + w;
	case 15: t = (v >> 1) & M1; u = (t >> 1) & M2; w = (u >> 1) & M3; return t + u + w + ((w >> 1) & M4);
	default: return v;
	}
}

/* one level of the picture at src into dst: lines x width pixels (16 bit, 320 a row), level = the program's r20
 * (clamped to 15..31 as it does) - the per-frame loop of t3 ($F030CA-$F033C2) */
int gpu_t3_frame(u32 width, u32 lines, u32 dst, u32 src, u32 level, u32 srcA, u32 b15, u32 b16, u32 b17)
{
	int k = (int)((s32)level < 15 ? 15 : (s32)level > 31 ? 31 : (s32)level) - 15;
	u32 n = width >> 1, y, i;
	src &= 0xFFFFF8u; dst &= 0xFFFFF8u;
	if (!gpu_native || width > 640 || lines > 512) return 0;
	if (src + lines * 640u > 0x200000u || dst + lines * 640u > 0x200000u || src + n * 4u > 0x200000u) return 0;
	for (y = 0; y < lines; y++) {
		const u8 *s = jag_ram + src + y * 640u;
		u8 *d = jag_ram + dst + y * 640u;
		for (i = 0; i < n; i++) { u32 v = JG_LD32(s + 4 * i); v = fade(v, k); JG_ST32(d + 4 * i, v); }
	}
	/* the GPU's line buffers as its code leaves them (the next program may start on them): r16 = the source's last
	 * line, the output buffer = that line faded, the other = line `lines` of srcA (fetched ahead) */
	if (lines && (b15 & 0xFFFF7000u) == 0xF03000u && (b16 & 0xFFFF7000u) == 0xF03000u && (b17 & 0xFFFF7000u) == 0xF03000u) {
		u32 fin15 = (lines & 1) ? b17 : b15, fin17 = (lines & 1) ? b15 : b17, b = width * 2u;
		u32 la = (srcA & 0xFFFFF8u) + lines * 640u, l5 = src + (lines - 1) * 640u;
		if ((b16 & 0xFFF) + b <= 0x1000) for (i = 0; i < b; i++) gpu_ram[(b16 & 0xFFF) + i] = jag_ram[l5 + i];
		if ((fin17 & 0xFFF) + b <= 0x1000) for (i = 0; i < n; i++) { u32 v = fade(JG_LD32(jag_ram + l5 + 4 * i), k); JG_ST32(gpu_ram + (fin17 & 0xFFF) + 4 * i, v); }
		if ((fin15 & 0xFFF) + b <= 0x1000 && la + b <= 0x200000u) for (i = 0; i < b; i++) gpu_ram[(fin15 & 0xFFF) + i] = jag_ram[la + i];
	}
	gpu_native_calls++;
	gpu_native_longs += lines * n;
	gpu_native_px += 3u * lines * width;     /* two lines in, one out per line */
	return 1;
}
