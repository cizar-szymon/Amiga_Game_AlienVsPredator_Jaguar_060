/* Jaguar hardware for the native port: TOM / JERRY registers, CLUT, pad matrix, 93C46 EEPROM and a whole-frame
 * Object Processor (no write-back into the game's list).  C99, no 64-bit, no FPU.  The PC reference machine
 * (port/pc/jagpc.c) has its own per-line OP with write-back; both must give the same picture. */
#ifndef JAG_HW_H
#define JAG_HW_H
#include "jag_gpu.h"

/* pad keys */
enum { JK_UP, JK_DOWN, JK_LEFT, JK_RIGHT, JK_A, JK_B, JK_C, JK_PAUSE, JK_OPTION,
       JK_0, JK_1, JK_2, JK_3, JK_4, JK_5, JK_6, JK_7, JK_8, JK_9, JK_STAR, JK_HASH, JK_N };
extern volatile u8 jhw_keys[JK_N];

/* registers $F00000-$F1FFFF without GPU RAM ($F03000) / DSP RAM ($F1B000) when those are plain memory */
u32 jhw_read(u32 a, int size);
void jhw_write(u32 a, u32 v, int size);

/* GPU start (68k wrote G_CTRL with GO); set by the platform */
extern void (*jhw_gpu_go)(u32 pc);
extern u32 jhw_gpu_pc;
extern int (*jhw_gpu_running)(void);

/* TOM interrupt state: VBlank enable and pending */
extern u16 jhw_int1_enable, jhw_int1_pending;
extern volatile u16 jhw_jpit[2];   /* DSP timer 1 registers $F10000 / $F10002 (music tick) */
extern u8 *jhw_dsp_ram;
extern u8 *jhw_tom, *jhw_clut;          /* $F00000 (1 KB) and CLUT (512 B); the PC reference points them at its own */                  /* 8 KB, may be mapped as memory for the 68k */

/* EEPROM contents (64 words); jhw_ee_dirty set after a write */
extern u16 jhw_ee[64];
extern volatile int jhw_ee_dirty;

/* VMODE and the visible area (half-lines) from the game's registers */
u16 jhw_vmode(void);

/* Object Processor: whole frame into out (RGB565, big endian words), w x h pixels from line buffer x0 and
 * half-line vc0 (2 half-lines per output line).  Returns 0 if video is off. */
extern int jhw_op_skip;
extern int jhw_op_smooth;   /* scaled objects glide between the game's steps (option) */
extern u32 jhw_vbl;         /* VBlanks so far, for jhw_op_smooth */
extern int jhw_hud_mini;   /* 1: own HUD layout (energy, score, tracker, selected weapon) */
/* measurements: if set, each bitmap object draw is timed with this clock into jhw_op_prof (by object address) */
extern u32 (*jhw_op_clock)(void);
struct jhw_op_prof { u32 addr, ticks, calls; };
extern struct jhw_op_prof jhw_op_prof[32];
extern int jhw_op_prof_kind;
int jhw_op_frame(u16 *out, int pitch_words, int w, int h, int x0, int vc0);
u32 jhw_op_sig(void);   /* list pointer, VMODE, 1 KB of the list, CLUT: same = the same picture if no pixel changed */
/* rebuild the CRY/RGB16 -> RGB565 table if VMODE changed (called by jhw_op_frame) */

#endif
