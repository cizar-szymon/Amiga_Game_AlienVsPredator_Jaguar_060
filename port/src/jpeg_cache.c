/* Unpacked JagPeg pictures, remembered: see jpeg_cache.h */
#include <stdlib.h>
#include <string.h>
#include "jpeg_cache.h"

int jc_on = 1, jc_check;
const char *jc_why = "";                  /* the last start: copied / new / why not remembered (diagnostics) */
void *(*jc_alloc)(u32 n);                 /* NULL: malloc (the Amiga gives AllocVec: other tasks use malloc too) */
void (*jc_free)(void *p);
void jc_end_hook(int r) { if (r > 0) jc_finish(); else jc_cancel(); }
long jc_hits, jc_misses, jc_checked, jc_bad, jc_new;

#define JC_MAX 256
#define JC_KEYW 8
#define JC_GPU_N (JC_GPU_HI - JC_GPU_LO)
typedef struct { u32 key[JC_KEYW]; u32 len; u8 *rec; int written; } JcEnt;   /* rec: the record as in the file */
static JcEnt ent[JC_MAX];
static volatile int nent;
static u32 total;
static u32 pend_key[JC_KEYW];
static int pend = -1;            /* -1: nothing pending; else the entry to compare with (check) or JC_MAX (new) */

static u32 rd32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static void wr32(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static u32 fnv(const u8 *p, u32 n, u32 h) { while (n--) { h ^= *p++; h *= 16777619u; } return h; }
static u32 rd16r(u32 a) { return (u32)jag_ram[a] << 8 | jag_ram[a + 1]; }

/* the key of the picture jpeg16 is about to unpack; 0 if it is not one we remember (not from the ROM, not 32-bit) */
static int make_key(u32 *k)
{
	u32 typ = jag_ram[0x2EF65], src = rd32(gpu_ram + 0xF40), dst = rd32(gpu_ram + 0xF44), wid = rd16r(0x2EF5E), hei = rd16r(0x2EF60), len = wid * hei * (typ == 1 ? 2 : 4);
	u32 n;
	jc_why = typ != 1 && typ != 2 ? "type not 1 or 2" : src < 0x800000u ? "JPEG not in the ROM" : !wid || !hei ? "no size" : dst + len > 0x200000u || dst < 0x8000u ? "output outside RAM" : "";
	if ((typ != 1 && typ != 2) || src < 0x800000u || src >= 0x800000u + jag_rom_size || !wid || !hei || dst + len > 0x200000u || dst < 0x8000u) return 0;
	n = 0x800000u + jag_rom_size - src; if (n > 1024) n = 1024;
	k[0] = src; k[1] = rd32(gpu_ram + 0xF4C); k[2] = rd32(gpu_ram + 0xF50); k[3] = wid << 16 | hei;
	k[4] = typ << 16 | rd16r(0x2EF5C); k[5] = dst;
	k[6] = fnv(gpu_ram + 0xE00, 0x140, 2166136261u);       /* the quantisation table (set_dq) */
	k[7] = fnv(jag_rom + (src - 0x800000u), n, 2166136261u);
	return 1;
}
static int find(const u32 *k)
{
	int i;
	for (i = 0; i < nent; i++) if (!memcmp(ent[i].key, k, sizeof ent[i].key)) return i;
	return -1;
}
static u32 pic_len(const u32 *k) { return (k[3] >> 16) * (k[3] & 0xFFFF) * ((k[4] >> 16) == 1 ? 2 : 4); }

int jc_start(void)
{
	u32 k[JC_KEYW];
	int i;
	pend = -1;
	if (!jc_on || !make_key(k)) return 0;
	i = find(k);
	if (i < 0) { memcpy(pend_key, k, sizeof k); pend = JC_MAX; jc_misses++; jc_why = "new"; return 0; }
	jc_why = "copied";
	if (jc_check) { memcpy(pend_key, k, sizeof k); pend = i; return 0; }
	{   const u8 *r = ent[i].rec + 4 * (JC_KEYW + 1);
		u32 n = pic_len(k);
		memcpy(jag_ram + k[5], r, n);
		memcpy(gpu_ram + JC_GPU_LO, r + n, JC_GPU_N);
	}
	jc_hits++;
	return 1;
}
void jc_cancel(void) { pend = -1; }
int jc_pending(void) { return pend >= 0; }
void jc_finish(void)
{
	u32 n;
	if (pend < 0) return;
	n = pic_len(pend_key);
	if (pend < JC_MAX) {                      /* check: the same bytes as remembered? */
		const u8 *r = ent[pend].rec + 4 * (JC_KEYW + 1);
		jc_checked++;
		if (memcmp(jag_ram + pend_key[5], r, n) || memcmp(gpu_ram + JC_GPU_LO, r + n, JC_GPU_N)) jc_bad++;
	} else if (nent < JC_MAX) {               /* new: remember it */
		u32 len = 4 * (JC_KEYW + 1) + n + JC_GPU_N;
		u8 *r = jc_alloc ? jc_alloc(len) : malloc(len);
		if (r) {
			int j;
			for (j = 0; j < JC_KEYW; j++) wr32(r + 4 * j, pend_key[j]);
			wr32(r + 4 * JC_KEYW, n);
			memcpy(r + 4 * (JC_KEYW + 1), jag_ram + pend_key[5], n);
			memcpy(r + 4 * (JC_KEYW + 1) + n, gpu_ram + JC_GPU_LO, JC_GPU_N);
			memcpy(ent[nent].key, pend_key, sizeof pend_key);
			ent[nent].len = len; ent[nent].rec = r; ent[nent].written = 0;
			nent++; total += len; jc_new++;
		}
	}
	pend = -1;
}

int jc_load(const u8 *d, u32 len)
{
	u32 o = 8;
	int got = 0;
	if (len < 8 || memcmp(d, JC_MAGIC, 8)) return -1;            /* another format: the file is written again */
	while (o + 4 * (JC_KEYW + 1) <= len && nent < JC_MAX) {
		u32 k[JC_KEYW], n, rl;
		int j;
		u8 *r;
		for (j = 0; j < JC_KEYW; j++) k[j] = rd32(d + o + 4 * j);
		n = rd32(d + o + 4 * JC_KEYW);
		rl = 4 * (JC_KEYW + 1) + n + JC_GPU_N;
		if (n != pic_len(k) || o + rl > len) break;            /* a cut or foreign file: the rest is not used */
		if (find(k) < 0 && (r = jc_alloc ? jc_alloc(rl) : malloc(rl)) != NULL) {
			memcpy(r, d + o, rl);
			memcpy(ent[nent].key, k, sizeof k);
			ent[nent].len = rl; ent[nent].rec = r; ent[nent].written = 1;
			nent++; total += rl; got++;
		}
		o += rl;
	}
	return got;
}
const u8 *jc_next_new(u32 *len)
{
	int i;
	for (i = 0; i < nent; i++)
		if (!ent[i].written) { ent[i].written = 1; *len = ent[i].len; return ent[i].rec; }
	return NULL;
}
long jc_count(void) { return nent; }
void jc_clear(void)
{
	int i;
	for (i = 0; i < nent; i++) { if (jc_free) jc_free(ent[i].rec); else free(ent[i].rec); ent[i].rec = NULL; }
	nent = 0; total = 0; pend = -1;
}
u32 jc_bytes(void) { return total; }
