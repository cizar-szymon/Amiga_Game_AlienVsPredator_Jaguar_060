/* maze_test - run the C maze renderer on a BigPEmu RAM dump and compare with a reference frame
 * (a RAM image written by tools/jagemu/gpusim, screen at gpu_build_scrn).
 *   maze_test RAMDUMP ROM.j64 REF.bin STAGE [-pos X Y ANGLE] [-out frame.bin]
 *   STAGE: ceiling (reference made with gpusim -stopat 0xF03060)
 * -pos: hex values put into the view (the reference must be made with the same -poke values).
 * Prints the number of different pixels; exit code 0 = identical. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/maze.h"

static uint8_t *load(const char *name, uint32_t *size)
{
	FILE *f = fopen(name, "rb");
	uint8_t *b;
	long n;
	if (!f) { fprintf(stderr, "cannot open %s\n", name); exit(2); }
	fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
	b = malloc((size_t)n);
	if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { fprintf(stderr, "cannot read %s\n", name); exit(2); }
	fclose(f);
	if (size) *size = (uint32_t)n;
	return b;
}
static uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

int main(int argc, char **argv)
{
	JagMem m;
	MazeView v;
	MazeTables t;
	uint8_t *ref;
	uint16_t *scr;
	uint32_t build, i;
	const char *out = NULL;
	long diff = 0, first = -1;
	int a;
	if (argc < 5) { fprintf(stderr, "usage: maze_test RAMDUMP ROM REF STAGE [-pos X Y ANG] [-out F]\n"); return 2; }
	m.ram = load(argv[1], NULL);
	m.rom = load(argv[2], &m.rom_size);
	ref = load(argv[3], NULL);
	v.x_pos = be32(m.ram + 0x7FB0);
	v.y_pos = be32(m.ram + 0x7FB4);
	v.angle = be32(m.ram + 0x7FB8);
	v.sin_ang = be32(m.ram + 0x7FA8);
	v.cos_ang = be32(m.ram + 0x7FAC);
	v.maze_width = be32(m.ram + 0x2F1C0);
	v.maze_height = be32(m.ram + 0x2F1C4);
	build = be32(m.ram + 0x7FBC);
	for (a = 5; a < argc; a++) {
		if (!strcmp(argv[a], "-pos") && a + 5 < argc + 2) {
			v.x_pos = (uint32_t)strtoul(argv[a + 1], NULL, 0);
			v.y_pos = (uint32_t)strtoul(argv[a + 2], NULL, 0);
			v.angle = (uint32_t)strtoul(argv[a + 3], NULL, 0);
			a += 3;
			fprintf(stderr, "maze_test: -pos needs sin/cos too; use only with matching -poke of GPUBUF\n");
		} else if (!strcmp(argv[a], "-out")) out = argv[++a];
	}
	{
		const uint8_t *p = m.ram + 0x309EE;
		t.walls = be32(p); t.floors = be32(p + 4); t.wins = be32(p + 8); t.csb_doors = be32(p + 12);
		t.csp_doors = be32(p + 16); t.csw_doors = be32(p + 20); t.bup_doors = be32(p + 24); t.cup_doors = be32(p + 28);
		t.bub_doors = be32(p + 32); t.cub_doors = be32(p + 36); t.win_wlist = be32(p + 40);
	}
	scr = calloc(MAZE_SCREEN_W * MAZE_SCREEN_H, 2);
	if (!strcmp(argv[4], "ceiling")) maze_draw_ceiling(&m, &v, &t, scr);
	else { fprintf(stderr, "unknown stage %s\n", argv[4]); return 2; }
	for (i = 0; i < MAZE_SCREEN_W * MAZE_SCREEN_H; i++) {
		uint16_t r = (uint16_t)((ref[build + 2 * i] << 8) | ref[build + 2 * i + 1]);
		if (r != scr[i]) { if (first < 0) first = (long)i; diff++; }
	}
	if (out) {
		FILE *f = fopen(out, "wb");
		for (i = 0; i < MAZE_SCREEN_W * MAZE_SCREEN_H; i++) { fputc(scr[i] >> 8, f); fputc(scr[i] & 0xFF, f); }
		fclose(f);
	}
	printf("%s: %ld of %d pixels differ", argv[4], diff, MAZE_SCREEN_W * MAZE_SCREEN_H);
	if (first >= 0) printf(" (first at x %ld y %ld)", first % MAZE_SCREEN_W, first / MAZE_SCREEN_W);
	printf("\n");
	return diff ? 1 : 0;
}
