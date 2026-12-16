/* maze_int.h - shared by the maze routines written in C (maze_fast.c: DrawCeiling, maze_walls.c: DrawWalls):
 * blitter register names, GPU arithmetic, helpers */
#ifndef MAZE_INT_H
#define MAZE_INT_H
#include "jag_gpu.h"

/* blitter registers (offset from $F02200) */
#define B(o) gpu_blit_regs[(o) >> 2]
#define R_A1BASE  0x00
#define R_A1FLAGS 0x04
#define R_A1PIX   0x0C
#define R_A1FPIX  0x18
#define R_A1INC   0x1C
#define R_A1FINC  0x20
#define R_A2BASE  0x24
#define R_A2FLAGS 0x28
#define R_A2PIX   0x30
#define R_CMD     0x38
#define R_COUNT   0x3C
#define R_PATD    0x68
#define R_IINC    0x70

#define CMD_FILL  0x00010800u    /* PATDSEL|DSTA2 */
#define CMD_TEX   0x41802801u    /* SRCEN|DSTA2|LFU_SOURCE|SRCSHADE|ZBUFF */
#define A2F_LINE  0x00014220u    /* PITCH1|PIXEL16|SCREEN_WIDTH|XADD1|YADD0 */
#define A1F_TEX   0x00033820u    /* PITCH1|PIXEL16|SPRITE_WIDTH(128)|XADDINC */
#define A2F_BAND  0x00004220u    /* PITCH1|PIXEL16|SCREEN_WIDTH */

#define SCREEN_PIXWIDTH 320
#define SCREEN_HEIGHT 228
#define DEPTH_CENTRE 0x4000
#define DEPTH_SCALE (-0x10)
#define CLEAR_LINES 8            /* ($8000*64)/Z_MAX */

static inline u32 mult(u32 a, u32 b) { return (a & 0xFFFF) * (b & 0xFFFF); }
static inline s32 imult(u32 a, u32 b) { return (s32)(s16)a * (s32)(s16)b; }
static inline u32 divu(u32 d, u32 s) { return s ? d / s : 0xFFFFFFFFu; }
#define NEG(v) (((u32)(v)) >> 31)
static inline u32 absu(u32 v) { return (v & 0x80000000u) ? 0u - v : v; }

/* R1_Z2IINC (MAZE1.INC) */
static inline u32 z2iinc(u32 r1)
{
	r1 -= DEPTH_CENTRE;
	r1 >>= 8;
	r1 = (u32)imult((u32)DEPTH_SCALE, r1);
	r1 <<= 8;
	r1 += DEPTH_CENTRE;
	r1 <<= 8;
	r1 >>= 8;
	return r1;
}

/* the operand of a movei in GPU RAM (values patched per level, constants of the code) */
static inline u32 movei_at(u32 a) { const u8 *p = gpu_ram + (a & 0xFFF); return JG_LD16(p + 2) | ((u32)JG_LD16(p + 4) << 16); }

int maze_draw_walls(void);         /* maze_walls.c */

#endif
