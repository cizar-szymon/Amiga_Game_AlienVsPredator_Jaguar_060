//__BIGPEMU_SCRIPT_MODULE__
//__BIGPEMU_META_DESC__		"AvP Amiga port: measure game frame rate, dump RAM (reference)."
//__BIGPEMU_META_AUTHOR__	"AvP Warp port"

// Copy to BigPEmu Scripts/ (dev build compiles it), enable it (ScriptsEnabled), DISABLE the
// stock "avp" script (it writes its own VB count into min_frames). Run in PAL mode.
//
// The script plays by itself: until the game runs it presses A and left in turn every 2 s
// (title menu, character select: left turns the carousel from the alien); once in the maze it stands still for STAND vbl, then
// walks forward and turns (WALK vbl), and stops logging.
// Output in the user data dir (%APPDATA%\BigPEmu):
//   avp_measure.txt  - every 50 vbl: vbl, frames, resets, game frames in the window,
//                      in_title, in_select, level, player, min_frames, phase, pad
//   avp_ram_stand.bin, avp_ram_walk.bin - 2 MB RAM ($000000-$1FFFFF) during each phase
// frames = VBL interrupts counted by the game, resets = game frame swaps (MAZE/MAZESCRN.S);
// addresses from RDB.SYM (Rebellion's build of 9.9.1994 = cart + 52 bytes).

#include "bigpcrt.h"

#define AVP_HASH        0x1BCB3230DB41AA47ULL   /* same as stock avp_common.h */
#define A_IN_TITLE      0x0002EE58              /* u8 */
#define A_IN_SELECT     0x0002EE59              /* u8 */
#define A_MIN_FRAMES    0x0002EEA0              /* u16 */
#define A_FRAMES        0x0002F544              /* u32 */
#define A_RESETS        0x0002F548              /* u32 */
#define A_CUR_LEVEL     0x0002F5AA              /* u16 */
#define A_PLAYER_TYPE   0x0002F1DA              /* u16 */
#define A_IN_PAUSE      0x0002F378              /* u8, MAZESCRN in_pause */
#define A_GAME_OVER     0x00030A62              /* u16 */
#define DUMPAT          200                     /* vbl into the phase */
#ifndef MENU_DIR
#define MENU_DIR        JAG_BUTTON_L            /* L: marine? R otherwise */
#endif
#define LOGP            50
#define STAND           1500                    /* 30 s PAL */
#define WALK            1500
#define GIVEUP          15000                   /* 5 min: stop pressing, keep logging */

enum { PH_MENU, PH_STAND, PH_WALK, PH_DONE };

static int sLoadEv = -1, sFrameEv = -1, sInputEv = -1;
static uint32_t sPrevRs, sLastChange;
static uint32_t sActive, sVbl, sLastResets, sPhase, sPhaseStart, sInGameCnt, sPad, sDumped;
static uint64_t sFh;

static void logs(const char *s)
{
	if (sFh) fs_write(s, strlen(s), sFh);
}

static void dump_ram(const char *name)
{
	static uint8_t buf[0x10000];
	uint64_t fh = fs_open_user(name, 1);
	if (!fh) return;
	for (uint32_t a = 0; a < 0x200000; a += sizeof(buf))
	{
		bigpemu_jag_sysmemread(buf, a, sizeof(buf));
		fs_write(buf, sizeof(buf), fh);
	}
	fs_close(fh);
	char line[96];
	sprintf(line, "# dumped %s at vbl %u\n", name, sVbl);
	logs(line);
}

static uint32_t on_sw_loaded(const int h, void *p)
{
	sActive = (bigpemu_get_loaded_fnv1a64() == AVP_HASH);
	sPrevRs = sLastChange = 0;
	sVbl = sLastResets = sPhaseStart = sInGameCnt = sPad = sDumped = 0;
	sPhase = PH_MENU;
	if (sActive && !sFh)
	{
		sFh = fs_open_user("avp_measure.txt", 1);
		logs("vbl frames resets dresets in_title in_select level player min_frames phase pad in_pause game_over\n");
	}
	printf_notify("avp_measure: %s", sActive ? "AvP found, logging" : "not AvP");
	return 0;
}

