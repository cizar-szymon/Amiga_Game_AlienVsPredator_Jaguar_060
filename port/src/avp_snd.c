/* avp_snd.c - the sound mixer of AvP (Jaguar) in C (see avp_snd.h).
 *
 * The game's effects are samples in the cartridge (8 bit: sign + 7 bits, the value squared), played by the DSP
 * program from a table of 8 voices of $50 bytes at $F1BC00 (first long 0 = end of the list, $FFFFFFFC = free).
 * This is that program's work for the sample voices, block by block instead of sample by sample:
 *   type $20  sample player: +4 bit 31 looped, low word volume; +8 sample address; +$C step 24.8;
 *             +$10 end 24.8; +$14 loop length; +$18 position; +$4C pan 0..$7FFF
 *   type $2C  the same with an envelope of {increment, target} pairs (+$24 pointer, +$28 release, +$2C level,
 *             +$30 increment, +$34 target); ends when the release has run down
 *   type 4    two-operator FM on wave tables of 128 longs (carrier +4, modulator +8, phases 7.16 at +$C / +$1C,
 *             steps +$10 / +$20), a point envelope (+$28 table, +$2C step, +$30 end, +$34 loop length, +$38
 *             position) that also drives the modulation depth (+$24 base, +$40 amount); +$18 bit 31 looped,
 *             low word volume.  The motion tracker's beep, the alarm, the menu music.  Its wave tables are in
 *             the Jaguar's own ROM ($F1D000, 8 tables), not in the cartridge: avp_snd_set_wave().
 * The entries are read and written in place: the game
 * changes them while a voice plays (loop bit, step, volume, type) and waits for a type to become $FFFFFFFC. */
#include <string.h>
#include "avp_snd.h"

long avp_snd_voices_mixed, avp_snd_unknown;
static u8 *g_dsp;
static const u8 *g_rom, *g_ram;
static u32 g_rom_size;
static s16 g_dec[256];           /* sample byte -> value (-16129 .. 16129) */
static const u8 *g_wave;         /* Jerry's wave table ROM, $F1D000..$F1DFFF (4 KB), or NULL: FM voices are silent */
void avp_snd_set_wave(const u8 *rom4k) { g_wave = rom4k; }

#define RD(p)     (((u32)(p)[0] << 24) | ((u32)(p)[1] << 16) | ((u32)(p)[2] << 8) | (p)[3])
#define WR(p, v)  ((p)[0] = (u8)((v) >> 24), (p)[1] = (u8)((v) >> 16), (p)[2] = (u8)((v) >> 8), (p)[3] = (u8)(v))

void avp_snd_init(u8 *dsp_ram, const u8 *rom, u32 rom_size, const u8 *ram)
{
	int i;
	g_dsp = dsp_ram; g_rom = rom; g_rom_size = rom_size; g_ram = ram;
	for (i = 0; i < 256; i++) { int m = i & 0x7F; m *= m; g_dec[i] = (s16)((i & 0x80) ? -m : m); }
}

/* host pointer of the sample bytes [a, a + len] (one byte more is read for the interpolation), or NULL */
static const u8 *smp_ptr(u32 a, u32 len)
{
	a &= 0xFFFFFF;
	if (a >= 0x800000 && a - 0x800000 + len + 2 <= g_rom_size) return g_rom + (a - 0x800000);
	if (a + len + 2 <= 0x200000) return g_ram + a;
	return NULL;
}
/* a long of the DSP's memory (envelope tables in the table area), 0 outside it */
static u32 dsp_rd(u32 a) { a &= 0xFFFFFF; return (a >= 0xF1B000 && a + 4 <= 0xF1D000) ? RD(g_dsp + (a - 0xF1B000)) : 0; }

/* host pointer of `longs` longs of a table in the DSP's address space, or NULL */
static const u8 *tab_ptr(u32 a, u32 longs)
{
	a &= 0xFFFFFF;
	if (a >= 0xF1B000 && a + 4 * longs <= 0xF1D000) return g_dsp + (a - 0xF1B000);
	if (g_wave && a >= 0xF1D000 && a + 4 * longs <= 0xF1E000) return g_wave + (a - 0xF1D000);
	return NULL;
}
#if defined(__mc68000__)
#define TW(p, i) ((s32)((const s16 *)(p))[2 * (i) + 1])        /* low word of long i, signed */
#else
#define TW(p, i) ((s32)(s16)(((p)[4 * (i) + 2] << 8) | (p)[4 * (i) + 3]))
#endif

