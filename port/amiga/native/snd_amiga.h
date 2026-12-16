/* snd_amiga.h - sound output of the AvP port on the Amiga: the mixer of port/src/avp_snd.c in its own process,
 * played by Paula (14 bit, registers directly) or AHI. */
#ifndef SND_AMIGA_H
#define SND_AMIGA_H
#include <exec/types.h>

extern int snd_mode;          /* 0 no sound, 1 Paula (default), 2 AHI */
extern int snd_gain;          /* output gain in 1/256 (512 = x2) */
int  snd_start(void);         /* starts the sound process; 0 = no sound (the game goes on without) */
void snd_stop(void);          /* ends it and waits; safe to call when it was never started */
/* for the log */
extern ULONG snd_stat_bufs, snd_stat_underrun, snd_stat_mix_ticks, snd_stat_peak, snd_stat_clip;
extern const char *snd_stat_out;
extern ULONG snd_ur_at[16], snd_ur_n, snd_stat_irq_mix;
#endif
