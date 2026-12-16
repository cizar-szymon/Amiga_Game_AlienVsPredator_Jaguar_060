/* GPU programs outside the maze renderer translated to C (tools/gpu2c_blob.py -> gpu_blobs.c) */
#ifndef GPU_BLOB_H
#define GPU_BLOB_H
#include "jag_gpu.h"
typedef struct {
	const char *name;
	const unsigned short (*rg)[2];   /* ranges of translated code in GPU RAM (offset, length) */
	int nrg;
	const u8 *code;                   /* their bytes when translated */
	int (*run)(u32 pc);               /* 1 stopped, 0 polling loop (go on later from gpu_blob_pc), -1 not translated at gpu_blob_pc */
} GpuBlob;
extern const GpuBlob gpu_blobs[];
extern u32 gpu_blob_pc;
/* translated program whose code is now in GPU RAM, or NULL */
const GpuBlob *gpu_blob_find(void);
const GpuBlob *gpu_blob_find_pc(u32 pc);   /* the same for a start at pc (jpeg16: only the part of that start) */
int gpu_blob_first_diff(const GpuBlob *b, u32 *off, u8 *want, u8 *have);   /* 1: first difference at GPU RAM offset off */
/* the glue: start at pc / continue; returns 1 = GPU stopped, 0 = still running (translated, at gpu_blob_pc),
 * -1 = hand over to the interpreter at gpu_blob_pc */
extern const GpuBlob *gpu_blob_cur;
extern void (*gpu_blob_end_hook)(int r);   /* r > 0: the program ended; r < 0: it goes on in the interpreter */
extern volatile int gpu_yield_req;   /* set by the platform: the running program goes back (resumable) at its next jump */
int gpu_blob_go(const GpuBlob *b, u32 pc);
int gpu_blob_continue(void);
#endif