/* one FM voice (type 4) for n samples */
static void mix_fm(u8 *v, s32 *al, s32 *ar, int n)
{
	static const u8 zero[4 * 130];
	u32 ph = RD(v + 0x0C), pinc = RD(v + 0x10), fl = RD(v + 0x18);
	u32 mp = RD(v + 0x1C), minc = RD(v + 0x20), estep = RD(v + 0x2C), eend = RD(v + 0x30);
	u32 ellen = RD(v + 0x34), ep = RD(v + 0x38), emax;
	s32 pm = (s32)RD(v + 0x14), depth = (s32)RD(v + 0x24), edepth = (s32)(s16)RD(v + 0x40), vol = (s32)(s16)fl;
	s32 pan = (s32)(RD(v + 0x4C) & 0x7FFF), wl = 0x7FFF - pan, wr = pan;
	const u8 *cw = tab_ptr(RD(v + 4), 128), *mw = tab_ptr(RD(v + 8), 128), *et;
	int i, dead = 0;
	emax = ((ep > eend ? ep : eend) >> 16) + 2;          /* the envelope points this block can reach */
	et = emax < 0x400 ? tab_ptr(RD(v + 0x28), emax + 1) : NULL;
	if (!cw) cw = zero;
	if (!mw) mw = zero;
	if (!et) { WR(v, 0xFFFFFFFCu); return; }             /* an envelope that is nowhere: the voice is over */
	for (i = 0; i < n; i++) {
		s32 c, m, e, s, d;
		u32 k, f, j, g;
		ph = (ph + pinc + (u32)pm) & 0x7FFFFF;
		mp = (mp + minc) & 0x7FFFFF;
		ep += estep;
		if ((s32)(eend - ep) < 0) {
			ep -= ellen;
			if (!(fl & 0x80000000u)) { dead = 1; break; }
			if ((ep >> 16) + 1 > emax) ep = 0;           /* never past the table that was checked */
		}
		k = ph >> 16; f = (ph >> 8) & 0xFF;
		c = (TW(cw, k) * (s32)(255 - f) + TW(cw, (k + 1) & 127) * (s32)f) >> 8;
		m = TW(mw, mp >> 16);
		j = ep >> 16; g = (ep >> 8) & 0xFF;
		e = (TW(et, j) * (s32)(255 - g) + TW(et, j + 1) * (s32)g) >> 8;
		s = ((s32)(s16)c * vol) >> 15;
		d = depth + (((s32)(s16)e * edepth) >> 15);
		pm = ((s32)(s16)d * m) >> 7;
		s = ((s32)(s16)e * (s32)(s16)s) >> 15;
		al[i] += s * wl; ar[i] += s * wr;
	}
	if (dead) { WR(v, 0xFFFFFFFCu); return; }
	WR(v + 0x0C, ph); WR(v + 0x14, (u32)pm); WR(v + 0x1C, mp); WR(v + 0x38, ep);
}

