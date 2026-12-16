/* JRISC (Jaguar GPU) interpreter on the shared memory of jag_gpu.c - for GPU programs that are not translated
 * to C (JPEG decoder, LZW, rgb2cry) and as the reference.  Semantics as tools/jagemu/gpusim (checked with BigPEmu). */
#include <stdio.h>
#include <string.h>
#include "jag_gpu.h"

long gpu_int_icount;
int gpu_spin_yield;      /* 1: leave the slice when the program spins in a short load-compare-jr loop (Amiga port) */
long gpu_int_spins;      /* slices left that way */
u32 gpu_int_pc;
#define hidata gpu_hidata

static int cond(int cc)
{
	if ((cc & 1) && gpu.z) return 0;
	if ((cc & 2) && !gpu.z) return 0;
	if (cc & 0x10) {
		if ((cc & 4) && gpu.n) return 0;
		if ((cc & 8) && !gpu.n) return 0;
	} else {
		if ((cc & 4) && gpu.c) return 0;
		if ((cc & 8) && !gpu.c) return 0;
	}
	return 1;
}
#define ZN(v) (gpu.z = (v) == 0, gpu.n = (int)((v) >> 31))

static void flags_write(u32 v)
{
	if ((v ^ gpu_regpage) & 0x4000) {                  /* REGPAGE: swap the banks */
		u32 t[32];
		memcpy(t, gpu.r, sizeof t); memcpy(gpu.r, gpu.a, sizeof t); memcpy(gpu.a, t, sizeof t);
		gpu_regpage = v & 0x4000;
	}
	g_wr32(0xF02100, v);                              /* flags, the rest of the register for reads */
}

unsigned long gpu_scr_stores;   /* test: GPU stores into the maze screens $95C00-$DCFFF */
#define SCRCHK(a) do { u32 a_ = (a) & 0xFFFFFF; if (a_ >= 0x95C00u && a_ < 0xDD000u) gpu_scr_stores++; } while (0)
static void st32(u32 a, u32 v)
{
	SCRCHK(a);
	if ((a & 0xFFFFFC) == 0xF02100) { flags_write(v); return; }
	if ((a & 0xFFFFFC) == 0xF02118) { hidata = v; return; }
	g_wr32(a, v);
}
static u32 ld32(u32 a)
{
	if ((a & 0xFFFFFC) == 0xF02118) return hidata;
	return g_rd32(a);
}

void (*gpu_int_jump_hook)(u32 target);
static u32 st_pc, st_delay_target;
static int st_delay_pending, st_running;

void gpu_interp_start(u32 pc)
{
	st_pc = pc; st_delay_pending = 0; st_running = 1; gpu.stop = 0;
}
int gpu_interp_running(void) { return st_running; }
void gpu_interp_stop(void) { st_running = 0; }

