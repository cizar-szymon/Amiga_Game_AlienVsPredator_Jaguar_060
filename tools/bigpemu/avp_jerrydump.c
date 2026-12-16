//__BIGPEMU_SCRIPT_MODULE__
//__BIGPEMU_META_DESC__		"AvP Amiga port: dump Jerry's DSP RAM and wave ROM ($F1B000-$F1DFFF)."
//__BIGPEMU_META_AUTHOR__	"AvP Warp port"

// Copy to BigPEmu Scripts/, enable it (ScriptsEnabled). 300 emulator frames after the game is loaded it writes
// avp_jerry.bin ($3000 bytes from $F1B000: DSP RAM $F1B000-$F1CFFF, wave table ROM $F1D000-$F1DFFF) and
// avp_jerry_done.txt into the user data dir (%APPDATA%\BigPEmu). The wave tables are needed by the port's
// mixer for the FM voices (motion tracker, alarm, music); they are not in the cartridge.

#include "bigpcrt.h"

#define AVP_HASH 0x1BCB3230DB41AA47ULL

static int sLoadEv = -1, sFrameEv = -1;
static uint32_t sActive, sFrames, sDone;

static uint32_t on_sw_loaded(const int eventHandle, void *pEventData)
{
	sActive = (bigpemu_get_loaded_fnv1a64() == AVP_HASH);
	sFrames = 0; sDone = 0;
	return 0;
}

static uint32_t on_emu_frame(const int eventHandle, void *pEventData)
{
	static uint8_t buf[0x3000];
	uint64_t fh;
	if (!sActive || sDone || ++sFrames < 300) return 0;
	sDone = 1;
	for (uint32_t a = 0; a < sizeof(buf); a += 4)
	{
		const uint32_t v = bigpemu_jag_read32(0xF1B000 + a);
		buf[a] = (uint8_t)(v >> 24); buf[a + 1] = (uint8_t)(v >> 16); buf[a + 2] = (uint8_t)(v >> 8); buf[a + 3] = (uint8_t)v;
	}
	fh = fs_open_user("avp_jerry.bin", 1);
	if (fh) { fs_write(buf, sizeof(buf), fh); fs_close(fh); }
	fh = fs_open_user("avp_jerry_done.txt", 1);
	if (fh) { fs_write("done\n", 5, fh); fs_close(fh); }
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
