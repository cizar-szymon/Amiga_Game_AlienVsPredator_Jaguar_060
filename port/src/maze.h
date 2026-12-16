/* Maze renderer of Alien vs Predator (Jaguar), rewritten in C from the GPU code MAZE1-MAZE3.GAS.
 * Step 1: exact translation (same integer arithmetic as the GPU and the blitter), checked pixel by pixel
 * against tools/jagemu/gpusim (the original GPU code).  C99, no FPU, no 64-bit arithmetic. */
#ifndef MAZE_H
#define MAZE_H

#include <stdint.h>

#define MAZE_SCREEN_W 320
#define MAZE_SCREEN_H 228

/* Jaguar memory as the game sees it: main RAM (2 MB at 0) and the cartridge ROM (at $800000). */
typedef struct {
	uint8_t *ram;
	const uint8_t *rom;
	uint32_t rom_size;
} JagMem;

/* What the 68k hands to the GPU each frame (NextFrame in MAZE.S, GPUBUF $7F80). */
typedef struct {
	uint32_t x_pos, y_pos;      /* 16.16, 1.0 = one maze block */
	uint32_t angle;             /* centre_angle, $40000000 = 90 degrees */
	uint32_t sin_ang, cos_ang;  /* 17.15 */
	uint32_t maze_width, maze_height;
} MazeView;

/* Level tables (bss of LEVELS.S, set when a level is loaded): addresses of the wall picture sets. */
typedef struct {
	uint32_t walls, floors, wins, csb_doors, csp_doors, csw_doors, bup_doors, cup_doors, bub_doors, cub_doors;
	uint32_t win_wlist, csb_wlist, csw_wlist, bub_wlist, cub_wlist;
} MazeTables;

/* screen: 320 x 228 CRY16 pixels */
void maze_draw_ceiling(const JagMem *m, const MazeView *v, const MazeTables *t, uint16_t *screen);

#endif
