/* Runtime for the Jaguar GPU code of AvP translated to C (tools/gpu2c.py -> gpu_code.c):
 * GPU registers and flags, GPU local RAM, memory access, blitter.  C99, no FPU, no 64-bit. */
#ifndef JAG_GPU_H
#define JAG_GPU_H

#include <stdint.h>

typedef uint32_t u32;
typedef int32_t s32;
typedef uint16_t u16;
typedef int16_t s16;
typedef uint8_t u8;
typedef int8_t s8;

typedef struct {
	u32 r[32], a[32];      /* current bank, alternate bank */
	int z, n, c;           /* flags */
	u32 acc, remain;
	int stop;              /* set by a write to G_CTRL without the GO bit */
} GpuState;

extern GpuState gpu;
extern u32 gpu_regpage, gpu_hidata;
extern int gpu_flags_wr, gpu_bank_swap;

/* memory: main RAM (2 MB), cartridge ROM at $800000, GPU RAM $F03000 (+ $F0B000 32-bit alias) */
extern u8 *jag_ram;
extern const u8 *jag_rom;
extern u32 jag_rom_size;
extern int jag_rom_c00;          /* 1: $C00000-$C00FFF reads ROM $BFD000 (Amiga port: the CIA page is not mapped) */
extern u8 gpu_ram[0x1000];

/* overlays: RAM address of the code of base code (0) and overlays 1..7; current overlay in GPU RAM */
extern u32 gpu_overlay_src[8];
extern int gpu_overlay;
extern int gpu_overlay_any;
extern u32 gpu_overlay_last_src, gpu_overlay_last_len;   /* last blit into $F0B220 (overlay area) */   /* 1: overlay blits from anywhere allowed (interpreter, whole machine) */

u8 g_rd8(u32 a);
u16 g_rd16(u32 a);
u32 g_rd32(u32 a);
void g_wr8(u32 a, u8 v);
void g_wr16(u32 a, u16 v);
void g_wr32(u32 a, u32 v);

/* inline fast paths for main RAM and GPU RAM, everything else through the functions above */
#if defined(__mc68000__) || defined(__BIG_ENDIAN__) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
#define JG_LD32(p) (*(const u32 *)(p))
#define JG_LD16(p) (*(const u16 *)(p))
#define JG_ST32(p, v) (*(u32 *)(p) = (v))
#define JG_ST16(p, v) (*(u16 *)(p) = (u16)(v))
#else
#define JG_LD32(p) (((u32)(p)[0] << 24) | ((u32)(p)[1] << 16) | ((u32)(p)[2] << 8) | (p)[3])
#define JG_LD16(p) ((u16)(((p)[0] << 8) | (p)[1]))
#define JG_ST32(p, v) ((p)[0] = (u8)((v) >> 24), (p)[1] = (u8)((v) >> 16), (p)[2] = (u8)((v) >> 8), (p)[3] = (u8)(v))
#define JG_ST16(p, v) ((p)[0] = (u8)((v) >> 8), (p)[1] = (u8)(v))
#endif
extern u32 gpu_blit_regs[0x40];      /* $F02200.. */
#ifdef GPU_MEMTRACK                    /* PC tool: which 256-byte pages of RAM / ROM the GPU code and blitter touch */
extern u8 gmt_r[0x2000], gmt_w[0x2000], gmt_rom[0x4000];
#define GMT_R(a) (gmt_r[((a) & 0x1FFFFF) >> 8] = 1)
#define GMT_W(a) (gmt_w[((a) & 0x1FFFFF) >> 8] = 1)
#define GMT_ROM(a) (gmt_rom[((a) & 0x3FFFFF) >> 8] = 1)
void gmt_range(u8 *map, u32 off, u32 len);
#else
#define GMT_R(a) ((void)0)
#define GMT_W(a) ((void)0)
#define GMT_ROM(a) ((void)0)
#endif
void gpu_blit_go(u32 cmd);
static inline u32 G_RD32(u32 a)
{
	if (a < 0x200000) { GMT_R(a); return JG_LD32(jag_ram + (a & ~3u)); }
	if ((a & 0xFFFF7000u) == 0xF03000) return JG_LD32(gpu_ram + (a & 0xFFC));
	if (a == 0xF02238) return 1;                                     /* blitter idle (blits are synchronous) */
	return g_rd32(a);
}
static inline u32 G_RD16(u32 a)
{
	if (a < 0x200000) { GMT_R(a); return JG_LD16(jag_ram + (a & ~1u)); }
	if ((a & 0xFFFF7000u) == 0xF03000) return JG_LD16(gpu_ram + (a & 0xFFE));    /* GPU RAM and its alias $F0B000 */
	return g_rd16(a);
}
static inline u32 G_RD8(u32 a)
{
	if (a < 0x200000) { GMT_R(a); return jag_ram[a]; }
	if ((a & 0xFFFF7000u) == 0xF03000) return gpu_ram[a & 0xFFF];
	return g_rd8(a);
}
static inline void G_WR32(u32 a, u32 v)
{
	if (a < 0x200000) { u8 *p = jag_ram + (a & ~3u); GMT_W(a); JG_ST32(p, v); return; }
	if ((a & 0xFFFF7000u) == 0xF03000) { u8 *p = gpu_ram + (a & 0xFFC); JG_ST32(p, v); return; }
	if ((a & 0xFFFFFF00u) == 0xF02200) {                                 /* blitter registers */
		gpu_blit_regs[(a >> 2) & 0x3F] = v;
		if ((a & 0xFC) == 0x38) gpu_blit_go(v);
		return;
	}
	g_wr32(a, v);
}
static inline void G_WR16(u32 a, u32 v)
{
	if (a < 0x200000) { u8 *p = jag_ram + (a & ~1u); GMT_W(a); JG_ST16(p, v); return; }
	if ((a & 0xFFFF7000u) == 0xF03000) { u8 *p = gpu_ram + (a & 0xFFE); JG_ST16(p, v); return; }
	g_wr16(a, (u16)v);
}