/* run up to limit instructions; returns 0 = still running, 1 = stopped itself, <0 = error */
int gpu_interp_slice(long limit)
{
	u32 *R = gpu.r, *A = gpu.a;
	u32 pc = st_pc, delay_target = st_delay_target;
	int delay_pending = st_delay_pending;
	long n = 0, last_load = -100;
	u32 spin_tgt = 0;
	int spin_cnt = 0, spin_out = 0;
	if (!st_running) return 1;
	while (!gpu.stop) {
		u32 a = pc;
		u16 w;
		gpu_int_pc = a;
		w = g_rd16(a);
		int op = w >> 10, r1 = (w >> 5) & 31, r2 = w & 31;
		u32 s = R[r1], d = R[r2], res;
		int n1 = r1 ? r1 : 32;
		pc += 2;
		if (n >= limit) { pc = a; break; }
		n++;
		switch (op) {
		case 0: res = d + s; gpu.c = res < d; R[r2] = res; ZN(res); break;
		case 1: { u32 t = d + s + (u32)gpu.c; gpu.c = (t < d) || (gpu.c && t == d); R[r2] = t; ZN(t); } break;
		case 2: res = d + (u32)n1; gpu.c = res < d; R[r2] = res; ZN(res); break;
		case 3: R[r2] = d + (u32)n1; break;
		case 4: res = d - s; gpu.c = s > d; R[r2] = res; ZN(res); break;
		case 5: { u32 t = d - s - (u32)gpu.c; gpu.c = (s > d) || (gpu.c && s == d); R[r2] = t; ZN(t); } break;
		case 6: res = d - (u32)n1; gpu.c = (u32)n1 > d; R[r2] = res; ZN(res); break;
		case 7: R[r2] = d - (u32)n1; break;
		case 8: res = 0u - d; gpu.c = d != 0; R[r2] = res; ZN(res); break;
		case 9: res = d & s; R[r2] = res; ZN(res); break;
		case 10: res = d | s; R[r2] = res; ZN(res); break;
		case 11: res = d ^ s; R[r2] = res; ZN(res); break;
		case 12: res = ~d; R[r2] = res; ZN(res); break;
		case 13: gpu.z = ((d >> r1) & 1) == 0; break;
		case 14: res = d | (1u << r1); R[r2] = res; ZN(res); break;
		case 15: res = d & ~(1u << r1); R[r2] = res; ZN(res); break;
		case 16: res = (d & 0xFFFF) * (s & 0xFFFF); R[r2] = res; ZN(res); break;
		case 17: res = (u32)((s32)(s16)d * (s32)(s16)s); R[r2] = res; ZN(res); break;
		case 18: res = (u32)((s32)(s16)d * (s32)(s16)s); gpu.acc = res; ZN(res); break;
		case 19: R[r2] = gpu.acc; ZN(gpu.acc); break;
		case 20: gpu.acc += (u32)((s32)(s16)d * (s32)(s16)s); ZN(gpu.acc); break;
		case 21: if (s && !gpu_divoff) { R[r2] = d / s; gpu.remain = d % s; } else R[r2] = gpu_divide(d, s, &gpu.remain); break;
		case 22: gpu.c = (int)(d >> 31); res = (d & 0x80000000u) ? 0u - d : d; R[r2] = res; ZN(res); break;
		case 23: { s32 sh = (s32)s; if (sh >= 0) { gpu.c = (int)(d & 1); res = sh >= 32 ? 0 : d >> sh; } else { gpu.c = (int)(d >> 31); res = -sh >= 32 ? 0 : d << -sh; } R[r2] = res; ZN(res); } break;
		case 24: gpu.c = (int)(d >> 31); res = n1 == 32 ? d : d << (32 - n1); R[r2] = res; ZN(res); break;
		case 25: gpu.c = (int)(d & 1); res = n1 >= 32 ? 0 : d >> n1; R[r2] = res; ZN(res); break;
		case 26: { s32 sh = (s32)s; if (sh >= 0) { gpu.c = (int)(d & 1); res = (u32)((s32)d >> (sh > 31 ? 31 : sh)); } else { gpu.c = (int)(d >> 31); res = -sh >= 32 ? 0 : d << -sh; } R[r2] = res; ZN(res); } break;
		case 27: gpu.c = (int)(d & 1); res = (u32)((s32)d >> (n1 > 31 ? 31 : n1)); R[r2] = res; ZN(res); break;
		case 28: { int sh = (int)(s & 31); gpu.c = (int)(d >> 31); res = sh ? (d >> sh) | (d << (32 - sh)) : d; R[r2] = res; ZN(res); } break;
		case 29: { int sh = r1; gpu.c = (int)(d >> 31); res = sh ? (d >> sh) | (d << (32 - sh)) : d; R[r2] = res; ZN(res); } break;
		case 30: res = d - s; gpu.c = s > d; ZN(res); break;
		case 31: { u32 imm = (u32)(((s32)r1 << 27) >> 27); res = d - imm; gpu.c = imm > d; ZN(res); } break;
		case 32: res = (s32)d < 0 ? 0 : (s32)d > 255 ? 255 : d; R[r2] = res; ZN(res); break;              /* sat8 */
		case 33: res = (s32)d < 0 ? 0 : (s32)d > 65535 ? 65535 : d; R[r2] = res; ZN(res); break;          /* sat16 */
		case 34: R[r2] = s; break;
		case 35: R[r2] = (u32)r1; break;
		case 36: A[r2] = s; break;
		case 37: R[r2] = A[r1]; break;
		case 38: R[r2] = (u32)g_rd16(pc) | ((u32)g_rd16(pc + 2) << 16); pc += 4; break;
		case 39: R[r2] = g_rd8(s); break;
		case 40: R[r2] = g_rd16(s); break;
		case 41: R[r2] = ld32(s); last_load = n; break;
		case 42: hidata = ld32(s & ~7u); R[r2] = ld32((s & ~7u) + 4); break;                              /* loadp */
		case 43: R[r2] = ld32(R[14] + 4u * (u32)n1); break;
		case 44: R[r2] = ld32(R[15] + 4u * (u32)n1); break;
		case 45: SCRCHK(s); g_wr8(s, (u8)d); break;
		case 46: SCRCHK(s); g_wr16(s, (u16)d); break;
		case 47: st32(s, d); break;
		case 48: st32(s & ~7u, hidata); st32((s & ~7u) + 4, d); break;                                  /* storep */
		case 49: st32(R[14] + 4u * (u32)n1, d); break;
		case 50: st32(R[15] + 4u * (u32)n1, d); break;
		case 51: R[r2] = a; break;
		case 52: if (cond(r2)) { delay_target = s; delay_pending = 2; if (gpu_int_jump_hook) gpu_int_jump_hook(s); } break;
		case 53: if (cond(r2)) {
				delay_target = pc + 2u * (u32)(((s32)r1 << 27) >> 27); delay_pending = 2;
				/* polling loop: short backward jr over a load (load; cmpq; jr; nop) -> the GPU waits for the 68k / VBlank */
				if (gpu_spin_yield && delay_target < a && a - delay_target <= 8 && n - last_load <= 4) {
					if (delay_target == spin_tgt) { if (++spin_cnt >= 16) spin_out = 1; } else { spin_tgt = delay_target; spin_cnt = 0; }
				}
			} break;
		case 57: break;
		case 58: R[r2] = ld32(R[14] + s); break;
		case 59: R[r2] = ld32(R[15] + s); break;
		case 60: st32(R[14] + s, d); break;
		case 61: st32(R[15] + s, d); break;
		case 62: res = (s32)d < 0 ? 0 : (s32)d > 0xFFFFFF ? 0xFFFFFF : d; R[r2] = res; ZN(res); break;     /* sat24 */
		case 63:
			if (r1 & 1) res = ((d & 0xF000) << 10) | ((d & 0x0F00) << 5) | (d & 0xFF);                      /* unpack */
			else res = ((d >> 10) & 0xF000) | ((d >> 5) & 0x0F00) | (d & 0xFF);                             /* pack */
			R[r2] = res; break;
		default:
			GPU_LOG((stderr, "GPU: opcode %d at %06X not emulated\n", op, a));
			st_running = 0;
			return -2;
		}
		if (delay_pending && --delay_pending == 0) { pc = delay_target; if (spin_out) { gpu_int_spins++; break; } }
	}
	gpu_int_icount += n;
	st_pc = pc; st_delay_target = delay_target; st_delay_pending = delay_pending;
	if (gpu.stop) { st_running = 0; return 1; }
	return 0;
}

/* run from pc until the program stops itself or limit instructions */
int gpu_interp_run(u32 pc, long limit)
{
	int r;
	gpu_interp_start(pc);
	r = gpu_interp_slice(limit);
	if (r == 0) { GPU_LOG((stderr, "GPU: instruction limit at %06X\n", st_pc)); st_running = 0; return -1; }
	return r < 0 ? r : 0;
}
