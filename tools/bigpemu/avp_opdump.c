//__BIGPEMU_SCRIPT_MODULE__
//__BIGPEMU_META_DESC__		"AvP Amiga port: dump the Object Processor state (RAM, TOM, CLUT) every few frames of the intro."
//__BIGPEMU_META_AUTHOR__	"AvP Warp port"

// Copy to BigPEmu Scripts/, enable it (ScriptsEnabled). From emulator frame FROM to TO, every STEP frames, writes
// avp_op_NNNNN.op (RAM 2 MB, TOM $F00000 1 KB, CLUT $F00400 512 B: the layout of jagpc -opdump, read by op_test)
// into the user data dir (%APPDATA%\BigPEmu\ScriptData), then avp_op_done.txt.

#include "bigpcrt.h"

#define AVP_HASH 0x1BCB3230DB41AA47ULL
#define FROM 100
#define TO   700
#define STEP 4

static int sLoadEv = -1, sFrameEv = -1;
static uint32_t sActive, sFrames, sDone;

static uint32_t on_sw_loaded(const int eventHandle, void *pEventData)
{
	sActive = (bigpemu_get_loaded_fnv1a64() == AVP_HASH);
	sFrames = 0; sDone = 0;
	return 0;
}

static void dump(uint32_t n)
{
	static uint8_t buf[0x10000];
	char name[64];
	uint64_t fh;
	sprintf(name, "avp_op_%05u.op", n);
	fh = fs_open_user(name, 1);
	if (!fh) return;
	for (uint32_t a = 0; a < 0x200000; a += sizeof(buf))
	{
		bigpemu_jag_sysmemread(buf, a, sizeof(buf));
		fs_write(buf, sizeof(buf), fh);
	}
	for (uint32_t a = 0; a < 0x600; a += 4)
	{
		const uint32_t v = bigpemu_jag_read32(0xF00000 + a);
		buf[a] = (uint8_t)(v >> 24); buf[a + 1] = (uint8_t)(v >> 16); buf[a + 2] = (uint8_t)(v >> 8); buf[a + 3] = (uint8_t)v;
	}
	fs_write(buf, 0x600, fh);
	fs_close(fh);
}

static uint32_t on_emu_frame(const int eventHandle, void *pEventData)
{
	if (!sActive || sDone) return 0;
	++sFrames;
	if (sFrames >= FROM && sFrames <= TO && (sFrames - FROM) % STEP == 0) dump(sFrames);
	if (sFrames > TO)
	{
		uint64_t fh = fs_open_user("avp_op_done.txt", 1);
		if (fh) { fs_write("done\n", 5, fh); fs_close(fh); }
		sDone = 1;
	}
	return 0;
}

void bigp_init()
{
	void *pMod = bigpemu_get_module_handle();
	sLoadEv = bigpemu_register_event_sw_loaded(pMod, on_sw_loaded);
	sFrameEv = bigpemu_register_event_emu_thread_frame(pMod, on_emu_frame);
}

void bigp_shutdown()
{
	void *pMod = bigpemu_get_module_handle();
	bigpemu_unregister_event(pMod, sLoadEv);
	bigpemu_unregister_event(pMod, sFrameEv);
}
