/* avp_snd.h - the sound mixer of AvP (Jaguar) written in C: what the game's DSP program ("fulsyn", $F1B000) does
 * with the voice table at $F1BC00, without the DSP.  docs/PORTING.md 5s. */
#ifndef AVP_SND_H
#define AVP_SND_H
#include "jag_gpu.h"

#define AVP_SND_RATE 20774       /* output samples per second of the original (SCLK 19) */

/* dsp_ram: the 8 KB at $F1B000 (voice table at +$C00, UEBERVOL at +$B40); rom: the cartridge ($800000);
 * ram: the 2 MB of the Jaguar (music samples may be there) */
void avp_snd_init(u8 *dsp_ram, const u8 *rom, u32 rom_size, const u8 *ram);
/* the wave tables of the Jaguar's sound chip ($F1D000..$F1DFFF, 4 KB; from a console / emulator memory dump) for the
 * FM voices; without them those voices are silent but still end in time */
void avp_snd_set_wave(const u8 *rom4k);
/* the DSP timer's registers as the game last wrote them ($F10000 prescaler, $F10002 divider): the music sequencer runs
 * while both are not 0; call before avp_snd_mix */
void avp_snd_timer(u32 jpit1, u32 jpit2);
extern long avp_snd_ticks, avp_snd_notes;
/* n stereo samples (16 bit signed, clamped) of all voices; the voice entries are updated as the DSP does it
 * (position, and type $FFFFFFFC when a voice ends) */
void avp_snd_mix(s16 *left, s16 *right, int n);
extern int avp_snd_music_mute;   /* 1: the voices of the Jaguar's music not mixed (other music plays) */
extern long avp_snd_voices_mixed, avp_snd_unknown;   /* voice blocks mixed; voices of a type not played (FM) */
#endif