static uint32_t on_emu_frame(const int h, void *p)
{
	if (!sActive || !sFh) return 0;
	++sVbl;
	const uint8_t inTitle = bigpemu_jag_read8(A_IN_TITLE);
	const uint8_t inSelect = bigpemu_jag_read8(A_IN_SELECT);
	const uint32_t rs = bigpemu_jag_read32(A_RESETS);

	/* in the maze: game frames are being swapped and no title / select screen is up */
	if (rs != sPrevRs) { sPrevRs = rs; sLastChange = sVbl; }
	if (sPhase == PH_MENU)
	{
		sInGameCnt = (sVbl - sLastChange < 12 && !inTitle && !inSelect) ? sInGameCnt + 1 : 0;
	}
	switch (sPhase)
	{
	case PH_MENU:
		/* A held for 6 vbl every 100 vbl */
		/* A and (MENU_DIR) alternately: the title menu ignores left/right, the character
		   select turns its carousel (alien is the default) */
		sPad = 0;
		if (sVbl < GIVEUP && sVbl % 100 < 6)
			sPad = (sVbl % 200 < 100) ? (1u << JAG_BUTTON_A) : (1u << MENU_DIR);
		if (sInGameCnt >= 100) { sPhase = PH_STAND; sPhaseStart = sVbl; sPad = 0; logs("# in game\n"); }
		break;
	case PH_STAND:
		sPad = 0;
		if (sVbl - sPhaseStart == DUMPAT && !(sDumped & 1)) { dump_ram("avp_ram_stand.bin"); sDumped |= 1; }
		if (sVbl - sPhaseStart >= STAND) { sPhase = PH_WALK; sPhaseStart = sVbl; logs("# walk\n"); }
		break;
	case PH_WALK:
	{
		const uint32_t t = sVbl - sPhaseStart;
		/* forward 2 s, turn right 1 s, repeat */
		sPad = (t % 150 < 100) ? (1u << JAG_BUTTON_U) : (1u << JAG_BUTTON_R);
		if (t == DUMPAT && !(sDumped & 2)) { dump_ram("avp_ram_walk.bin"); sDumped |= 2; }
		if (t >= WALK) { sPhase = PH_DONE; sPad = 0; logs("# done\n"); }
		break;
	}
	default:
		sPad = 0;
		break;
	}

	if (sVbl % LOGP == 0)
	{
		char line[192];
		sprintf(line, "%u %u %u %u %u %u %u %u %u %u %x %u %u\n", sVbl, bigpemu_jag_read32(A_FRAMES), rs,
			rs - sLastResets, (uint32_t)inTitle, (uint32_t)inSelect,
			(uint32_t)bigpemu_jag_read16(A_CUR_LEVEL), (uint32_t)bigpemu_jag_read16(A_PLAYER_TYPE),
			(uint32_t)bigpemu_jag_read16(A_MIN_FRAMES), sPhase, sPad,
			(uint32_t)bigpemu_jag_read8(A_IN_PAUSE), (uint32_t)bigpemu_jag_read16(A_GAME_OVER));
		logs(line);
		sLastResets = rs;
	}
	return 0;
}

static uint32_t on_input_frame(const int h, void *pEventData)
{
	if (!sActive) return 0;
	TBigPEmuInputFrameParams *pParams = (TBigPEmuInputFrameParams *)pEventData;
	if (pParams->mInputCount > 0)
	{
		pParams->mpInputs->mButtons |= sPad;
	}
	return 0;
}

void bigp_init()
{
	void *pMod = bigpemu_get_module_handle();
	sLoadEv = bigpemu_register_event_sw_loaded(pMod, on_sw_loaded);
	sFrameEv = bigpemu_register_event_emu_thread_frame(pMod, on_emu_frame);
	sInputEv = bigpemu_register_event_input_frame(pMod, on_input_frame);
}

void bigp_shutdown()
{
	void *pMod = bigpemu_get_module_handle();
	bigpemu_unregister_event(pMod, sLoadEv);
	bigpemu_unregister_event(pMod, sFrameEv);
	bigpemu_unregister_event(pMod, sInputEv);
	if (sFh) { fs_close(sFh); sFh = 0; }
}
