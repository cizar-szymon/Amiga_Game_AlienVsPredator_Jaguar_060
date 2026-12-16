/* Whole-frame OP from a native RAM dump (2 MB RAM + 1 KB TOM + 512 B CLUT): opdump DUMP ROM OUT.ppm */
#include <stdio.h>
#include <stdlib.h>
#include "../src/jag_hw.h"
static u16 fb[400 * 300];
int main(int argc, char **argv)
{
	static u8 d[0x200000 + 0x600];
	static u8 rom[0x400000];
	FILE *f = fopen(argv[1], "rb"); fread(d, 1, sizeof d, f); fclose(f);
	f = fopen(argv[2], "rb"); fread(rom, 1, sizeof rom, f); fclose(f);
	gpu_init_runtime(d, rom, sizeof rom);
	jhw_tom = d + 0x200000; jhw_clut = d + 0x200400;
	printf("VMODE %04X OLP %02X%02X%02X%02X -> %d\n", jhw_vmode(), jhw_tom[0x22], jhw_tom[0x23], jhw_tom[0x20], jhw_tom[0x21], jhw_op_frame(fb, 400, 400, 300, 0, 0));
	f = fopen(argv[3], "wb"); fprintf(f, "P6\n400 300\n255\n");
	for (int i = 0; i < 400 * 300; i++) { u16 c = fb[i]; fputc((c >> 11) << 3, f); fputc(((c >> 5) & 63) << 2, f); fputc((c & 31) << 3, f); }
	fclose(f);
	return 0;
}
