/* Unpacked JagPeg pictures, remembered (16.12.2026).
 *
 * exp_jpeg (the cartridge, $BE48) puts the JPEG's address, the size and the blitter width into GPU RAM $F03F40-$F03F50,
 * starts the GPU program jpeg16 at $F03000 and waits for $12345678 in $F03F54.  jpeg16 writes the picture in 32 bits to
 * rgb_loc ($1F0000, width x height x 4 bytes) and its own notes to GPU RAM $F03A00-$F03F7F - nothing else (jagpc
 * JAGPC_JPEGDIFF).  The result depends only on the JPEG in the ROM and the quantisation table, so the first unpacking
 * of a picture is remembered and every later one is a copy.  A level's walls took 6-8 s on a 68060 at 100 MHz. */
#ifndef JPEG_CACHE_H
#define JPEG_CACHE_H

#include "jag_gpu.h"

#define JC_GPU_LO 0xA00
#define JC_GPU_HI 0xF80

extern int jc_on;            /* 0: off (JPEGCACHE=OFF) */
extern int jc_check;
extern const char *jc_why;         /* 1: unpack anyway and compare with the remembered picture (JPEGCACHE=CHECK) */
extern long jc_hits, jc_misses, jc_checked, jc_bad, jc_new;

/* exp_jpeg's two GPU programs: "jpeg16" (type 2: 32-bit picture to rgb_loc, then a colour conversion) and "jpeg"
 * (type 1, the big screens: 16 bits straight to the destination, width x height x 2 bytes).
 * at the start of either (pc $F03000): 1 = the picture was copied, the GPU program must
 * not run (it is done); 0 = run it, jc_finish() when it ends */
int jc_start(void);
/* the program has ended (a polled slice or its first run returned done): remember / compare its picture */
void jc_finish(void);
/* jpeg16 went on in the interpreter (not translated code): forget the pending picture */
void jc_cancel(void);
int jc_pending(void);
void jc_end_hook(int r);     /* for gpu_blob_end_hook */

/* the file: "AVPJPG01", then records (8 key words, length, picture, GPU RAM $A00-$F7F), all big endian */
int jc_load(const u8 *data, u32 len);    /* returns the number of pictures taken, -1: not this format (write it anew) */
#define JC_MAGIC "AVPJPG02"   /* 8 bytes at the start of the file */
/* the records not yet written, one by one: their bytes and length, NULL at the end */
const u8 *jc_next_new(u32 *len);
long jc_count(void);
void jc_clear(void);                     /* frees every picture */
extern void *(*jc_alloc)(u32 n);
extern void (*jc_free)(void *p);
u32 jc_bytes(void);

#endif