void gpu_fail(const char *what, u32 addr);
extern const char *gpu_fail_what; extern u32 gpu_fail_addr; extern int gpu_failed;
#ifdef GPU_QUIET
#define GPU_LOG(x) ((void)0)
#else
#define GPU_LOG(x) (fprintf x)
#endif
/* optional hooks for addresses outside RAM / ROM / GPU / blitter (whole machine on PC); write returns 1 if handled */
extern u32 (*gpu_io_rd32)(u32 a);
extern int (*gpu_io_wr32)(u32 a, u32 v);
extern u32 (*gpu_io_rd)(u32 a, int size);          /* 8/16-bit */
extern int (*gpu_io_wr)(u32 a, u32 v, int size);
void gpu_init_runtime(u8 *ram, const u8 *rom, u32 rom_size);
/* copy the base code to GPU RAM (ResetMGPU / trans_base) */
void gpu_load_base(u32 src, u32 len);
int gpu_maze_code_ready(u32 pc);
void gpu_code_overlays(void);   /* generated (gpu_code.c): overlay sources */

/* generated: run GPU code from pc until it stops itself */
void gpu_run(u32 pc);
/* a jump to gpu_native_pc or gpu_probe_pc calls gpu_native_fn(pc); a nonzero result = the routine is done (rts) */
extern u32 gpu_native_pc, gpu_native_pc2, gpu_probe_pc;
extern int (*gpu_native_fn)(u32 pc);
extern void (*gpu_blit_hook)(u32 a1base, u32 a2base);
extern void (*gpu_poll_hook)(void);
#define GPU_BT_TAB 24
struct gpu_bt_row { u32 cmd, n, ticks, px, a1, a2, cnt; int kind; };   /* measurements (gpu_clock set, gpu_bt_tab_on) */
extern struct gpu_bt_row gpu_bt_tab[GPU_BT_TAB];
extern int gpu_bt_tab_on;
extern u8 gpu_clampt[768];      /* gpu_clampt[256 + v] = v clamped to 0..255 (SRCSHADE) */

extern long gpu_blits, gpu_div0;
extern u32 gpu_divoff;
u32 gpu_divide(u32 d, u32 s, u32 *rem);
extern int gpu_blit_off, gpu_blit_slow, gpu_blit_skip, gpu_blit_pad;
extern long gpu_blits_fast;
/* JRISC interpreter (jag_gpuint.c): GPU programs not translated to C */
int gpu_interp_run(u32 pc, long limit);
void gpu_interp_start(u32 pc);
int gpu_interp_slice(long limit);   /* 0 running, 1 stopped, <0 error */
int gpu_interp_running(void);
void gpu_interp_stop(void);
extern void (*gpu_int_jump_hook)(u32 target);   /* jump (Rn) targets of the interpreter, for tools */
extern long gpu_int_icount;
extern u32 gpu_int_pc;
extern int gpu_spin_yield;
extern long gpu_int_spins;

/* RGB=ON: the maze screens ($95C00 and $B9600, 320x228x16) written in RGB565 (through jag_rgb_lut[v >> jag_rgb_sh])
 * while the maze GPU programs run; the Object Processor shows a screen marked in jag_rgb_buf without converting it */
#define JAG_SCR0 0x95C00u
#define JAG_SCR1 0xB9600u
#define JAG_SCR_END 0xDD000u
extern int jag_rgb, jag_rgb_on, jag_rgb_sh;
extern const u16 *jag_rgb_lut;
extern u8 jag_rgb_buf[2];
extern unsigned long jag_rgb_reads;   /* test: reads of a marked screen by the blitter (must stay 0) */
static inline const u16 *jag_rgb_dst(u32 a)   /* a = RAM address written by the blitter: the table or NULL */
{
	a &= 0xFFFFFF;
	if (a < JAG_SCR0 || a >= JAG_SCR_END) return 0;
	jag_rgb_buf[a >= JAG_SCR1] = (u8)jag_rgb_on;
	return jag_rgb_on ? jag_rgb_lut : 0;
}
void jag_rgb_begin(void);
void jag_rgb_end(void);
#endif