/* one sample voice for n samples; acc: left / right sums (32 bit, as the DSP's before its >> 15) */
static void mix_sample(u8 *v, s32 *al, s32 *ar, int n, int env)
{
	u32 fl = RD(v + 4), step = RD(v + 0x0C), end = RD(v + 0x10), llen = RD(v + 0x14), pos = RD(v + 0x18);
	s32 pan = (s32)(RD(v + 0x4C) & 0x7FFF), vol = (s32)(s16)fl, wl = 0x7FFF - pan, wr = pan;
	const u8 *p;
	u32 top = end > RD(v + 0x20) ? end : RD(v + 0x20);
	s32 lvl = 0, inc = 0, tgt = 0;
	u32 seg = 0;
	int i, dead = 0;
	p = smp_ptr(RD(v + 8), top >> 8);
	if (!p) { WR(v, 0xFFFFFFFCu); return; }       /* a sample that is nowhere: the voice is over */
	if (env) { seg = RD(v + 0x24); lvl = (s32)RD(v + 0x2C); inc = (s32)RD(v + 0x30); tgt = (s32)RD(v + 0x34); }
	for (i = 0; i < n; i++) {
		s32 s;
		u32 f;
		const u8 *q;
		pos += step;
		if ((s32)(end - pos) < 0) {
			pos -= llen;
			if (!env && !(fl & 0x80000000u)) { dead = 1; break; }
			if ((pos >> 8) > (top >> 8)) pos = 0;     /* never past the memory that was checked */
		}
		f = pos & 0xFF; q = p + (pos >> 8);
		s = f ? (g_dec[q[0]] * (s32)(255 - f) + g_dec[q[1]] * (s32)f) >> 7 : (g_dec[q[0]] * 255) >> 7;
		if (env) {
			if (!(fl & 0xC0000000u)) { fl |= 0x40000000u; inc = (s32)RD(v + 0x28); tgt = 0; }   /* loop bit cleared: release */
			lvl += inc;
			if (((tgt - (lvl >> 15)) ^ inc) < 0) {
				if (fl & 0x40000000u) { dead = 1; break; }
				lvl = tgt << 15;
				seg += 8; inc = (s32)dsp_rd(seg); tgt = (s32)dsp_rd(seg + 4);
			}
			s = (s * (s32)(s16)((u32)lvl >> 15)) >> 15;
		}
		s = (s * vol) >> 15;
		al[i] += s * wl; ar[i] += s * wr;
	}
	if (dead) { WR(v, 0xFFFFFFFCu); if (env) { WR(v + 4, fl); } return; }
	WR(v + 0x18, pos);
	if (env) { WR(v + 4, fl); WR(v + 0x24, seg); WR(v + 0x2C, (u32)lvl); WR(v + 0x30, (u32)inc); WR(v + 0x34, (u32)tgt); }
}

/* ---- the music sequencer (the DSP's timer interrupt, $F1B5EE) --------------------------------
 * Menu / title / ending music.  The game's StartMus puts the score address into SCORE_AD ($F1BB44), 0 into TIMER_AD
 * ($F1BB48), the patch table into PATCHLOC ($F1BB4C) and starts the timer ($F10000, $F10002); every timer tick runs at
 * most one event of the score ({time, command} pairs): note on (a patch of $50 bytes is copied to a voice and its
 * pitch and volume set from the note), note off, controller, jump.  private/build/dsp_music.md has the details. */
static u32 g_jpit1, g_jpit2, g_tick_acc;
long avp_snd_ticks, avp_snd_notes;
void avp_snd_timer(u32 jpit1, u32 jpit2)
{
	if (jpit1 != g_jpit1 || jpit2 != g_jpit2) { g_jpit1 = jpit1; g_jpit2 = jpit2; g_tick_acc = 0; }
}
static int bus_ok(u32 a) { a &= 0xFFFFFF; return a + 4 <= 0x200000 || (a >= 0x800000 && a - 0x800000 + 4 <= g_rom_size) || (a >= 0xF1B000 && a + 4 <= 0xF1D000); }
static u32 bus_rd(u32 a)
{
	a &= 0xFFFFFF;
	if (a + 4 <= 0x200000) return RD(g_ram + a);
	if (a >= 0x800000 && a - 0x800000 + 4 <= g_rom_size) return RD(g_rom + (a - 0x800000));
	if (a >= 0xF1B000 && a + 4 <= 0xF1D000) return RD(g_dsp + (a - 0xF1B000));
	return 0;
}
static void bus_wr(u32 a, u32 v)               /* RAM and DSP RAM; the cartridge cannot be written (counted jumps of a score in ROM never count down) */
{
	a &= 0xFFFFFF;
	if (a + 4 <= 0x200000) { u8 *p = (u8 *)g_ram + a; WR(p, v); }
	else if (a >= 0xF1B000 && a + 4 <= 0xF1D000) { u8 *p = g_dsp + (a - 0xF1B000); WR(p, v); }
}
#define LO16(x) ((u32)(x) & 0xFFFFu)
/* the Jaguar's music silent while other music plays: voices last started by the
 * sequencer are not mixed until they end; the game's sound effects (voices it starts itself) stay */
