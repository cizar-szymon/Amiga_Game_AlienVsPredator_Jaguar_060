/* QUICK start: skip the hall of fame, title, main menu and character selection; NewTitle ($875C) goes straight to
 * its end (.select tail at $88DC: in_select, title_list, BuildList, VSync, InitFiles) with a fixed player type.
 * Patch of the RAM code after the boot inflate (before `jmp $8000`).  ptype: 0 marine, 4 alien, 8 predator.
 * Returns 1 when patched (the code matched), 0 otherwise. */
#ifndef AVP_QUICK_H
#define AVP_QUICK_H
#include <string.h>

static int avp_quick_patch(unsigned char *ram, int ptype)
{
	/* at $877A: clr.b allow_reset ; jsr $8DF0 (readpad) ... */
	static const unsigned char was[12] = { 0x42, 0x39, 0x00, 0x02, 0xEE, 0x77, 0x4E, 0xB9, 0x00, 0x00, 0x8D, 0xF0 };
	static const unsigned char tail[6] = { 0x33, 0xC0, 0x00, 0x02, 0xF1, 0xDA };   /* $88D6 move.w d0,player_type */
	unsigned char p[20] = {
		0x13, 0xFC, 0x00, 0xFF, 0x00, 0x02, 0xEE, 0x77,    /* move.b #$FF,allow_reset */
		0x33, 0xFC, 0x00, 0x00, 0x00, 0x02, 0xF1, 0xDA,    /* move.w #ptype,player_type */
		0x60, 0x00, 0x01, 0x50 };                         /* bra.w $88DC */
	if (memcmp(ram + 0x877A, was, sizeof was) || memcmp(ram + 0x88D6, tail, sizeof tail)) return 0;
	p[11] = (unsigned char)ptype;
	memcpy(ram + 0x877A, p, sizeof p);
	return 1;
}
#endif
