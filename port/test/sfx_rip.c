/* sfx_rip.c - PC tool: every sound effect of AvP into a WAV file, through the port's mixer (port/src/avp_snd.c).
 *   sfx_rip RAMDUMP ROM OUTDIR NAME:DESC [NAME:DESC ..]      (DESC = descriptor address, hex)
 * A voice is filled from the descriptor as the game's DoEffect does it; a looped effect plays 2 loops more and is
 * then released (StopLoop).  16 bit mono (left channel; the effects are centred), 20774 Hz. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/avp_snd.h"

u8 *jag_ram; const u8 *jag_rom; u32 jag_rom_size;
static u8 dsp[0x2000];
static u32 rd(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static void wr(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static u8 *load(const char *n, u32 *sz)
{
	FILE *f = fopen(n, "rb"); long l; u8 *b;
	if (!f) { fprintf(stderr, "cannot open %s\n", n); exit(2); }
	fseek(f, 0, SEEK_END); l = ftell(f); fseek(f, 0, SEEK_SET);
	b = malloc((size_t)l + 16); fread(b, 1, (size_t)l, f); fclose(f);
	if (sz) *sz = (u32)l;
	return b;
}
static void wav2(const char *name, const s16 *l, const s16 *r, long n)      /* stereo */
{
	FILE *f = fopen(name, "wb");
	u32 h[11] = { 0x46464952, (u32)(36 + 4 * n), 0x45564157, 0x20746D66, 16, 0x00020001, AVP_SND_RATE, AVP_SND_RATE * 4, 0x00100004, 0x61746164, (u32)(4 * n) };
	long i;
	fwrite(h, 4, 11, f);
	for (i = 0; i < n; i++) { fwrite(l + i, 2, 1, f); fwrite(r + i, 2, 1, f); }
	fclose(f);
}
static u32 rdbus(u32 a) { return a >= 0x800000 ? rd(jag_rom + (a - 0x800000)) : rd(jag_ram + a); }
static void wav(const char *name, const s16 *s, long n)
{
	FILE *f = fopen(name, "wb");
	u32 h[11] = { 0x46464952, (u32)(36 + 2 * n), 0x45564157, 0x20746D66, 16, 0x00010001, AVP_SND_RATE, AVP_SND_RATE * 2, 0x00100002, 0x61746164, (u32)(2 * n) };
	fwrite(h, 4, 11, f); fwrite(s, 2, (size_t)n, f); fclose(f);
}
int main(int argc, char **argv)
{
	static s16 L[AVP_SND_RATE * 60], R[512], RR[AVP_SND_RATE * 60];
	int a;
	if (argc < 5) { fprintf(stderr, "usage: sfx_rip RAMDUMP ROM OUTDIR NAME:DESC ..\n"); return 2; }
	jag_ram = load(argv[1], NULL); jag_rom = load(argv[2], &jag_rom_size);
	avp_snd_init(dsp, jag_rom, jag_rom_size, jag_ram);
	{ FILE *f = fopen("private/jerry/jerry_wave.bin", "rb"); static u8 w[0x1000]; if (f) { if (fread(w, 1, 0x1000, f) == 0x1000) avp_snd_set_wave(w); fclose(f); } else fprintf(stderr, "no private/jerry/jerry_wave.bin: FM effects silent\n"); }
	for (a = 4; a < argc; a++) {
		char name[64], out[512]; unsigned da;
		u8 *v = dsp + 0xC00, *d;
		long n = 0, peak = 0, i, loops_left = -1;
		u32 type;
		if (sscanf(argv[a], "%63[^:]:%x", name, &da) != 2) continue;
		if (!strncmp(name, "MUS_", 4)) {                /* a tune: what StartMus does, then 60 s of it (stereo) */
			u8 *h = jag_ram + da;
			u32 score = rd(h), fix = rd(h + 8), pt = rd(h + 4), k;
			long peak = 0, i, len = AVP_SND_RATE * 60;
			extern long avp_snd_ticks, avp_snd_notes;
			if (score & 0x80000000u) score = rdbus(score & 0x7FFFFFFFu);
			memset(dsp, 0, sizeof dsp);
			memcpy(dsp + 0xC00, jag_ram + 0x9E98, 0x11F0);
			wr(dsp + 0xB40, 0x7FFF); wr(dsp + 0x030, 0x7FFF);
			wr(dsp + 0xB44, score); wr(dsp + 0xB48, 0); wr(dsp + 0xB4C, pt);
			if (fix) for (k = 0; k < (u32)((h[0xE] << 8) | h[0xF]); k++) { u32 fx = rd(jag_ram + fix + 4 * k); if (fx) wr(jag_ram + pt + 0x50 * k + 8, rdbus(fx)); }
			avp_snd_timer((u32)((h[0x12] << 8) | h[0x13]), (u32)((h[0x10] << 8) | h[0x11]));
			avp_snd_ticks = avp_snd_notes = 0;
			avp_snd_mix(L, RR, (int)len);
			avp_snd_timer(0, 0);
			for (i = 0; i < len; i++) { long x = L[i] < 0 ? -L[i] : L[i]; if (x > peak) peak = x; }
			sprintf(out, "%s/%s.wav", argv[3], name);
			wav2(out, L, RR, len);
			printf("%-10s $%05X music: score $%06X, %ld ticks, %ld notes in 60 s, peak %ld\n", name, da, score, avp_snd_ticks, avp_snd_notes, peak);
			continue;
		}
		d = jag_ram + da; type = rd(d);
		memset(dsp, 0, sizeof dsp);
		wr(dsp + 0xB40, 0x7FFF);                       /* UEBERVOL */
		memcpy(dsp + 0xC00, jag_ram + 0x9E98, 0x11F0); /* TABLES_S as InitSynt copies it (voices, wave and envelope tables) */
		wr(v + 0x50, 0);                               /* one voice */
		wr(v, 0xFFFFFFFCu);
		if (type != 4) {
			u32 p = rd(d + 8);
			wr(v + 4, rd(d + 4));
			wr(v + 8, p >= 0x800000 ? rd(jag_rom + (p - 0x800000)) : rd(jag_ram + p));
			memcpy(v + 0x0C, d + 0x0C, 17 * 4);
		} else { memcpy(v + 4, d + 4, 19 * 4); wr(v + 0x18, (rd(d + 0x18) & 0xFFFF0000u) | ((rd(d + 0x18) & 0xFFFF) >> 2)); }
		wr(v, type);
		if (rd(v + 4) & 0x80000000u) loops_left = (long)(2 * AVP_SND_RATE + ((unsigned long long)rd(v + 0x10) << 8) / (rd(v + 0x0C) ? rd(v + 0x0C) : 1) / 256);
		while (rd(v) != 0xFFFFFFFCu && n < AVP_SND_RATE * 39) {
			avp_snd_mix(L + n, R, 256); n += 256;
			if (loops_left >= 0 && n >= loops_left && (rd(v + 4) & 0x80000000u)) {   /* StopLoop */
				wr(v + 0x10, rd(v + 0x20)); wr(v + 4, rd(v + 4) & 0x7FFFFFFFu);
			}
			if (type == 4 && (rd(v + 0x18) & 0x80000000u) && n >= 3 * AVP_SND_RATE) wr(v + 0x18, rd(v + 0x18) & 0x7FFFFFFFu);   /* looped FM: 3 s */
		}
		for (i = 0; i < n; i++) { long x = L[i] < 0 ? -L[i] : L[i]; if (x > peak) peak = x; }
		while (n > 0 && L[n - 1] == 0) n--;
		sprintf(out, "%s/%s.wav", argv[3], name);
		wav(out, L, n);
		printf("%-10s $%05X type $%02X %s %6.2f s peak %5ld%s\n", name, da, type, (rd(d + 4) & 0x80000000u) && type != 4 ? "loop" : "    ", (double)n / AVP_SND_RATE, peak, type == 4 ? "  (FM)" : "");
	}
	return 0;
}