int avp_snd_music_mute;
static u32 g_mus_voices;           /* bit per voice: started by the sequencer */
static void seq_tick(void)
{
	u32 t = RD(g_dsp + 0xB48) + 1, sp = RD(g_dsp + 0xB44), tim, c, vn;
	u8 *V, *vel_slot, *note_slot;
	avp_snd_ticks++;
	if (!bus_ok(sp) || !bus_ok(sp + 4)) return;
	tim = bus_rd(sp);
	if (!((tim - t) & 0x80000000u)) goto done;             /* not due yet */
	c = bus_rd(sp + 4);
	sp += 8;
	vn = (c >> 26) & 7;
	vel_slot = g_dsp + 0xA84 + 4 * vn; note_slot = g_dsp + 0xAFC + 4 * vn;
	WR(g_dsp + 0xAC4, 0xF1BA84 + 4 * vn); WR(g_dsp + 0xB3C, 0xF1BAFC + 4 * vn);
	V = g_dsp + 0xC00 + 0x50 * vn;
	if (c & 0x80000000u) {                                 /* note on */
		u32 patch = (c >> 21) & 31, N = (c >> 7) & 0x3FFF, P, ptype, x, k, buf[20];
		s32 vel;
		if (!(RD(V) & 0x80000000u)) { WR(V, 0xFFFFFFFCu); sp -= 8; goto done; }   /* busy: killed, the note next tick */
		vel = ((s32)(s16)((c & 0x7F) << 6) * (s32)(s16)LO16(RD(g_dsp + 0x030))) >> 15;
		if (vel) WR(vel_slot, (u32)vel);
		P = bus_rd(0xF1BB4C) + patch * 0x50;
		for (k = 0; k < 20; k++) buf[k] = bus_rd(P + 4 * k);
		ptype = buf[0];
		for (k = 20; k-- > 1; ) WR(V + 4 * k, buf[k]);
		switch (ptype) {                                   /* pitch and volume of the copy; the type long comes last */
		case 0x04: case 0x08: case 0x10:
			x = buf[8]; if (x & 0x80000000u) WR(V + 0x20, LO16(x) * LO16(N));
			WR(note_slot, N);
			WR(V + 0x10, (LO16(N) * LO16(buf[4])) >> 4);
			x = buf[6]; WR(V + 0x18, ((LO16(vel) * LO16(x)) >> 8) | (x & 0x80000000u));
			break;
		case 0x20: case 0x2C: case 0x0C: case 0x1C: case 0x28:
			WR(note_slot, N);
			WR(V + 0x0C, (LO16(N) * LO16(buf[3])) >> 12);
			x = buf[1]; WR(V + 0x04, ((LO16(vel) * LO16(x)) >> 8) | (x & 0x80000000u));
			break;
		case 0x18: case 0x24:
			WR(note_slot, N);
			WR(V + 0x10, (LO16(N) * LO16(buf[4])) >> 4);
			x = buf[6]; WR(V + 0x18, ((LO16(vel) * LO16(x)) >> 8) | (x & 0xC0000000u));
			break;
		case 0x14:
			WR(note_slot, N);
			WR(V + 0x08, ((LO16(N) * LO16(buf[2])) >> 4) | 0x80000000u);
			WR(V + 0x04, ((LO16(vel) * LO16(buf[1])) >> 8) | 0x80000000u);
			break;
		case 0x30: ptype = 0xFFFFFFFCu; break;
		default: break;
		}
		WR(V, ptype);
		g_mus_voices |= 1u << vn;
		avp_snd_notes++;
	} else if ((c >> 29) == 0) {                           /* note off, by the voice's type */
		u32 type = RD(V);
		switch (type) {
		case 0x04: WR(V + 0x18, RD(V + 0x18) & 0x7FFFFFFFu); WR(V + 0x30, RD(V + 0x3C)); break;
		case 0x20: case 0x2C: case 0x0C: case 0x1C: case 0x28: WR(V + 0x04, RD(V + 0x04) & 0x7FFFFFFFu); WR(V + 0x10, RD(V + 0x20)); break;
		case 0x14: WR(V + 0x08, RD(V + 0x08) & 0x7FFFFFFFu); break;
		case 0x18: case 0x24: WR(V + 0x18, RD(V + 0x18) & 0x7FFFFFFFu); WR(V + 0x20, RD(V + 0x28)); break;
		case 0x08: case 0x10: case 0xFFFFFFFCu: WR(V, 0xFFFFFFFCu); break;
		default: break;
		}
	} else if (c & 0x20000000u) {                          /* jump */
		u32 cnt = c & 0xFF;
		if (cnt) {
			if (!(cnt & 0x80)) { c -= 1; bus_wr(sp - 4, c); }
			sp += (u32)((((s32)(c << 3)) >> 11) << 3);
			if (bus_ok(sp)) t = bus_rd(sp);
		}
	} else {                                               /* controller (no score of the game has one) */
		u32 num = (c >> 15) & 31, patch = (c >> 21) & 31, val = c & 0x7FFF, tab = bus_rd(0xF1BB4C), PP = tab + patch * 0x50;
		u32 ty = (c & 0x00100000u) ? bus_rd(PP) : bus_rd(tab);
		u32 voff = (ty == 4 || ty == 8 || ty == 0x10 || ty == 0x18 || ty == 0x24 || ty == 0x30) ? 0x18 : ty ? 0x04 : 0;
		u32 poff = (ty == 4 || ty == 8 || ty == 0x10 || ty == 0x18 || ty == 0x24 || ty == 0x30) ? 0x10 : ty == 0x14 ? 0x08 : ty ? 0x0C : 0;
		if (c & 0x00100000u) {
			if (num == 7) bus_wr(PP + voff, val); else if (num == 9) bus_wr(PP + poff, val); else if (num == 10) bus_wr(PP + 0x4C, val);
		} else if (num == 7) { u32 w = RD(vel_slot); WR(V + voff, ((LO16(val) * LO16(w)) >> 8) | (w & 0x80000000u)); }
		else if (num == 9) WR(V + poff, (LO16(val) * LO16(RD(note_slot))) >> 12);
		else if (num == 10) WR(V + 0x4C, (val << 8) - 1);
	}
done:
	WR(g_dsp + 0xB48, t);
	WR(g_dsp + 0xB44, sp);
}

