/* maze_fast.h - maze renderer routines written directly in C, run instead of the translated GPU code */
#ifndef MAZE_FAST_H
#define MAZE_FAST_H

extern int maze_native_mask;     /* bit 0: DrawCeiling, bit 1: DrawWalls */
extern int maze_native_poison;   /* test: garbage in the main GPU registers after a native routine */
extern long maze_native_calls, maze_native_slow;
extern long maze_wall_kinds[16];  /* DrawColumn calls per wall kind: plain win csb csp csw bup cup bub cub unknown singles */
void maze_native_set(int mask);  /* 0 = everything through the GPU code */
int maze_native_hook(u32 pc);    /* gpu_native_fn */
/* floor and ceiling drawn after the walls, only where no wall column covers them (maze_fast.c) */
extern int maze_floor_defer, maze_fd_pending;
extern long maze_fd_px, maze_fd_px_drawn;
extern u32 maze_ticks[4];
extern u32 maze_cov[][8];
extern u8 *maze_cov_scr;
extern int maze_cov_any;
void maze_floor_flush(void);
/* wall textures copied by columns (maze_walls.c) */
extern int maze_tex_cols;
extern long maze_tex_built, maze_tex_stale, maze_tex_px;
void maze_tex_reset(void);   /* a level starts (InitMaze): the copies are no longer valid */

#endif