/* all voices for m samples into the sums */
static void mix_voices(s32 *al, s32 *ar, int m)
{
	int k;
	for (k = 0; k < 32; k++) {                             /* the list ends at the first type 0 (8 voices; the game may cut it) */
		u8 *v = g_dsp + 0xC00 + 0x50 * k;
		u32 type = RD(v);
		if (!type) break;
		if (type == 0xFFFFFFFCu) { g_mus_voices &= ~(1u << k); continue; }
		if (avp_snd_music_mute && ((g_mus_voices >> k) & 1)) continue;
		if (type == 0x20 || type == 0x2C) { mix_sample(v, al, ar, m, type == 0x2C); avp_snd_voices_mixed++; }
		else if (type == 4) { mix_fm(v, al, ar, m); avp_snd_voices_mixed++; }
		else avp_snd_unknown++;
	}
}

void avp_snd_mix(s16 *left, s16 *right, int n)
{
	static s32 al[512], ar[512];
	while (n > 0) {
		int m = n > 512 ? 512 : n, i;
		s32 master;
		memset(al, 0, (size_t)m * sizeof al[0]); memset(ar, 0, (size_t)m * sizeof ar[0]);
		if (g_dsp) {
			u32 period = (g_jpit1 && g_jpit2) ? (g_jpit1 + 1) * (g_jpit2 + 1) : 0;   /* timer ticks: one every period / 1280 samples */
			if (period < 1280) mix_voices(al, ar, m);
			else {
				int off = 0;
				while (off < m) {
					int k = (int)((period - g_tick_acc + 1279) / 1280);
					if (k > m - off) k = m - off;
					if (k > 0) mix_voices(al + off, ar + off, k);
					off += k; g_tick_acc += (u32)k * 1280u;
					while (g_tick_acc >= period) { seq_tick(); g_tick_acc -= period; }
				}
			}
			master = (s32)(s16)RD(g_dsp + 0xB40);    /* UEBERVOL 0..$7FFF */
		} else master = 0;
		for (i = 0; i < m; i++) {
			s32 a = ((al[i] >> 15) * master) >> 15, b = ((ar[i] >> 15) * master) >> 15;
			left[i] = (s16)(a > 32767 ? 32767 : a < -32768 ? -32768 : a);    /* the DSP wraps here; clamping is ours */
			right[i] = (s16)(b > 32767 ? 32767 : b < -32768 ? -32768 : b);
		}
		left += m; right += m; n -= m;
	}
}
