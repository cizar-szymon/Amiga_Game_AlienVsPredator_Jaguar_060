/* Alien vs Predator (Jaguar) on the Amiga 68060: the cartridge 68000 code runs natively in an MMU context
 * (method C, MegaDrive_PORTING.md ch. 4; layer copied from Gunstar Heroes).  Jaguar hardware: port/src/jag_hw.c
 * (TOM/JERRY registers, pad, EEPROM, Object Processor), GPU through the JRISC interpreter, blitter in jag_gpu.c.
 *
 * Shell: AvPJaguar [ROM=file] [SECS=n] [GPULIMIT=n] [LOG=file] [EEPROM=file] [SCREEN=FULL] [QUICK[=MARINE|ALIEN|PREDATOR]]
 * First version (bootstart): window 400x300 with the whole OP output, keyboard as the pad, no sound. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <setjmp.h>
#include <exec/exec.h>
#include <exec/memory.h>
#include <devices/timer.h>
#include <dos/dos.h>
#include <dos/dostags.h>
#include <intuition/intuition.h>
#include <libraries/Picasso96.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/timer.h>
#include <proto/expansion.h>
#include <libraries/configvars.h>
#include <proto/Picasso96.h>
#include <mmu/mmubase.h>
#include <mmu/context.h>
#include <proto/mmu.h>
#include "../../src/jag_hw.h"
#include "../../src/jpeg_cache.h"
#include "../../src/gpu_blob.h"
#include "../../src/avp_quick.h"
#include "../../src/maze_fast.h"
#include "../../src/avp_snd.h"
#include "snd_amiga.h"
#include <libraries/lowlevel.h>
#include <proto/lowlevel.h>
struct Library *LowLevelBase;

#include "../../version.h"
#define AVP_NAME "AvPGame"
static const char vers[] __attribute__((used)) = "$VER: " AVP_NAME " " AVP_VERSION " (" AVP_DATE ")";
unsigned long __stack = 65536;
extern void __stkinit(void);
void (*const avp_stackSwap)(void) = __stkinit;

struct Library *MMUBase, *P96Base;
struct IntuitionBase *IntuitionBase;
struct GfxBase *GfxBase;
struct Device *TimerBase;
/* Profile clock: the E-clock counter of the Warp FPGA (firmware 3075+, 90 ns, safe from any task or exception),
 * else ReadEClock (which went wrong when an exception came in the middle of it: impossible sums) */
static volatile ULONG *g_fclk;
static ULONG pclk(void) { struct EClockVal e; if (g_fclk) return *g_fclk; ReadEClock(&e); return e.ev_lo; }
static void pclk_init(void)
{
    struct Library *ExpansionBase = OpenLibrary((STRPTR)"expansion.library", 0);
    struct ConfigDev *cd;
    if (!ExpansionBase) return;
    if ((cd = FindConfigDev(NULL, 0x1400, 101))) {
        volatile ULONG *sc = (volatile ULONG *)((UBYTE *)cd->cd_BoardAddr + 0x5000);
        if (sc[0] >= 0x0123456AUL) g_fclk = sc + 0x24 / 4;
    }
    CloseLibrary(ExpansionBase);
}
static ULONG g_render_ticks;   /* tentative: defined again below */
/* memory speed test: read and write 256 KB of the game RAM (maze area), us */
static ULONG g_mb[2][3];
static void membench(int w, UBYTE *base)
{
    volatile ULONG *p = (volatile ULONG *)(base + 0x40000);
    ULONG t0, t1, t2, t3, sum = 0;
    int i;
    t0 = pclk();
    for (i = 0; i < 65536; i += 4) sum += p[i] + p[i + 1] + p[i + 2] + p[i + 3];
    t1 = pclk();
    for (i = 0; i < 65536; i += 4) { ULONG a = p[i], b = p[i + 1], c = p[i + 2], d = p[i + 3]; p[i] = a; p[i + 1] = b; p[i + 2] = c; p[i + 3] = d; }
    t2 = pclk();
    { volatile ULONG *q = (volatile ULONG *)(base + 0x95C00); for (i = 0; i < 36000; i += 4) { ULONG a = q[i]; q[i] = a; q[i + 1] = q[i + 1]; q[i + 2] = q[i + 2]; q[i + 3] = q[i + 3]; } }
    t3 = pclk();
    g_mb[w][0] = (t1 - t0) * 141 / 100; g_mb[w][1] = (t2 - t1) * 141 / 100; g_mb[w][2] = (t3 - t2) * 141 / 100 + (sum & 0);
}
static int g_pp_ov;
static long g_pp_b0; static u32 g_pp_p0, g_pp_t0; static ULONG g_pp_bt[8]; static ULONG g_pp_bl[8], g_pp_px[8];
static ULONG g_pp_pc[8], g_pp_t[8], g_pp_n[8], g_pp_max[8];   /* time per translated GPU program */
static ULONG g_wall_draw, g_sw_draw;   /* real time and game frames at the first maze picture */
static ULONG g_tk_long[24][2], g_tk_long_n;   /* ticks of 40 ms or more: tick number, length */
static ULONG g_wall0, g_tk_last, g_tk_hist[5], g_tk_max, g_tk_max_at;          /* profile clock at the start: the real length of the run */
static struct timerequest g_tr0;

#define ROM_SIZE 0x400000UL
#define RAM_SIZE 0x200000UL
#define OUT_W 400
#define OUT_H 300
#define VB_HANDLER 0x91B6UL

/* asm (bus_err_asm.s) and the other C files */
extern void us_trap_entry(void), us_fast_bus_entry(void), us_wd_except_asm(void), avp_wait_asm(void);
extern ULONG us_set_vec2_super(void), avp_probe_super(void), avp_peek_super(void);
ULONG g_avp_peek_addr;
extern void us_call_on_stack(void (*fn)(void), void *stack_top);
extern void us_game_jump(void (*pc)(void), void *sp);
extern void us_vblank_call(ULONG handler, ULONG sr);
extern APTR g_us_old_trapcode;
extern volatile ULONG g_us_trap_armed, g_us_priv_exit_pc, g_us_priv_exit_reason, g_vb_pending, g_vb_handler_addr;
extern volatile ULONG g_us_phys_ram, g_us_phys_rom, g_avp_wait_pc, g_vb_delivered_trap, g_priv_last_pc, g_priv_last_op;
extern volatile ULONG g_priv_count[8], g_priv_last_vec, g_priv_exc_regs[15], g_priv_exc_usp, g_priv_exc_stk[8];
extern volatile UWORD g_priv_last_frame[8];
extern volatile ULONG g_priv_ring_pc[1024], g_priv_ring_op[1024], g_priv_ring_usp[1024], g_priv_ring_count;
extern volatile UWORD g_md_sr_hi;
extern ULONG g_us_old_vec2, g_us_new_vec2;
extern volatile ULONG g_fast_last_op, g_fast_last_pc, g_fast_handled, g_fast_fallback, g_fast_mismatch, g_fast_fb_count, g_fast_fb_pc[], g_fast_fb_op[];
extern volatile ULONG g_us_fault_counter, g_us_fault_limit, g_us_exit_trampoline, g_us_exit_fired, g_us_instr_fault_addr;
extern volatile ULONG g_us_bad_addr, g_us_bad_pc, g_us_bad_n, g_lib_n, g_lib_pc[], g_lib_addr[];
extern volatile ULONG g_us_foreign_n, g_us_foreign_vec, g_us_foreign_pc, g_us_foreign_usp, g_us_foreign_regs[15], g_us_foreign_stk[32];
extern volatile ULONG g_yield_n, g_yield_cnt;
struct MMUContext *us_mmu_create_context(UBYTE *ram, UBYTE *rom);
void us_mmu_destroy_context(void);
int us_mmu_map_default(UBYTE *ram);
int us_mmu_wt_fb(UBYTE *ram);
void us_mmu_wt_restore(void);
void us_mmu_unmap_default(void);
int us_bus_err_install(struct MMUContext *ctx);
void us_bus_err_remove(void);
ULONG g_us_old_vec2 = 0, g_us_new_vec2 = 0;
volatile ULONG g_yield_n = 0, g_yield_cnt = 0, g_yield_done = 0;

/* ---- log (buffered; written to the file only outside the game) ---- */
static char g_logbuf[65536];
static ULONG g_logpos;
static const char *g_logname = "RAM:AvPJaguar.log";
void nlog(const char *fmt, ...)
{
    va_list ap;
    int n;
    if (g_logpos > sizeof g_logbuf - 512) return;
    va_start(ap, fmt);
    n = vsnprintf(g_logbuf + g_logpos, sizeof g_logbuf - g_logpos, fmt, ap);
    va_end(ap);
    if (n > 0) g_logpos += (ULONG)n;
}
static void nlog_flush(void);
void nlog_flush_ext(void) { nlog_flush(); }
static void nlog_flush(void)
{
    BPTR f = Open((STRPTR)g_logname, MODE_NEWFILE);
    if (f) { Write(f, g_logbuf, (LONG)g_logpos); Close(f); }
}

/* ---- state ---- */
static UBYTE *g_ram_raw, *g_rom_raw, *g_ram, *g_rom;
static void *g_stack_top;
static jmp_buf g_jb;
static volatile int g_armed, g_quit, g_in_wait;
static struct Task *g_game;
static BYTE g_vb_sig = -1;
static ULONG g_vbm;
static UWORD *g_fb[2], *g_fb_raw[2];         /* pictures, 16-aligned (MOVE16 in op68k.s) */
/* SCREEN=FULL: the pictures are written straight into two bitmaps in the card's memory (VRAM), shown by a blit on
 * the card; VRAM=OFF: pictures in Fast RAM and p96WritePixelArray */
static struct BitMap *g_vbmp[2];
static volatile int g_vbm_ok;
static UWORD *g_vaddr[2]; static LONG g_vbpr;   /* their addresses, taken once: a lock held while a picture is drawn
                                                    (~27 ms) could hold up the ticker's blits and so the VBlanks */
static int g_vram = 1;
static ULONG g_vram_fail;
static volatile int g_fb_shown = -1;
static int g_fb_next;
static long g_gpu_limit = 2000000, g_secs = 0, g_dumpgo = -1, g_dumpafter = 0;
static UBYTE *g_snap;
static const char *g_ramdump;
static const char *g_eeprom_name = "PROGDIR:AvPJaguar.eeprom";
/* unpacked JPEG pictures (walls, screens) remembered in a file next to the game (port/src/jpeg_cache.h): the first
 * unpacking of a picture is added to it by the ticker, later ones are copies.  JPEGCACHE=OFF / CHECK / FILE=name */
static const char *g_jc_name = "PROGDIR:AvPJaguar.jpc";
static ULONG g_jc_written, g_jc_wbytes, g_jc_werr;
static int g_jc_new_file;                 /* the file is of another format: written anew */
static void *jc_amiga_alloc(u32 n) { return AllocVec(n, MEMF_ANY); }
static void jc_amiga_free(void *p) { FreeVec(p); }
static void jc_write_new(int all)     /* ticker (one picture a call) or the end (all) */
{
    u32 n;
    const u8 *r;
    BPTR f;
    if (!jc_on || g_jc_werr > 2 || !(r = jc_next_new(&n))) return;
    if (!(f = Open((STRPTR)g_jc_name, g_jc_new_file ? MODE_NEWFILE : MODE_READWRITE))) { g_jc_werr++; return; }
    g_jc_new_file = 0;
    Seek(f, 0, OFFSET_END);
    if (Seek(f, 0, OFFSET_CURRENT) == 0) Write(f, (APTR)JC_MAGIC, 8);
    do {
        if (Write(f, (APTR)r, (LONG)n) != (LONG)n) { g_jc_werr++; break; }
        g_jc_written++; g_jc_wbytes += n;
    } while (all && (r = jc_next_new(&n)) != NULL);
    Close(f);
}
static void jc_load_file(void)
{
    BPTR f;
    struct FileInfoBlock *fib;
    if (!jc_on) return;
    jc_alloc = jc_amiga_alloc; jc_free = jc_amiga_free;
    gpu_blob_end_hook = jc_end_hook;
    if (!(f = Open((STRPTR)g_jc_name, MODE_OLDFILE))) { nlog("[jpegcache] %s: none yet\n", g_jc_name); return; }
    if ((fib = AllocDosObject(DOS_FIB, NULL)) != NULL) {
        if (ExamineFH(f, fib) && fib->fib_Size > 8) {
            ULONG sz = (ULONG)fib->fib_Size;
            UBYTE *d = AllocVec(sz, MEMF_ANY);
            if (d) {
                if (Read(f, d, (LONG)sz) == (LONG)sz) {
                    int n = jc_load(d, sz);
                    if (n < 0) g_jc_new_file = 1;
                    nlog("[jpegcache] %s: %d pictures, %lu KB%s\n", g_jc_name, n < 0 ? 0 : n, (unsigned long)(sz >> 10), n < 0 ? " (another format: written anew)" : "");
                }
                FreeVec(d);
            }
        }
        FreeDosObject(DOS_FIB, fib);
    }
    Close(f);
}
static volatile ULONG g_ticks, g_vb_n, g_vb_masked, g_waits, g_renders, g_gpu_go, g_gpu_slices, g_gpu_err, g_io_r, g_io_w;
static volatile ULONG g_last_gpu_pc;
/* diagnostics: what the game does when a tick comes while the last one is still not given (VBlank held back) */
static volatile int g_phase;             /* 0 game code, 1 GPU first run, 2 polled GPU slice, 3 picture, 4 GPU slice in the exception, 5 GPU slice in the wait, 6 gunzip, 7 VBlank handler */
static ULONG g_phase_hist[10], g_held_pc[8], g_held_pc_n[8];
static volatile int g_in_exc;
static char g_ev[64][80]; static int g_nev;
static void ev(const char *what, ULONG a, ULONG b)
{
    ULONG sp;
    __asm__ volatile ("move.l %%sp,%0" : "=r"(sp));
    if (g_nev < 64) snprintf(g_ev[g_nev++], 80, "t%lu %s %08lX %08lX sp %08lX sr %02X", (unsigned long)g_ticks, what, (unsigned long)a, (unsigned long)b, (unsigned long)sp, (unsigned)g_md_sr_hi);
}

/* ---- GPU: translated programs (maze: gpu_code.c, others: gpu_blobs.c) or the interpreter ---- */
#include "../../src/gpu_blob.h"
static ULONG g_blob_runs, g_blob_fallback, g_blob_ticks, g_blob_fb_pc, g_blob_cont_ticks, g_blob_conts, g_interp_ticks;
static const char *g_blob_fb_name = "-";
static volatile int g_in_gpu_c;          /* a polled GPU program runs with the VBlank allowed (as on the Jaguar) */
static int g_blobs = 1;
static const char *g_bp_name[8];          /* GPU programs outside the maze: time of their slices, by name */
static ULONG g_bp_ticks[8], g_bp_n[8], g_bp_blit[8], g_bp_max[8];
/* GPU time (GPUTIME, default): on the Jaguar the intro's GPU programs take frames (the title fade: a step about 3
 * VBlanks), and the 68k paces animations on them (the ALIEN logo moves a step per GPU step).  Here they finish at
 * once, so a GPU program outside the maze may go on only when the VBlanks it would have needed have passed: its cost
 * in Jaguar GPU cycles = blitter pixels + 10 per long word of the native loops + the time of the translated code
 * (about as fast as the GPU).  Units: 256 cycles; a VBlank is 531 800 cycles (26.59 MHz / 50). */
#define GT_VBL 2077u
static int g_gpu_time = 1;
static int g_smooth = 1;                  /* SMOOTH (default, user 15.12.2026): scaled objects glide between steps */
static ULONG g_gpu_free_at, g_gpu_held, g_gt_px0, g_gt_l0, g_gt_np0, g_gt_t0, g_gt_bt0;
extern unsigned long gpu_native_longs, gpu_native_px;
extern u32 gpu_blit_px, gpu_blit_time;
static int g_gt_on;                       /* this program is paced (GPUTIME: t3, t4 of the intro; GPUTIME=ALL: all) */
/* paced: t3, t4 (the intro's words) and, while the intro runs (before the first t3 and up to 3 s after the last t3 / t4),
 * every GPU program - the JPEG decoder at full speed took the time of the ALIEN word's steps; the menus at full speed */
static ULONG g_t34_vb;
static int g_t34_seen;
static int gt_paced(const char *nm)
{
    int t34 = nm && nm[0] == 't' && (nm[1] == '3' || nm[1] == '4') && !nm[2];
    if (!g_gpu_time) return 0;
    if (t34) { g_t34_vb = g_vb_n; g_t34_seen = 1; return 1; }
    return g_gpu_time == 2 || !g_t34_seen || g_vb_n - g_t34_vb < 150;
}
static void gt_begin(void) { g_gt_px0 = gpu_blit_px; g_gt_l0 = gpu_native_longs; g_gt_np0 = gpu_native_px; g_gt_bt0 = gpu_blit_time; g_gt_t0 = pclk(); }
static void gt_end(void)
{
    if (!g_gt_on) return;
    ULONG host = pclk() - g_gt_t0, bt = gpu_blit_time - g_gt_bt0, cyc, now = g_vb_n * GT_VBL;
    host = host > bt ? host - bt : 0;
    cyc = (gpu_blit_px - g_gt_px0) + (gpu_native_px - g_gt_np0) + (gpu_native_longs - g_gt_l0) * 10u + host * 37u;
    if (g_gpu_free_at < now) g_gpu_free_at = now;
    g_gpu_free_at += cyc >> 8;
}
static int gt_wait(void) { if (g_gpu_time && gpu_blob_cur && gt_paced(gpu_blob_cur->name) && (g_vb_n + 1) * GT_VBL <= g_gpu_free_at) { g_gpu_held++; return 1; } return 0; }   /* a VBlank of GPU work per VBlank */
static int gpu_running(void) { return gpu_interp_running() || gpu_blob_cur != NULL; }
static int gpu_step(long limit)
{
    if (gpu_blob_cur) {
        struct EClockVal e0, e1;
        int r, q, inc = g_in_gpu_c;
        if (gt_wait()) return 0;             /* the Jaguar's GPU would still be busy */
        g_gt_on = gt_paced(gpu_blob_cur->name);
        gt_begin();
        const char *nm = gpu_blob_cur->name;
        extern u32 gpu_blit_time;
        u32 bt0 = gpu_blit_time;
        e0.ev_lo = pclk();
        g_in_gpu_c = 1;                      /* VBlanks may come in during it (gpu_poll), nothing may start it again */
        r = gpu_blob_continue();
        g_in_gpu_c = inc; gpu_yield_req = 0;
        gt_end();
        e1.ev_lo = pclk();
        g_blob_cont_ticks += e1.ev_lo - e0.ev_lo; g_blob_conts++;
        for (q = 0; q < 8 && g_bp_name[q] && g_bp_name[q] != nm; q++) ;
        if (q < 8) { g_bp_name[q] = nm; g_bp_ticks[q] += e1.ev_lo - e0.ev_lo; g_bp_n[q]++; g_bp_blit[q] += gpu_blit_time - bt0; if (e1.ev_lo - e0.ev_lo > g_bp_max[q]) g_bp_max[q] = e1.ev_lo - e0.ev_lo; }
        if (r >= 0) return r;
        g_blob_fallback++;
        gpu_interp_start(gpu_blob_pc);
    }
    {
        struct EClockVal e0, e1;
        int r;
        e0.ev_lo = pclk();
        r = gpu_interp_slice(limit);
        e1.ev_lo = pclk();
        g_interp_ticks += e1.ev_lo - e0.ev_lo;
        return r;
    }
}

extern volatile ULONG g_in_fast, g_gpu_defer_req;
static int g_gpu_user;
extern ULONG g_tramp_top;
static volatile int g_gpu_defer_cont;
static int g_gpu_cont_user = 1;          /* GPUPOLL=SUPER: old way, polled GPU programs run on in the exception */
static ULONG g_gpu_cont_n, g_gpu_go_nested;

/* A GPU program outside the maze working for long (title fade t3: ~80 ms a step): on the Jaguar the 68k's VBlank
 * interrupt goes on meanwhile (animations, music hooks).  At every blit of such a program a tick that has come is
 * given here: the VBlank handler and, when due, the picture (GPUVBL=ON; off by default: on the 68060 alone the
 * pictures then take the time the fade needs, test 15.12.2026). */
static int g_gpu_vbl = 0, g_in_poll;   /* GPUVBL=ON: test (the title fade then hardly moves on: a picture at every tick) */
static ULONG g_gpu_vbl_n;
/* ---- Jaguar hardware access from the bus-error paths (supervisor, no OS) ---- */
ULONG avp_io_read(ULONG a, int size)
{
    g_io_r++;
    if (gpu_running() && a >= 0xF02100UL && a < 0xF04000UL && !g_in_gpu_c) {   /* 68k polls the GPU: let it run */
        if (g_in_fast && g_gpu_user && g_tramp_top && g_gpu_cont_user) {
            /* in user mode right after this instruction (avp_gpu_deferred), not here in the exception: a GPU program
             * the 68k polls (the JPEG decoder of the intro and menus) ran for seconds with the system stopped - no
             * VBlank (animations), no sound process.  The 68k sees the result at its next poll. */
            if (!g_gpu_defer_req) { g_gpu_defer_cont = 1; g_gpu_defer_req = 1; }
        } else {
            g_gpu_slices++;
            if (gpu_step(20000) < 0) g_gpu_err++;
        }
    }
    return jhw_read(a, size);
}
#define RDL(p) ((ULONG)(p)[0] << 24 | (ULONG)(p)[1] << 16 | (ULONG)(p)[2] << 8 | (p)[3])
void avp_io_write(ULONG a, int size, ULONG v) { g_io_w++; jhw_write(a, v, size); }

/* DUMPGO=n: RAM, GPU RAM, TOM, GPU registers (struct, big endian) at GPU start n; DUMPAFTER=1: after its first slice */
static void avp_snap(void)
{
    CopyMem(g_ram, g_snap, RAM_SIZE); CopyMem(gpu_ram, g_snap + RAM_SIZE, 0x1000); CopyMem(jhw_tom, g_snap + RAM_SIZE + 0x1000, 0x400);
    CopyMem(&gpu, g_snap + RAM_SIZE + 0x1400, sizeof gpu);
    *(ULONG *)(g_snap + RAM_SIZE + 0x1400 + 0x200) = (ULONG)gpu_int_pc;
    *(ULONG *)(g_snap + RAM_SIZE + 0x1400 + 0x204) = (ULONG)gpu_int_icount;
    g_quit = 1;
}
static ULONG g_gpu_c_ticks, g_gpu_c_runs, g_gpu_c_draws, g_first_draw_vb;
static ULONG g_lev_set_vb, g_lev_set_clk, g_lev_wait_draw;   /* GOLEVEL / level change log (level_step) */
static int g_objptr_patched, g_quick_patched;
static UBYTE g_quick_orig[20];   /* the code the QUICK patch replaces */
static int g_menu_quit;                   /* QUIT added to the main menu */
#define MENU_CHOICE  0x4BF54              /* the cursor line (Choice), Choice+8: 0 = the main menu */
static volatile int g_reset_hold;           /* VBlanks the pad's * and # stay held for (Esc in play) */
static ULONG g_last_maze_vb;
static int g_gpu2c = 1, g_no_wt;
static ULONG g_gs_pc[32], g_gs_68k[32], g_gs_tick[32], g_gs_res[32], g_gs_p0[32][8], g_gs_p1[32][8], g_gs_crc[32];
extern volatile ULONG g_in_fast, g_gpu_defer_req, g_gpu_defer_n;
static int g_gpu_user = 1;                   /* GPUSUPER: run the GPU inside the bus error (no task switches) */
static u32 g_gpu_defer_pc;
static ULONG g_tramp_stack[16384];           /* 64 KB for the GPU run in user mode */
ULONG g_tramp_sp, g_tramp_top;
static void avp_gpu_go2(u32 pc);
static int g_tl_on;                          /* TIMELINE (defined below) */
/* where the game's own time goes (68k code between the GPU programs and the waits): time from one event to the next,
 * by the pair of events; events: a GPU program's start / end (its PC), the wait for the VBlank's start (1) / end (2) */
static const char *g_wave_name = "PROGDIR:jerry_wave.bin";
static int g_wave_ok;
static ULONG g_snd_ur0, g_snd_b0;          /* sound underruns / buffers before the first maze frame */
#define GAP_MAX 24
static struct { ULONG from, to, ticks, n; } g_gap[GAP_MAX];
static ULONG g_gap_ev, g_gap_t;
static int g_gap_on;
static void gap_mark(ULONG ev)
{
    ULONG t;
    int i;
    if (!g_gap_on) return;
    t = pclk();
    if (g_gap_ev) {
        for (i = 0; i < GAP_MAX - 1 && g_gap[i].n && (g_gap[i].from != g_gap_ev || g_gap[i].to != ev); i++) ;
        g_gap[i].from = g_gap_ev; g_gap[i].to = ev; g_gap[i].ticks += t - g_gap_t; g_gap[i].n++;
    }
    g_gap_ev = ev; g_gap_t = pclk();
}
static void avp_gpu_go(u32 pc)
{
    if (g_in_gpu_c) { g_gpu_go_nested++; return; }   /* started from the VBlank while a GPU program runs: not expected */
    if (g_in_fast && g_gpu_user && g_tramp_top) { g_gpu_defer_pc = pc; g_gpu_defer_req = 1; return; }
    avp_gpu_go2(pc);
}
void avp_gpu_deferred(void)                  /* user mode, own stack; the VBlank exception held back meanwhile */
{
    ULONG old = SetExcept(0, g_vbm);
    if (g_gpu_defer_cont) {                  /* a GPU program polled by the 68k: one more slice, the VBlank allowed meanwhile */
        g_gpu_defer_cont = 0; g_gpu_cont_n++;
        SetExcept(old, g_vbm);
        g_in_gpu_c = 1; g_phase = 2;
        if (gpu_running()) { g_gpu_slices++; if (gpu_step(20000) < 0) g_gpu_err++; }
        g_in_gpu_c = 0; g_phase = 0;
        return;
    }
    gap_mark(g_gpu_defer_pc);
    g_phase = 1;
    avp_gpu_go2(g_gpu_defer_pc);
    g_phase = 0;
    gap_mark(g_gpu_defer_pc | 0x80000000UL);
    SetExcept(old, g_vbm);
}
/* The motion tracker's sweep (HUD.S: scope_frame $3107A, 0..7, one step per game frame, the click at 0) runs at the
 * game's frame rate: 12.5 steps a second on the Jaguar, twice that here.  MTRATE (default): one step every 80 ms of
 * real time, whatever the frame rate; between the steps the same picture is drawn again and no click comes.
 * Done where the game starts the tracker's GPU program: the frame number it passes (GPUBUF6 $7F98) and scope_frame,
 * which the game tests for the click after the GPU program, are both set here. */
static int g_mt_rate = 1, g_mt_idx = -1;
static ULONG g_mt_last, g_mt_steps, g_mt_holds;
static void mt_pace(void)
{
    ULONG now = pclk(), period = 709379UL * 80 / 1000;
    int step = 0;
    if (g_mt_idx < 0) { g_mt_idx = (int)(*(volatile UWORD *)(g_ram + 0x3107A)) & 7; g_mt_last = now; step = 1; }
    else if (now - g_mt_last >= period) {
        g_mt_idx = (g_mt_idx + 1) & 7; step = 1;
        g_mt_last = (now - g_mt_last >= 2 * period) ? now : g_mt_last + period;   /* slower than 12.5: every frame */
    }
    if (step) g_mt_steps++; else g_mt_holds++;
    *(volatile ULONG *)(g_ram + 0x7F98) = (ULONG)g_mt_idx;
    *(volatile UWORD *)(g_ram + 0x3107A) = (UWORD)((step || g_mt_idx) ? g_mt_idx : 1);   /* 0 = click: only on its step */
}
static void avp_gpu_go2(u32 pc)
{
    int r;
    long i0 = gpu_int_icount;
    ULONG k = g_gpu_go & 31;
    g_gs_pc[k] = pc; g_gs_68k[k] = g_fast_last_pc; g_gs_tick[k] = g_ticks;
    if (g_mt_rate && pc == 0xF03220 && g_fast_last_pc == 0x12654) mt_pace();
    if (g_snap && (long)g_gpu_go == g_dumpgo && !g_dumpafter) avp_snap();
    { int j; ULONG c = 0; for (j = 0; j < 8; j++) g_gs_p0[k][j] = ((ULONG *)(g_ram + 0x7F80))[j];
      for (j = 0; j < 0x1000; j += 4) c = (c << 1 | c >> 31) ^ *(ULONG *)(gpu_ram + j); g_gs_crc[k] = c; }
    if (g_gpu_go == 200) membench(1, g_ram);
    g_gpu_go++;
    g_last_gpu_pc = pc;
    gpu_blob_cur = NULL;
    if (g_gpu2c && gpu_maze_code_ready(pc)) {        /* maze code: translated C (gpu_code.c), runs to its end now */
        struct EClockVal e0, e1;
        gpu_interp_stop();
        e0.ev_lo = pclk();
        {   ULONG r0 = g_render_ticks;
            jag_rgb_begin();                         /* RGB=ON: the maze screens in RGB565 */
            { extern int gpu_overlay; extern long gpu_blits; extern u32 gpu_blit_px; g_pp_ov = gpu_overlay; g_pp_b0 = gpu_blits; g_pp_p0 = gpu_blit_px; { extern u32 gpu_blit_time; g_pp_t0 = gpu_blit_time; } }
            if (pc == 0xF031A2) maze_tex_reset();    /* InitMaze: a level starts, the wall texture copies are void */
            gpu_run(pc);
            jag_rgb_end();
            e1.ev_lo = pclk();
            g_gpu_c_ticks += (e1.ev_lo - e0.ev_lo) - (g_render_ticks - r0);   /* without pictures made meanwhile */
            {   int q; ULONG d = (e1.ev_lo - e0.ev_lo) - (g_render_ticks - r0);
                ULONG key = pc | (ULONG)g_pp_ov << 24;
                for (q = 0; q < 8 && g_pp_pc[q] && g_pp_pc[q] != key; q++) ;
                if (q < 8) { extern long gpu_blits; extern u32 gpu_blit_px; g_pp_bl[q] += gpu_blits - g_pp_b0; { extern u32 gpu_blit_time; g_pp_bt[q] += gpu_blit_time - g_pp_t0; } g_pp_px[q] += gpu_blit_px - g_pp_p0; g_pp_pc[q] = key; g_pp_t[q] += d; g_pp_n[q]++; if (d > g_pp_max[q]) g_pp_max[q] = d; } }
        }
        g_gpu_c_runs++;
        if (pc == 0xF03000) g_last_maze_vb = g_vb_n;
        if (pc == 0xF03000 && !g_gpu_c_draws && g_quick_patched == 1) {
            /* QUICK: the patch goes once the game runs - the cartridge's reset (Esc in play) must find the real menus */
            memcpy(g_ram + 0x877A, g_quick_orig, sizeof g_quick_orig);
            CacheClearU();
            g_quick_patched = 2;
        }
        if (pc == 0xF03000 && !g_gpu_c_draws) { gpu_bt_tab_on = g_gap_on = 1; g_snd_ur0 = snd_stat_underrun; g_snd_b0 = snd_stat_bufs; }
        if (pc == 0xF03000 && !g_gpu_c_draws++) { g_first_draw_vb = g_vb_n; g_wall_draw = pclk(); g_sw_draw = *(volatile ULONG *)(g_ram + 0x2F548); }
        if (pc == 0xF03000 && g_lev_wait_draw) {      /* the first maze frame of a new level: how long the change took */
            g_lev_wait_draw = 0;
            nlog("[level] first frame of level %u at VBlank %lu, %lu ms after new_level\n", (unsigned)(g_ram[0x2F5AA] << 8 | g_ram[0x2F5AB]),
                 (unsigned long)g_vb_n, (unsigned long)((pclk() - g_lev_set_clk) / 709));
        }
        g_gs_res[k] = 0;
        return;
    }
    if (g_blobs) {
        const GpuBlob *b = gpu_blob_find_pc(pc);
        if (b) {
            struct EClockVal e0, e1;
            gpu_interp_stop();
            e0.ev_lo = pclk();
            {   ULONG r0 = g_render_ticks;
                g_gt_on = gt_paced(b->name);
                gt_begin();
                if (g_tl_on && g_lev_wait_draw) nlog("[go] tick %lu vb %lu: %s at %06lX\n", (unsigned long)g_ticks, (unsigned long)g_vb_n, b->name, (unsigned long)pc);
                int jp = pc == 0xF03000 && (!strcmp(b->name, "jpeg16") || !strcmp(b->name, "jpeg"));
                if (jp && jc_on && jc_start()) r = 1;   /* a remembered picture: copied */
                else r = 0x7FFF;
                if (jp && g_tl_on)
                    nlog("[jpeg] vb %lu: src %08lX typ %u %ux%u: %s\n", (unsigned long)g_vb_n, (unsigned long)((ULONG)gpu_ram[0xF40] << 24 | (ULONG)gpu_ram[0xF41] << 16 | (ULONG)gpu_ram[0xF42] << 8 | gpu_ram[0xF43]),
                         (unsigned)g_ram[0x2EF65], (unsigned)(g_ram[0x2EF5E] << 8 | g_ram[0x2EF5F]), (unsigned)(g_ram[0x2EF60] << 8 | g_ram[0x2EF61]), jc_on ? jc_why : "off");
                if (r == 0x7FFF) r = gpu_blob_go(b, pc);
                gt_end();
                e1.ev_lo = pclk();
                g_blob_ticks += (e1.ev_lo - e0.ev_lo) - (g_render_ticks - r0);
                {   int q; ULONG d = (e1.ev_lo - e0.ev_lo) - (g_render_ticks - r0);   /* by name, as the polled slices */
                    for (q = 0; q < 8 && g_bp_name[q] && g_bp_name[q] != b->name; q++) ;
                    if (q < 8) { g_bp_name[q] = b->name; g_bp_ticks[q] += d; g_bp_n[q]++; if (d > g_bp_max[q]) g_bp_max[q] = d; } }
            }
            g_blob_runs++;
            if (r >= 0) { g_gs_res[k] = 0; return; }   /* (the jpeg cache: gpu_blob_end_hook) */
            g_blob_fallback++; g_blob_fb_pc = gpu_blob_pc; g_blob_fb_name = b->name;
            pc = gpu_blob_pc;
        }
    }
    gpu_interp_start(pc);
    r = gpu_interp_slice(g_gpu_limit);
    if (r < 0) g_gpu_err++;
    if (g_snap && (long)g_gpu_go - 1 == g_dumpgo && g_dumpafter) avp_snap();
    g_gs_res[k] = (ULONG)(gpu_int_icount - i0) | (r == 0 ? 0x80000000UL : 0);
    { int j; for (j = 0; j < 8; j++) g_gs_p1[k][j] = ((ULONG *)(g_ram + 0x7F80))[j]; }
}
static u32 gio_rd32(u32 a) { return jhw_read(a, 4); }
static int gio_wr32(u32 a, u32 v) { jhw_write(a, v, 4); return 1; }
static u32 gio_rd(u32 a, int size) { return jhw_read(a, size); }
static int gio_wr(u32 a, u32 v, int size) { jhw_write(a, v, size); return 1; }

/* SCRIPT="F:+key,F:-key,...": pad keys by VBlank number (names as in jagpc -script) */
static const char *g_script, *g_script_pos;
static ULONG g_script_ev[8][3], g_script_nev;   /* test log: VBlank, key, down of the first script events */
static void script_step(void)
{
    static const char *n[JK_N] = { "up", "down", "left", "right", "a", "b", "c", "pause", "option", "0", "1", "2", "3", "4", "5",
                                   "6", "7", "8", "9", "star", "hash" };
    const char *s = g_script_pos ? g_script_pos : g_script;
    while (*s) {
        ULONG f = 0;
        int down, k, len;
        const char *q = s;
        while (*q >= '0' && *q <= '9') f = f * 10 + (ULONG)(*q++ - '0');
        if (f > g_vb_n) break;
        if (*q++ != ':') { g_script = NULL; return; }
        down = *q++ == '+';
        for (len = 0; q[len] && q[len] != ','; len++) ;
        for (k = 0; k < JK_N; k++) if ((int)strlen(n[k]) == len && !strncmp(q, n[k], len)) {
            jhw_keys[k] = (u8)down;
            if (g_script_nev < 8) { g_script_ev[g_script_nev][0] = g_vb_n; g_script_ev[g_script_nev][1] = (ULONG)k; g_script_ev[g_script_nev++][2] = (ULONG)down; }
        }
        s = q + len;
        if (*s == ',') s++;
    }
    g_script_pos = s;
}

/* GOLEVEL="V:L:X:Y,...": test of level changes (air ducts, 16.12.2026). V VBlanks after the first maze frame the game
 * gets new_level = L and new_x / new_y = cell X / Y (middle of the cell), as find_exit (DOORS.S) does for a duct panel.
 * cur_level $2F5AA, new_level $2F5AC, new_x $2F5AE, new_y $2F5B2 (LEVELS.S bss, World cartridge = RDB build).
 * Every change of cur_level goes to the log with the VBlank and the time since new_level was set. */
static const char *g_golevel;
static void level_step(void)
{
    static UWORD last = 0xFFFF, last_new;
    UWORD cur = (UWORD)(g_ram[0x2F5AA] << 8 | g_ram[0x2F5AB]), nw = (UWORD)(g_ram[0x2F5AC] << 8 | g_ram[0x2F5AD]);
    if (nw && nw != last_new) {
        g_lev_set_vb = g_vb_n; g_lev_set_clk = pclk();
        nlog("[level] new_level %u (from %u) at VBlank %lu\n", (unsigned)nw, (unsigned)cur, (unsigned long)g_vb_n);
    }
    last_new = nw;
    if (cur != last) {
        if (last != 0xFFFF)
            nlog("[level] cur_level %u -> %u at VBlank %lu (%lu VBlanks, %lu ms after new_level)\n", (unsigned)last, (unsigned)cur,
                 (unsigned long)g_vb_n, (unsigned long)(g_vb_n - g_lev_set_vb), (unsigned long)((pclk() - g_lev_set_clk) / 709));
        last = cur;
        g_lev_wait_draw = 1;
    }
    if (g_golevel && *g_golevel && g_gpu_c_draws) {
        const char *q = g_golevel;
        ULONG v = strtoul(q, (char **)&q, 10), l, x, y;
        if (g_vb_n < g_first_draw_vb + v) return;
        if (*q++ != ':') { g_golevel = NULL; return; }
        l = strtoul(q, (char **)&q, 10); if (*q++ != ':') { g_golevel = NULL; return; }
        x = strtoul(q, (char **)&q, 10); if (*q++ != ':') { g_golevel = NULL; return; }
        y = strtoul(q, (char **)&q, 10);
        if (*q == ',') q++;
        g_golevel = q;
        x = x << 16 | 0x8000; y = y << 16 | 0x8000;
        g_ram[0x2F5AE] = (UBYTE)(x >> 24); g_ram[0x2F5AF] = (UBYTE)(x >> 16); g_ram[0x2F5B0] = (UBYTE)(x >> 8); g_ram[0x2F5B1] = (UBYTE)x;
        g_ram[0x2F5B2] = (UBYTE)(y >> 24); g_ram[0x2F5B3] = (UBYTE)(y >> 16); g_ram[0x2F5B4] = (UBYTE)(y >> 8); g_ram[0x2F5B5] = (UBYTE)y;
        g_ram[0x2F5AC] = (UBYTE)(l >> 8); g_ram[0x2F5AD] = (UBYTE)l;
        nlog("[level] GOLEVEL: level %lu cell %lu,%lu at VBlank %lu\n", (unsigned long)l, (unsigned long)(x >> 16), (unsigned long)(y >> 16), (unsigned long)g_vb_n);
    }
}

/* ---- VBlank, render, waits (user mode, game task, MMU context) ---- */
static ULONG g_render_ticks, g_vb_ticks, g_render_vb, g_render_swap;
static int g_tracker, g_godmode;            /* TRACKER=ON: motion tracker from the start; GODMODE=ON: all weapons, full ammo */
static int g_min_frames, g_vb_us = 20000;  /* FPS=: VBlanks per game frame forced into min_frames ($2EEA0), VBlank period */
static int g_maze_c = 3;                   /* maze routines in C: 1 DrawCeiling, 2 DrawWalls; MAZE=GPU none, MAZE=CEIL only DrawCeiling */
static int g_full, g_quick = -1;          /* SCREEN=FULL: own RTG screen with the game area only; QUICK: start in the game */
static int g_out_w = OUT_W, g_out_h = OUT_H, g_out_vc0 = 0;
static int g_render_menu = 2;             /* RENDERMENU=n: outside play a picture every n VBlanks (the OP showed every one) */
static int g_render_every = 4;            /* RENDER=n: Object Processor picture at least every n VBlanks, else after a game frame */
static ULONG g_rend_last;                 /* E-Clock ticks of the last picture composed by the 68060 */
static ULONG g_load_sig, g_load_skipped;  /* level loading: signature of the last picture, pictures left out */
static int g_load_pic;                    /* LOADPIC=ON: pictures while a level loads as out of play */
static ULONG g_last_sleep_vb;             /* VBlank of the game's last sleep in `stop`: a loading game does not sleep */
static int render_due(void)
{
    ULONG sw = *(volatile ULONG *)(g_ram + 0x2F548);   /* screen swaps of the game (one per game frame) */
    int play = g_gpu_c_draws && g_vb_n - g_last_maze_vb < 25;
    int every = play ? g_render_every : g_render_menu;   /* intro, menus: more often */
    /* in a game (a maze drawn, no intro program t3 / t4 since): only there the limits of level loading below; after
     * Esc (reset of the cartridge) the intro and the menus ran at 12-16 pictures a second instead of 25 (user 17.12.2026) */
    int sess = g_gpu_c_draws && g_last_maze_vb && !(g_t34_seen && g_t34_vb > g_last_maze_vb);
    /* a level being loaded (after the game's first maze picture, out of play): pictures at most about a quarter of
     * the time.  Leaving an air duct the faded screen is a full-screen 1-bit RMW layer of 40-45 ms a picture on
     * the 68060; every 2nd VBlank that left the loading (JPEG walls on the GPU) 1% of the time - the game looked
     * hung for minutes (user 16.12.2026) */
    if (!play && sess && g_rend_last > 7000UL) {
        ULONG need = g_rend_last * 4UL / 14188UL;           /* VBlanks of 20 ms (E-Clock 709 379 Hz) */
        if (need > 25) need = 25;
        if ((ULONG)every < need) every = (int)need;
    }
    /* a level being loaded (from the change of cur_level to its first maze picture): the screen stands still while
     * the walls are unpacked - a picture only when the list, CLUT or the shown buffer changed, else 4 a second
     * (pixels drawn into the same buffer show at most 1/4 s late).  LOADPIC=ON: the old way */
    if (!play && sess && g_lev_wait_draw && !g_load_pic && (g_ram[0x2F5AA] | g_ram[0x2F5AB]) && g_vb_n - g_last_sleep_vb > 5) {
        ULONG sig = jhw_op_sig();
        if (sig != g_load_sig || sw != g_render_swap || g_vb_n - g_render_vb >= 12) {
            g_load_sig = sig; g_render_swap = sw; g_render_vb = g_vb_n;
            return 1;
        }
        g_load_skipped++;
        return 0;
    }
    if (sw != g_render_swap || g_vb_n - g_render_vb >= (ULONG)every) {
        g_render_swap = sw; g_render_vb = g_vb_n;
        return 1;
    }
    return 0;
}
static ULONG g_sw_seen, g_sw_vb, g_sw_last_t, g_sw_last_n, g_sw_hist[10], g_sw_map[2][10], g_sw_mapt[2], g_sw_t;   /* game frames: VBlanks between picture swaps */
/* what a game frame's time went to (15.12.2026: why some frames take 6-7 VBlanks): counters at the last swap, the
 * sums for frames of 3 VBlanks and the first slow frames (5 and more) one by one */
static ULONG g_idle_ticks, g_vb_late, g_vb_dropped;   /* tentative: defined below */
extern u32 gpu_blit_time;
enum { FQ_MS, FQ_GPUC, FQ_BLOB, FQ_BLIT, FQ_REND, FQ_NREND, FQ_IDLE, FQ_WAITS, FQ_TICKS, FQ_LATE, FQ_DROP, FQ_N };
static ULONG g_fq_last[FQ_N], g_fq_norm[FQ_N], g_fq_norm_n, g_fq_slow[40][FQ_N + 3], g_fq_slow_n;
static void fq_frame(ULONG d, int map, ULONG now)
{
    ULONG cur[FQ_N], v[FQ_N];
    int i;
    cur[FQ_MS] = now; cur[FQ_GPUC] = g_gpu_c_ticks; cur[FQ_BLOB] = g_blob_ticks + g_blob_cont_ticks; cur[FQ_BLIT] = gpu_blit_time;
    cur[FQ_REND] = g_render_ticks; cur[FQ_NREND] = g_renders; cur[FQ_IDLE] = g_idle_ticks; cur[FQ_WAITS] = g_waits;
    cur[FQ_TICKS] = g_ticks; cur[FQ_LATE] = g_vb_late; cur[FQ_DROP] = g_vb_dropped;
    for (i = 0; i < FQ_N; i++) { v[i] = cur[i] - g_fq_last[i]; g_fq_last[i] = cur[i]; }
    if (d == 3 && map) { for (i = 0; i < FQ_N; i++) g_fq_norm[i] += v[i]; g_fq_norm_n++; }
    else if (d >= 5 && g_fq_slow_n < 40) {
        for (i = 0; i < FQ_N; i++) g_fq_slow[g_fq_slow_n][i] = v[i];
        g_fq_slow[g_fq_slow_n][FQ_N] = d; g_fq_slow[g_fq_slow_n][FQ_N + 1] = (ULONG)map; g_fq_slow[g_fq_slow_n++][FQ_N + 2] = g_vb_n;
    }
}
static void fq_log(void)
{
    ULONG i;
    if (g_fq_norm_n) {
        ULONG n = g_fq_norm_n; const ULONG *a = g_fq_norm;
        nlog("[frames] %lu frames of 3 VBlanks with the map, each: %lu ms; maze C %lu us, other GPU programs %lu us, blits %lu us, pictures %lu.%lu taking %lu us, asleep %lu us in %lu.%lu waits, ticks %lu.%lu\n",
             (unsigned long)n, (unsigned long)(a[FQ_MS] / 709 / n), (unsigned long)(a[FQ_GPUC] / n * 141 / 100), (unsigned long)(a[FQ_BLOB] / n * 141 / 100),
             (unsigned long)(a[FQ_BLIT] / n * 141 / 100), (unsigned long)(a[FQ_NREND] / n), (unsigned long)(a[FQ_NREND] * 10 / n % 10),
             (unsigned long)(a[FQ_REND] / n * 141 / 100), (unsigned long)(a[FQ_IDLE] / n * 141 / 100), (unsigned long)(a[FQ_WAITS] / n),
             (unsigned long)(a[FQ_WAITS] * 10 / n % 10), (unsigned long)(a[FQ_TICKS] / n), (unsigned long)(a[FQ_TICKS] * 10 / n % 10));
    }
    for (i = 0; i < g_fq_slow_n; i++) {
        const ULONG *a = g_fq_slow[i];
        nlog("[frames] slow at VBlank %lu: %lu VBlanks, map %lu, %lu ms; maze C %lu us, other GPU %lu us, blits %lu us, pictures %lu taking %lu us, asleep %lu us in %lu waits, ticks %lu, VBlanks late %lu dropped %lu\n",
             (unsigned long)a[FQ_N + 2], (unsigned long)a[FQ_N], (unsigned long)a[FQ_N + 1], (unsigned long)(a[FQ_MS] / 709), (unsigned long)(a[FQ_GPUC] * 141 / 100),
             (unsigned long)(a[FQ_BLOB] * 141 / 100), (unsigned long)(a[FQ_BLIT] * 141 / 100), (unsigned long)a[FQ_NREND], (unsigned long)(a[FQ_REND] * 141 / 100),
             (unsigned long)(a[FQ_IDLE] * 141 / 100), (unsigned long)a[FQ_WAITS], (unsigned long)a[FQ_TICKS], (unsigned long)a[FQ_LATE], (unsigned long)a[FQ_DROP]);
    }
}
static int vb_deliver(void)
{
    UWORD old;
    if (g_wall_draw) {                     /* in play: the swap counter at each VBlank */
        ULONG sw = *(volatile ULONG *)(g_ram + 0x2F548);
        if (sw != g_sw_seen) {
            ULONG now = pclk();
            if (g_sw_vb) {                  /* also apart: frames with the automap shown (map_on $391F2) and without */
                ULONG d = g_vb_n - g_sw_vb; int m = g_ram[0x391F2] != 0;
                g_sw_hist[d < 9 ? d : 9]++; g_sw_map[m][d < 9 ? d : 9]++; g_sw_mapt[m] += now - g_sw_t;
                fq_frame(d, m, now);
            } else fq_frame(0, 0, now);
            g_sw_seen = sw; g_sw_vb = g_vb_n; g_sw_last_t = now; g_sw_last_n = sw; g_sw_t = now;
        }
    }
    jhw_int1_pending |= 1;
    if (!(jhw_int1_enable & 1)) return 0;
    if ((g_md_sr_hi & 7) >= 2) { g_vb_pending = 1; g_vb_masked++; return 0; }
    old = g_md_sr_hi;
    g_md_sr_hi = (UWORD)((old & ~7) | 2);
    ev("vb in", old, g_in_wait);
    {
        struct EClockVal e0, e1;
        e0.ev_lo = pclk();
        { int ph = g_phase; g_phase = 7; us_vblank_call(VB_HANDLER, (ULONG)old << 8); g_phase = ph; }
        e1.ev_lo = pclk();
        g_vb_ticks += e1.ev_lo - e0.ev_lo;
    }
    ev("vb out", g_md_sr_hi, 0);
    g_vb_n++;
    if (g_min_frames && g_ram[0x2EEA1] >= 4 && g_ram[0x2EEA1] <= 5) {   /* min_frames set by the game for PAL / NTSC */
        g_ram[0x2EEA0] = 0; g_ram[0x2EEA1] = (UBYTE)g_min_frames;
    }
    if (g_vb_us != 20000 && g_ram[0x2EE9F] == 50) g_ram[0x2EE9F] = 60;
    if ((g_tracker || g_godmode) && g_ram[0x2F216] == 0 && g_ram[0x2F217] == 44 && g_ram[0x2F226] == 1 && g_ram[0x2F227] == 8) {
        /* the marine in the maze (max ammo 44 and 264 in ammo_info $2F214, World cartridge) */
        if (g_tracker) g_ram[0x3106C] = g_ram[0x3106D] = 0xFF;          /* show_mt: as if the tracker was picked up */
        if (g_godmode) {
            int w;
            g_ram[0x2F30A] |= 0x1E;                                     /* cur_weps: weapons 1-4 */
            for (w = 0; w < 4; w++) {                                   /* ammo_cur = ammo_max */
                g_ram[0x2F214 + 16 * w] = g_ram[0x2F216 + 16 * w];
                g_ram[0x2F215 + 16 * w] = g_ram[0x2F217 + 16 * w];
            }
        }
    }   /* one_sec: VBlanks per second (60 Hz VBlank) */
    if (g_script) script_step();
    level_step();
    if (g_menu_quit) {                     /* the cursor may go down to QUIT in the main menu only (RESTORE GAME: 4 lines) */
        UBYTE want = *(volatile ULONG *)(g_ram + MENU_CHOICE + 8) == 0 ? 4 : 3;
        if (g_ram[0x1F4CD] != want) { g_ram[0x1F4CD] = want; CacheClearU(); }
    }
    if (g_reset_hold) {                     /* Esc in play: * and # held 20 VBlanks = the cartridge's reset to the title */
        int on = --g_reset_hold != 0;
        jhw_keys[JK_STAR] = jhw_keys[JK_HASH] = (u8)on;
    }
    if (g_quick >= 0 && !g_gpu_c_draws)    /* QUICK: the game waits for A before the first maze frame */
        jhw_keys[JK_A] = (u8)((g_vb_n % 50) < 5);
    return 1;
}

extern int jhw_lut_small;
#define AVP_CPU_STR "68060"

static void render2(void);
static void blit_crit(int on) { if (on) Forbid(); else Permit(); }
static const char *g_slowsnap; static UBYTE *g_slowsnap_buf; static ULONG g_slowsnap_vb, g_slowsnap_us;
static void render(void) { int ph = g_phase; g_phase = 3; render2(); g_phase = ph; }
static void render2(void)
{
    int k, ok;
    struct EClockVal e0, e1;
    ev("render", 0, 0);
    k = g_fb_next;
    jhw_vbl = g_vb_n;
    { extern int jhw_op_intro; jhw_op_intro = g_gpu_time && (!g_t34_seen || g_vb_n - g_t34_vb < 150); }   /* as gt_paced */
    e0.ev_lo = pclk();
    if (g_vbm_ok)                          /* straight into the bitmap in VRAM (lines by MOVE16, only written) */
        ok = jhw_op_frame(g_vaddr[k], (int)(g_vbpr / 2), g_out_w, g_out_h, 0, g_out_vc0);
    else
        ok = jhw_op_frame(g_fb[k], g_out_w, g_out_w, g_out_h, 0, g_out_vc0);
    e1.ev_lo = pclk();
    g_render_ticks += e1.ev_lo - e0.ev_lo;
    g_rend_last = e1.ev_lo - e0.ev_lo;
    /* SLOWSNAP=file: the state (RAM, TOM, CLUT - an .op file for opbench) of the first picture in play that took over
     * 40 ms, 300 VBlanks after the first maze picture or later */
    if (g_slowsnap && !g_slowsnap_buf && g_wall_draw && g_vb_n > g_first_draw_vb + 300 && e1.ev_lo - e0.ev_lo > 28375UL
        && (g_slowsnap_buf = AllocVec(0x200600, MEMF_FAST))) {
        memcpy(g_slowsnap_buf, g_ram, 0x200000); memcpy(g_slowsnap_buf + 0x200000, jhw_tom, 0x400);
        memcpy(g_slowsnap_buf + 0x200400, jhw_clut, 0x200);
        g_slowsnap_vb = g_vb_n; g_slowsnap_us = (e1.ev_lo - e0.ev_lo) * 141 / 100;
    }
    if (!ok) return;
    g_fb_shown = k;
    g_fb_next = k ^ 1;
    g_renders++;
}

static void avp_exit(int why)
{
    g_armed = 0;
    longjmp(g_jb, why);
}

static int g_vb_early = 1, g_vb_lead;   /* VBlanks given ahead of the ticker (0 or 1) */
static ULONG g_vb_borrowed;
/* The Jaguar's VBlank comes every 20 ms whatever the game does.  Here each tick of the ticker (g_ticks) is one VBlank;
 * g_vb_done counts the ticks given to the game, so ticks that came while the game was busy (a long picture, loading)
 * are given late instead of lost (up to VB_CATCHUP at once): the game's timers (intro, countdowns) keep real time.
 * VBCATCHUP=OFF: as before, one VBlank per signal. */
#define VB_CATCHUP 4
static int g_vb_catchup = 1;
static ULONG g_vb_done, g_vb_late, g_vb_dropped, g_vb_drop_at[16][3], g_vb_drop_n;
static int vb_ticks(void)                 /* the VBlanks due now, given to the game; 1 if one was delivered */
{
    int got = 0, n;
    ULONG t = g_ticks;
    if (!g_vb_catchup) { if (g_vb_lead) { g_vb_lead = 0; return 0; } g_vb_done = t; return vb_deliver(); }
    /* signed: a vb_ticks inside a VBlank given here (the task exception, gpu_poll) moves g_vb_done on past this t;
     * with `!=` this loop then ran ~4e9 times (after the 30 s pause of a bug report, 16.12.2026) */
    if ((LONG)(t - g_vb_done) > VB_CATCHUP) {
        if (g_vb_drop_n < 16) { g_vb_drop_at[g_vb_drop_n][0] = t; g_vb_drop_at[g_vb_drop_n][1] = t - g_vb_done - VB_CATCHUP; g_vb_drop_at[g_vb_drop_n++][2] = g_last_gpu_pc | (g_in_wait ? 0x80000000UL : 0); }
        g_vb_dropped += t - g_vb_done - VB_CATCHUP; g_vb_done = t - VB_CATCHUP;
    }
    for (n = 0; (LONG)(t - g_vb_done) > 0; n++) {
        g_vb_done++;
        if (g_vb_lead) { g_vb_lead = 0; continue; }   /* this tick's VBlank was given early */
        if (n) g_vb_late++;
        got |= vb_deliver();
    }
    return got;
}
static ULONG g_idle_ticks;              /* time asleep in `stop` (waiting for the VBlank): what the game leaves free */
void avp_wait_c(void)                      /* `stop #$2000` in VSync */
{
    ULONG s;
    g_waits++;
    gap_mark(1);
    ev("wait", 0, 0);
    g_in_wait = 1;
    SetExcept(0, g_vbm);
    /* VBEARLY (default): the VBlank the game sleeps for comes at once and the next tick of the ticker is swallowed
     * (us_wd_except_c), so the game never sleeps to the end of a 20 ms tick and still gets one VBlank per tick. */
    if (g_vb_early && !g_vb_lead && (g_vb_catchup ? g_ticks == g_vb_done : !(SetSignal(0, 0) & g_vbm))
        && !(SetSignal(0, 0) & SIGBREAKF_CTRL_C) && !g_quit) {
        g_vb_lead = 2; g_vb_borrowed++; s = 0;        /* 2: deliver now, then 1 = swallow the next tick */
    } else { struct EClockVal a, b; a.ev_lo = pclk();
      do s = Wait(g_vbm | SIGBREAKF_CTRL_C);
      while (g_vb_catchup && g_ticks == g_vb_done && !(s & SIGBREAKF_CTRL_C) && !g_quit);
      b.ev_lo = pclk(); g_idle_ticks += b.ev_lo - a.ev_lo; }
    g_in_wait = 0;
    g_last_sleep_vb = g_vb_n;
    SetExcept(g_vbm, g_vbm);
    if ((s & SIGBREAKF_CTRL_C) || g_quit) avp_exit(7);
    /* VBlank first, then the GPU: GPU programs sync on RAM flags the VBlank hook sets (title: $7FA8 from $1E804),
     * and the 68k clears the same flag as soon as it runs again, so the GPU must see it before the 68k does */
    {   int got;
        if (g_vb_lead == 2) { g_vb_lead = 1; got = vb_deliver(); if (g_vb_catchup) got |= vb_ticks(); }
        else got = vb_ticks();
        if (got && render_due()) render();
    }
    if (gpu_running()) { g_phase = 5; g_gpu_slices++; if (gpu_step(200000) < 0) g_gpu_err++; g_phase = 0; }
    ev("wait end", 0, 0);
    gap_mark(2);
}

ULONG us_wd_except_c2(ULONG sigs);
ULONG us_wd_except_c(ULONG sigs) { ULONG r; g_in_exc = 1; r = us_wd_except_c2(sigs); g_in_exc = 0; return r; }
ULONG us_wd_except_c2(ULONG sigs)          /* task exception: tick from the ticker */
{
    if (!g_armed) return sigs;
    ev("exc", sigs, g_in_wait);
    if (g_quit || (SetSignal(0, 0) & SIGBREAKF_CTRL_C)) avp_exit(7);
    if ((sigs & g_vbm) && !g_in_wait) {
        if (vb_ticks() && render_due()) {
            render();
        }
        if (gpu_running() && !g_in_gpu_c) { g_phase = 4; g_gpu_slices++; if (gpu_step(200000) < 0) g_gpu_err++; }
        g_phase = 0;
    }
    return sigs;
}

static void gpu_poll(void)
{
    if (!g_in_gpu_c || g_in_poll || g_ticks == g_vb_done || !g_armed) return;
    g_in_poll = 1; g_gpu_vbl_n++;
    gpu_yield_req = 1;                       /* and the 68k runs on after this slice (as it would beside the GPU) */
    if (vb_ticks() && render_due()) {
        render();
    }
    g_in_poll = 0;
}
void avp_exit_c(void) { avp_exit(1); }                     /* library hook: fetch from INVALID / watchdog */
static void avp_priv_exit(void) { avp_exit(10 + (int)g_us_priv_exit_reason); }

void avp_objptr_asm(void);
void avp_easy_asm(void);

/* DIFFICULTY=EASY / VERYEASY (user 16.12.2026: Easy - two shots kill what takes three): the damage every creature
 * got since its last turn is multiplied by 1.5 / 3, whatever did it (shot, disc, bolt, flames, explosion).
 * The creature loop of AMP.S (UpdateAMPs, RAM $1551E: move.l d0,a1 ; move.l d7,-(sp) ; move.l a0,-(sp), just
 * before the creature's handler) calls avp_easy_c with the creature (a0); its energy (amp_energy +$26) is compared
 * with the energy at its last turn, kept here per creature block (amp_size 48, 300 blocks).  A new creature in a
 * block (other type, more energy) or a new level starts it again; only the enemy types.  Normal: no patch at all. */
static int g_dmg_mul = 2;                  /* damage x g_dmg_mul / 2: 2 normal, 3 easy, 6 very easy */
static ULONG g_easy_hits, g_easy_patched;
static struct { ULONG a; UWORD cr; WORD e; } g_easy[512];
static UWORD g_easy_level = 0xFFFF;
void avp_easy_c(ULONG a)
{
    UBYTE *p = g_ram + a;
    UWORD lv = *(UWORD *)(g_ram + 0x2F5AA), cr = *(UWORD *)(p + 12);
    WORD e = *(WORD *)(p + 0x26);
    int k = (int)((a / 48) & 511);
    if (lv != g_easy_level) { memset(g_easy, 0, sizeof g_easy); g_easy_level = lv; }
    /* only the enemies (AC_ALIEN 0, PREDATOR 1, HUMAN 2, EGG 3, FACEHUG 4, ACRAWL 5, AQUEEN 37): sparks and blood
     * (AC_SPARK1/2, AC_ABLOOD/PBLOOD/MBLOOD) count their animation frames down in amp_energy to exactly 0 - a bigger
     * step jumped over 0 and the drop of blood stayed in the air (user 17.12.2026) */
    if (cr > 5 && cr != 37) { g_easy[k].a = 0; return; }
    if (g_easy[k].a != a || g_easy[k].cr != cr || e > g_easy[k].e) {
        g_easy[k].a = a; g_easy[k].cr = cr; g_easy[k].e = e;
        return;
    }
    if (e < g_easy[k].e) {
        LONG ne = (LONG)g_easy[k].e - ((LONG)g_easy[k].e - e) * g_dmg_mul / 2;
        if (ne < -32000) ne = -32000;
        e = (WORD)ne;
        *(WORD *)(p + 0x26) = e;
        g_easy_hits++;
    }
    g_easy[k].e = e;
}


/* jmp $8000 of the ROM boot (after the inflate): patch the RAM code, then go on */
static void avp_ram_patch(void)
{
    static const UBYTE stk[6] = { 0x2E, 0x7C, 0x00, 0x00, 0x75, 0x48 };
    static const UBYTE z[16] = { 0x21, 0xFC, 0, 0, 0, 0, 0, 0, 0x21, 0xFC, 0, 0, 0, 4, 0, 4 };
    static const UBYTE v[8] = { 0x21, 0xFC, 0, 0, 0x91, 0xB6, 0x01, 0x00 };
    UBYTE *r = g_ram;
    int i;
    if (!memcmp(r + 0x85AC, stk, 6)) {     /* back_in: move.l #STACK,a7 -> our Fast RAM stack */
        ULONG t = (ULONG)g_stack_top;
        r[0x85AE] = (UBYTE)(t >> 24); r[0x85AF] = (UBYTE)(t >> 16); r[0x85B0] = (UBYTE)(t >> 8); r[0x85B1] = (UBYTE)t;
    }
    if (!memcmp(r + 0x8FCE, z, 16))        /* InitJagu: stop object at $0 (page 0 is the Amiga's) */
        for (i = 0; i < 16; i += 2) { r[0x8FCE + i] = 0x4E; r[0x8FCF + i] = 0x71; }
    if (!memcmp(r + 0x918A, v, 8))         /* InitInts: VBlank vector $100 (we call $91B6 ourselves) */
        for (i = 0; i < 8; i += 2) { r[0x918A + i] = 0x4E; r[0x918B + i] = 0x71; }
    {                                      /* object list: bit 31 of a bitmap address = indirect (24-bit bus) */
        static const UBYTE op[10] = { 0x24, 0x68, 0, 0, 0x20, 0x0A, 0x6A, 0x02, 0x24, 0x52 };
        static const ULONG at[2] = { 0x93F6, 0x94BA };
        ULONG t = (ULONG)avp_objptr_asm;
        int k;
        for (k = 0; k < 2; k++) {
            UBYTE *q = r + at[k];
            if (memcmp(q, op, 10)) continue;
            q[0] = 0x4E; q[1] = 0xB9; q[2] = (UBYTE)(t >> 24); q[3] = (UBYTE)(t >> 16); q[4] = (UBYTE)(t >> 8); q[5] = (UBYTE)t;
            q[6] = 0x4E; q[7] = 0x71; q[8] = 0x4E; q[9] = 0x71;
            g_objptr_patched++;
        }
    }
    if (g_quick >= 0) { memcpy(g_quick_orig, r + 0x877A, sizeof g_quick_orig); g_quick_patched = avp_quick_patch(r, g_quick); }
    if (g_dmg_mul != 2) {                  /* DIFFICULTY: the creature loop calls avp_easy_asm (see avp_easy_c) */
        static const UBYTE lp[12] = { 0x22, 0x40, 0x2F, 0x07, 0x2F, 0x08, 0x4A, 0x79, 0x00, 0x02, 0xA6, 0xA8 };
        static const UBYTE en[8] = { 0x3E, 0x28, 0x00, 0x26, 0x31, 0x47, 0x00, 0x28 };
        UBYTE *q = r + 0x1551E;
        if (!memcmp(q, lp, 12) && !memcmp(q + 16, en, 8)) {
            ULONG t = (ULONG)avp_easy_asm;
            q[0] = 0x4E; q[1] = 0xB9; q[2] = (UBYTE)(t >> 24); q[3] = (UBYTE)(t >> 16); q[4] = (UBYTE)(t >> 8); q[5] = (UBYTE)t;
            g_easy_patched = 1;
        }
    }
    {   /* QUIT as the last line of the main menu (user 15.12.2026): the menu's lines ($2B760, "a  SELECT CHARACTER" ..
         * "a  CREDITS", the font's style letter first) copied with "a  QUIT" into unused cartridge space ($801000, $FF
         * there), the two places that print them pointed at the copy; the cursor's bottom limit (`cmpi.l #3,Choice`
         * at $1F4C8) is set to 4 in the main menu by vb_deliver; fire on QUIT is taken by key() (the quit box) */
        static const UBYTE mv[6] = { 0x23, 0xFC, 0x00, 0x02, 0xB7, 0x60 };
        static const UBYTE dn[16] = { 0x0C, 0xB9, 0, 0, 0, 3, 0, 4, 0xBF, 0x54, 0x66, 0, 0, 4, 0x4E, 0x75 };
        static const char cr[] = "a  CREDITS";
        int ok = !memcmp(r + 0x1F418, mv, 6) && !memcmp(r + 0x1FDB2, mv, 6) && !memcmp(r + 0x1F4C8, dn, 16)
                 && !memcmp(r + 0x2B793, cr, sizeof cr), i;
        for (i = 0; ok && i < 0x80; i++) if (g_rom[0x1000 + i] != 0xFF) ok = 0;
        if (ok) {
            ULONG n = 0x2B793 + sizeof cr - 0x2B760;      /* up to and with the 0 after CREDITS */
            memcpy(g_rom + 0x1000, r + 0x2B760, n);
            memcpy(g_rom + 0x1000 + n, "a  QUIT\0", 9);   /* and the empty line that ends the list */
            for (i = 0; i < 2; i++) { UBYTE *q = r + (i ? 0x1FDB4 : 0x1F41A); q[0] = 0x00; q[1] = 0x80; q[2] = 0x10; q[3] = 0x00; }
            g_menu_quit = 1;
        }
    }
    CacheClearU();
    us_game_jump((void (*)(void))0x8000UL, g_stack_top);
}

/* ---- ticker: 50 Hz, window, keyboard ---- */
static volatile int g_tick_quit, g_tick_done;
static ULONG g_gz_n, g_gz_ticks, g_gz_bytes, g_gz_err;
/* TIMELINE: every second what the time went to (VBlanks given / dropped, asleep, GPU programs by name, gunzip, pictures,
 * game frames) - to find what a slow screen does */
static int g_tl_on, g_livelog;
static ULONG g_tl[200][14], g_tl_n;
static void tl_snap(void)
{
    ULONG *t = g_tl[g_tl_n++];
    int q;
    t[0] = g_ticks; t[1] = g_vb_n; t[2] = g_vb_dropped; t[3] = g_idle_ticks; t[4] = g_gz_ticks; t[5] = g_render_ticks;
    t[6] = g_renders; t[7] = *(volatile ULONG *)(g_ram + 0x2F548); t[8] = g_gpu_c_ticks;
    for (q = 0; q < 5; q++) t[9 + q] = g_bp_ticks[q];
}
static void tl_log(void)
{
    ULONG i;
    int q;
    if (!g_tl_n) return;
    nlog("[timeline] s: VBlanks (dropped), asleep ms, gunzip ms, pictures (ms), game frames, maze ms, GPU programs ms:");
    for (q = 0; q < 5 && g_bp_name[q]; q++) nlog(" %s", g_bp_name[q]);
    nlog("\n");
    for (i = 1; i < g_tl_n; i++) {
        const ULONG *a = g_tl[i - 1], *b = g_tl[i];
        nlog("[timeline] %3lu: %3lu (%lu) asleep %4lu gz %4lu pic %3lu (%4lu) fr %3lu maze %4lu gpu", (unsigned long)(b[0] / 50),
             (unsigned long)(b[1] - a[1]), (unsigned long)(b[2] - a[2]), (unsigned long)((b[3] - a[3]) / 709), (unsigned long)((b[4] - a[4]) / 709),
             (unsigned long)(b[6] - a[6]), (unsigned long)((b[5] - a[5]) / 709), (unsigned long)(b[7] - a[7]), (unsigned long)((b[8] - a[8]) / 709));
        for (q = 0; q < 5 && g_bp_name[q]; q++) nlog(" %4lu", (unsigned long)((b[9 + q] - a[9 + q]) / 709));
        nlog("\n");
    }
}
static ULONG g_tk_next;                  /* E-Clock time of the next tick */
static struct Window *g_win;
static struct Screen *g_scr;
static LONG g_mode_w, g_mode_h; static ULONG g_mode_id;

/* The title menu really on the screen (user 16.12.2026: the quit box came up on a black screen in the game with
 * scrambled letters - the menu's cursor variables keep their old values in the game and the font's place in RAM
 * holds other data then).  The main menu's cursor consistent (line 0..4 at its y) and the menu font in RAM the same
 * as the first time the title menu was seen (before any game: g_font_sum). */
static ULONG g_font_sum;
static ULONG font_sum(void)
{
    ULONG fp = *(volatile ULONG *)(g_ram + 0x4BEB8), s = 0, i;
    const UWORD *f;
    if (!fp || fp > 0x200000UL - 6UL * 16 * 640) return 0;
    f = (const UWORD *)(g_ram + fp) + 4 * 16 * 320;          /* the rows of style 4 (the box's letters) */
    for (i = 0; i < 2 * 16 * 320; i++) s = s * 31 + f[i];
    return s | 1;
}
static int menu_cursor_ok(void)
{
    ULONG c = *(volatile ULONG *)(g_ram + MENU_CHOICE);
    return g_menu_quit && *(volatile ULONG *)(g_ram + MENU_CHOICE + 8) == 0 && c <= 4
           && *(volatile ULONG *)(g_ram + MENU_CHOICE + 4) == 0x62 + c * 0x19;
}
static int menu_font_ok(void) { return !g_font_sum || font_sum() == g_font_sum; }   /* title, intro, menus: the font is there */
static int in_title_menu(void)
{
    return menu_cursor_ok() && !(g_gpu_c_draws && g_vb_n - g_last_maze_vb < 25) && menu_font_ok();
}
static int menu_on_quit(void)
{
    return in_title_menu() && g_menu_quit && !(g_gpu_c_draws && g_vb_n - g_last_maze_vb < 25)
           && *(volatile ULONG *)(g_ram + MENU_CHOICE + 8) == 0 && *(volatile ULONG *)(g_ram + MENU_CHOICE) == 4
           /* and the cursor drawn on the QUIT line (Choice+4 = its y, $62 + 4 lines of $19): the game sets Choice to 4
            * itself too (the alien chosen, the menu's time-out for the demo) without moving the cursor */
           && *(volatile ULONG *)(g_ram + MENU_CHOICE + 4) == 0x62 + 4 * 0x19;
}
static volatile int g_bug;                /* bug report: 1 asked (F10 / Help), 2 WarpReport runs (bug_start) */
static ULONG g_bug_wait;
static volatile int g_confirm;              /* the "quit?" box is shown: 1 to draw, 2 drawn */
/* Controls (the launcher, 15.12.2026): a keyboard key and a joystick / CD32 pad button per role.  The game's own
 * keys (A doors, B attack, C second attack - the cartridge's key table at $20368) under the port's standard: Z attack,
 * X doors, C second attack.  Digits 0-9, * and # (also on the keypad), Return = Option, H and Esc stay fixed. */
enum { R_UP, R_DOWN, R_LEFT, R_RIGHT, R_FIRE, R_USE, R_FIRE2, R_NEXTW, R_STEPL, R_STEPR, R_PAUSE, R_MAP, R_MEDI, R_VISION,
       R_OPTION, R_N };
#define JK_NONE 0xFF
static const UBYTE role_jk[R_N] = { JK_UP, JK_DOWN, JK_LEFT, JK_RIGHT, JK_B, JK_A, JK_C, JK_NONE, JK_7, JK_9, JK_PAUSE,
                                    JK_8, JK_5, JK_6, JK_OPTION };
static UBYTE g_keys[R_N] = { 0x4C, 0x4D, 0x4F, 0x4E, 0x31, 0x32, 0x33, 0x40, 0x38, 0x39, 0x19, 0x37, 0x05, 0x06, 0x18 };
/* pad: 0 none, 1 joystick (button 1 attack, 2 doors), 2 CD32 pad; buttons of roles R_FIRE..R_PAUSE:
 * 0 red, 1 blue, 2 green, 3 yellow, 4 Play, 5 L (reverse), 6 R (forward) */
static int g_pad_dev;
static UBYTE g_padbtn[7] = { 0, 1, 2, 3, 5, 6, 4 };
static const ULONG padbit[7] = { JPF_BUTTON_RED, JPF_BUTTON_BLUE, JPF_BUTTON_GREEN, JPF_BUTTON_YELLOW, JPF_BUTTON_PLAY,
                                 JPF_BUTTON_REVERSE, JPF_BUTTON_FORWARD };
static UBYTE g_pulse[JK_N];               /* ticks a key stays pressed for a one-touch action */
static int g_weapon = 1;                  /* next weapon: the port presses 1..4 in turn (the pad has no digits) */
#define PULSE 6
static void next_weapon(void)
{
    g_weapon = g_weapon % 4 + 1;
    g_pulse[JK_0 + g_weapon] = PULSE;
}
static void key(UWORD code, int down)
{
    if (g_confirm) {                        /* only the answer: Return / Y quits, Esc / N goes back */
        if (down && (code == 0x44 || code == 0x43 || code == 0x15)) { g_quit = 1; nlog("[quit] yes at VBlank %lu\n", (unsigned long)g_vb_n); }
        else if (down && (code == 0x45 || code == 0x36)) { g_confirm = 0; nlog("[quit] no at VBlank %lu\n", (unsigned long)g_vb_n); }
        return;
    }
    static const struct { UWORD c; int k; } m[] = {
        { 0x44, JK_OPTION },
        { 0x0A, JK_0 }, { 0x01, JK_1 }, { 0x02, JK_2 }, { 0x03, JK_3 }, { 0x04, JK_4 }, { 0x05, JK_5 },
        { 0x06, JK_6 }, { 0x07, JK_7 }, { 0x08, JK_8 }, { 0x09, JK_9 }, { 0x0B, JK_STAR }, { 0x0C, JK_HASH },
        /* numeric keypad: 0-9, * and # (keypad / ) as well */
        { 0x0F, JK_0 }, { 0x1D, JK_1 }, { 0x1E, JK_2 }, { 0x1F, JK_3 }, { 0x2D, JK_4 }, { 0x2E, JK_5 },
        { 0x2F, JK_6 }, { 0x3D, JK_7 }, { 0x3E, JK_8 }, { 0x3F, JK_9 }, { 0x5D, JK_STAR }, { 0x5C, JK_HASH } };
    unsigned i;
    int r, hit = 0;
    if (down && (code == g_keys[R_FIRE] || code == g_keys[R_USE] || code == g_keys[R_FIRE2]) && menu_on_quit()) {
        g_confirm = 1; return; }   /* fire on QUIT */
    if (code == 0x45 && down) {
        static ULONG esc_reset_vb;
        if (g_gpu_c_draws && g_vb_n - g_last_maze_vb < 25) {   /* in play: back to the title */
            g_reset_hold = 20; esc_reset_vb = g_vb_n; nlog("[esc] reset to the title at VBlank %lu\n", (unsigned long)g_vb_n); return; }
        if (esc_reset_vb && g_vb_n - esc_reset_vb < 150) return;   /* a second Esc while the title comes back: no quit box */
        if (!menu_font_ok()) {              /* not the title / menus (loading, the game's text screens): back to the title */
            g_reset_hold = 20; esc_reset_vb = g_vb_n; nlog("[esc] not in the menu: reset to the title at VBlank %lu\n", (unsigned long)g_vb_n); return; }
        if (g_win) g_confirm = 1;          /* in the menus: ask, drawn over the picture (the game waits meanwhile) */
        else g_quit = 1;
        return;
    }
    if ((code == 0x59 || code == 0x5F) && down) { if (!g_bug) { g_bug = 1; g_bug_wait = 0; } return; }   /* F10 / Help: bug report */
    if (code == 0x25 && down) { jhw_hud_mini = !jhw_hud_mini; return; }   /* H: own HUD / original HUD */
    for (r = 0; r < R_N; r++)
        if (g_keys[r] == code) {
            hit = 1;
            if (r == R_NEXTW) { if (down) next_weapon(); }
            else jhw_keys[role_jk[r]] = (u8)down;
        }
    if (hit) return;
    for (i = 0; i < sizeof m / sizeof m[0]; i++) if (m[i].c == code) jhw_keys[m[i].k] = (u8)down;
}
/* the joystick / CD32 pad, read once a tick (ReadJoyPort is slow): its keys are set and cleared only when they change,
 * so the keyboard keeps working beside it.  The pause button: short = pause; held + a direction = map (up), medikit
 * (down), predator vision (left), Option (right), and the directions do not move meanwhile. */
static ULONG g_pad_prev, g_pad_reset, g_pad_reset_vb;
static UBYTE g_pad_on[JK_N];
static int g_pause_combo;
static void pad_tick(void)
{
    UBYTE want[JK_N];
    ULONG st, rise;
    int k, r, cd32 = g_pad_dev == 2, held;
    memset(want, 0, sizeof want);
    for (k = 0; k < JK_N; k++) if (g_pulse[k]) { g_pulse[k]--; want[k] = 1; }
    if (g_pad_dev && LowLevelBase) {
        ULONG raw, prev = g_pad_prev;
        st = ReadJoyPort(1);
        /* CD32: the port must stay a game controller; another program (the settings window closing, a game ending)
         * can put it back to the system meanwhile - then only the joystick bits come.  Set again, at most once a
         * second (user 17.12.2026: the CD32 pad sometimes not recognised at start) */
        if (cd32 && (st & JP_TYPE_MASK) != JP_TYPE_GAMECTLR && g_vb_n - g_pad_reset_vb >= 50) {
            g_pad_reset_vb = g_vb_n; g_pad_reset++;
            SetJoyPortAttrs(1, SJA_Type, SJA_TYPE_GAMECTLR, TAG_DONE);
        }
        if ((st & JP_TYPE_MASK) == JP_TYPE_NOTAVAIL) st = 0;
        st &= JPF_JOY_UP | JPF_JOY_DOWN | JPF_JOY_LEFT | JPF_JOY_RIGHT |
              (cd32 ? JPF_BUTTON_RED | JPF_BUTTON_BLUE | JPF_BUTTON_GREEN | JPF_BUTTON_YELLOW | JPF_BUTTON_PLAY |
                      JPF_BUTTON_REVERSE | JPF_BUTTON_FORWARD
                    : JPF_BUTTON_RED | JPF_BUTTON_BLUE);   /* joystick: button 1 attack, button 2 doors */
        raw = st; g_pad_prev = raw;
        rise = st & ~prev;
        if (g_confirm) {                    /* the quit box: attack = yes, doors / pause = no */
            if (rise & padbit[g_padbtn[0]]) g_quit = 1;
            else if (rise & (padbit[g_padbtn[1]] | (cd32 ? padbit[g_padbtn[6]] : 0))) g_confirm = 0;
            st = rise = prev = 0; g_pause_combo = 1;
        } else if ((rise & (padbit[g_padbtn[0]] | padbit[g_padbtn[1]] | (cd32 ? padbit[g_padbtn[2]] : 0))) && menu_on_quit()) {
            g_confirm = 1; st = rise = prev = 0; g_pause_combo = 1;
        }
        held = cd32 && (st & padbit[g_padbtn[6]]);
        if (held) {
            if (rise & padbit[g_padbtn[6]]) g_pause_combo = 0;
            if (rise & JPF_JOY_UP)    { g_pulse[JK_8] = PULSE; g_pause_combo = 1; }
            if (rise & JPF_JOY_DOWN)  { g_pulse[JK_5] = PULSE; g_pause_combo = 1; }
            if (rise & JPF_JOY_LEFT)  { g_pulse[JK_6] = PULSE; g_pause_combo = 1; }
            if (rise & JPF_JOY_RIGHT) { g_pulse[JK_OPTION] = PULSE; g_pause_combo = 1; }
        } else {
            if (cd32 && (prev & ~st & padbit[g_padbtn[6]]) && !g_pause_combo) g_pulse[JK_PAUSE] = PULSE;
            if (st & JPF_JOY_UP) want[JK_UP] = 1;
            if (st & JPF_JOY_DOWN) want[JK_DOWN] = 1;
            if (st & JPF_JOY_LEFT) want[JK_LEFT] = 1;
            if (st & JPF_JOY_RIGHT) want[JK_RIGHT] = 1;
        }
        for (r = R_FIRE; r <= R_STEPR; r++) {
            ULONG bit = cd32 ? padbit[g_padbtn[r - R_FIRE]] : r == R_FIRE ? JPF_BUTTON_RED : r == R_USE ? JPF_BUTTON_BLUE : 0;
            if (!bit || bit == (cd32 ? padbit[g_padbtn[6]] : 0)) continue;   /* the pause button is only the pause */
            if (r == R_NEXTW) { if (rise & bit) next_weapon(); }
            else if (st & bit) want[role_jk[r]] = 1;
        }
    }
    for (k = 0; k < JK_N; k++)
        if (want[k] != g_pad_on[k]) { g_pad_on[k] = want[k]; jhw_keys[k] = want[k]; }
}

/* the "quit?" box over the game picture: dark panel, green frame and text in the system font (Topaz) */
static void draw_text(UWORD *buf, int bw, int bh, int x, int y, const char *t, int sc, UWORD col)
{
    struct TextFont *f = GfxBase->DefaultFont;
    const UBYTE *data = (const UBYTE *)f->tf_CharData;
    const ULONG *loc = (const ULONG *)f->tf_CharLoc;
    for (; *t; t++) {
        int c = (UBYTE)*t, r, i, off, w;
        if (c < f->tf_LoChar || c > f->tf_HiChar) c = f->tf_HiChar + 1;
        off = (int)(loc[c - f->tf_LoChar] >> 16); w = (int)(loc[c - f->tf_LoChar] & 0xFFFF);
        for (r = 0; r < f->tf_YSize; r++)
            for (i = 0; i < w; i++)
                if (data[r * f->tf_Modulo + ((off + i) >> 3)] & (0x80 >> ((off + i) & 7))) {
                    int dy, dx;
                    for (dy = 0; dy < sc; dy++) for (dx = 0; dx < sc; dx++) {
                        int px = x + i * sc + dx, py = y + r * sc + dy;
                        if (px >= 0 && px < bw && py >= 0 && py < bh) buf[py * bw + px] = col;
                    }
                }
        x += (f->tf_XSize) * sc;
    }
}
/* the menus' own font (AVP_Font $4BEB8: a 16-bit picture 320 wide, glyphs 11 x 16, 32 a row, character - $21;
 * style rows 0 marine, 2 predator, 4 alien = the silver one of the menus; '?' sits where '+' would be, not in silver) */
static int game_text(UWORD *buf, int bw, int bh, int x, int y, const char *t, int style)
{
    ULONG fp = *(volatile ULONG *)(g_ram + 0x4BEB8);
    if (!fp || fp > 0x200000UL - 6UL * 16 * 640) return 0;
    for (; *t; t++, x += 11) {
        int c = *t == ' ' ? 0x5C : *t == '?' ? '+' : *t, n = c - 0x21, gx, gy;
        const UWORD *g;
        if (n < 0 || n >= 64) continue;
        g = (const UWORD *)(g_ram + fp) + ((n >> 5) + style) * 16 * 320 + (n & 31) * 11;
        for (gy = 0; gy < 16; gy++)
            for (gx = 0; gx < 11; gx++) {
                UWORD v = g[gy * 320 + gx];
                int px = x + gx, py = y + gy;
                if (v && px >= 0 && px < bw && py >= 0 && py < bh)
                    buf[py * bw + px] = (UWORD)((v & 0xF800) | ((v & 0x3F) << 5) | ((v >> 6) & 0x1F));   /* RGB16 -> RGB565 */
            }
    }
    return 1;
}
static void draw_confirm(struct RastPort *rp, int dx, int dy, int shown)
{
    enum { BW = 280, BH = 64 };
    static UWORD buf[BW * BH];
    struct RenderInfo r;
    const UWORD fr = 0xC618;
    int i, x, y, bx = (g_out_w - BW) / 2, by = (g_out_h - BH) / 2;
    for (i = 0; i < BW * BH; i++) buf[i] = 0x0841;
    if (shown >= 0)                         /* the picture under it, darkened */
        for (y = 0; y < BH; y++) {
            const UWORD *src = g_vbm_ok ? (const UWORD *)((const UBYTE *)g_vaddr[shown] + (by + y) * g_vbpr) : g_fb[shown] + (by + y) * g_out_w;
            for (x = 0; x < BW; x++) buf[y * BW + x] = (UWORD)((src[bx + x] >> 3) & 0x18E3);
        }
    for (x = 0; x < BW; x++) buf[x] = buf[(BH - 1) * BW + x] = fr;
    for (y = 0; y < BH; y++) buf[y * BW] = buf[y * BW + BW - 1] = fr;
    if (!g_font_sum || font_sum() != g_font_sum || !game_text(buf, BW, BH, (BW - 17 * 11) / 2, 12, "QUIT TO WORKBENCH", 4)   /* the silver style has no '?' */
        || !game_text(buf, BW, BH, (BW - 22 * 11) / 2, 36, "RETURN = YES  ESC = NO", 4)) {
        draw_text(buf, BW, BH, (BW - 18 * 16) / 2, 12, "QUIT TO WORKBENCH?", 2, 0x87F0);   /* no font in RAM: Topaz */
        draw_text(buf, BW, BH, (BW - 26 * 8) / 2, 46, "RETURN = YES     ESC = NO", 1, 0x4D29);
    }
    r.Memory = buf; r.BytesPerRow = BW * 2; r.pad = 0; r.RGBFormat = RGBFB_R5G6B5;
    p96WritePixelArray(&r, 0, 0, rp, dx + bx, dy + by, BW, BH);
}

/* ---- F10 / Help: bug report (as the Mega Drive ports, AmigaGAMES/MegaDrive_REPORT.md; user 16.12.2026) ----
 * The ticker stops the game's VBlanks (it waits at its next `stop`, at most a second), mutes the game's sound, writes
 * PROGDIR:user/bugNNN/ (bugNNN.txt: version, Amiga, settings, game state; bugNNN-screen.bmp: the picture shown;
 * bugNNN.op: Jaguar RAM 2 MB + TOM 1 KB + CLUT 512 B - the state op_test / opbench load - and the DSP RAM 8 KB after
 * them), puts the Workbench in front and runs PROGDIR:WarpReport in a process of its own (the default MMU context)
 * with the files.  When WarpReport ends: the game's screen in front, its window active, the game goes on.  Without
 * WarpReport the files stay in user/bugNNN (the log says so). */
extern volatile int snd_paused;
static char g_gamedir[256];               /* the game's drawer with '/' or ':' at the end (child processes: no PROGDIR:) */
static char g_argline[400];               /* the options of this run (for bugNNN.txt) */
static ULONG g_bug_n;
static char g_bug_file[3][300];
static volatile int g_wr_done;
static volatile LONG g_wr_rc = -1;
static char g_wr_cmd[1400];
static int bug_write(const char *path, const void *d, ULONG len)
{
    BPTR f = Open((STRPTR)path, MODE_NEWFILE);
    LONG w;
    if (!f) return 0;
    w = Write(f, (APTR)d, (LONG)len);
    Close(f);
    return w == (LONG)len;
}
static void bug_mkdir(const char *path)
{
    BPTR l = Lock((STRPTR)path, ACCESS_READ);
    if (!l) l = CreateDir((STRPTR)path);
    if (l) UnLock(l);
}
static void put_le32(UBYTE *p, ULONG v) { p[0] = (UBYTE)v; p[1] = (UBYTE)(v >> 8); p[2] = (UBYTE)(v >> 16); p[3] = (UBYTE)(v >> 24); }
/* the picture shown (RGB565, in VRAM or in Fast RAM) as a 24-bit BMP */
static int bug_save_bmp(const char *path)
{
    static UBYTE hdr[54], line[400 * 3 + 4];
    int k = g_fb_shown, w = g_out_w, h = g_out_h, y, x, ok, lb = (w * 3 + 3) & ~3;
    const UWORD *base;
    LONG pitch;
    BPTR f;
    if (k < 0) return 0;
    if (g_vbm_ok) { base = g_vaddr[k]; pitch = g_vbpr / 2; } else { base = g_fb[k]; pitch = w; }
    if (!base || w > 400) return 0;
    memset(hdr, 0, sizeof hdr);
    hdr[0] = 'B'; hdr[1] = 'M';
    put_le32(hdr + 2, 54 + (ULONG)lb * h); put_le32(hdr + 10, 54);
    put_le32(hdr + 14, 40); put_le32(hdr + 18, (ULONG)w); put_le32(hdr + 22, (ULONG)h);
    hdr[26] = 1; hdr[28] = 24; put_le32(hdr + 34, (ULONG)lb * h);
    if (!(f = Open((STRPTR)path, MODE_NEWFILE))) return 0;
    ok = Write(f, hdr, 54) == 54;
    memset(line, 0, sizeof line);
    for (y = h - 1; y >= 0 && ok; y--) {
        const UWORD *s = base + (ULONG)y * pitch;
        for (x = 0; x < w; x++) {
            UWORD c = s[x];
            UBYTE r = (UBYTE)((c >> 11) << 3), g = (UBYTE)(((c >> 5) & 63) << 2), b = (UBYTE)((c & 31) << 3);
            line[3 * x] = b | (b >> 5); line[3 * x + 1] = g | (g >> 6); line[3 * x + 2] = r | (r >> 5);
        }
        ok = Write(f, line, lb) == lb;
    }
    Close(f);
    return ok;
}
static int bug_save_state(const char *path)
{
    BPTR f = Open((STRPTR)path, MODE_NEWFILE);
    int ok;
    if (!f) return 0;
    ok = Write(f, g_ram, 0x200000) == 0x200000 && Write(f, jhw_tom, 0x400) == 0x400 && Write(f, jhw_clut, 0x200) == 0x200
         && Write(f, jhw_dsp_ram, 0x2000) == 0x2000;
    Close(f);
    return ok;
}
static void bug_machine(char *b, int n)
{
    UWORD af = SysBase->AttnFlags;
    const char *cpu = (af & AFF_68060) ? "68060" : (af & AFF_68040) ? "68040" : (af & AFF_68030) ? "68030" : "68020";
    struct Library *ExpansionBase = OpenLibrary((STRPTR)"expansion.library", 37);
    int warp = 0;
    if (ExpansionBase) { warp = FindConfigDev(NULL, 0x1400, 101) != NULL; CloseLibrary(ExpansionBase); }
    snprintf(b, n, "%s%s, Kickstart %d.%d, Fast %lu MB, Chip %lu KB, %s, %s program, sound %s, controls %s",
             cpu, warp ? " Warp" : "", (int)SysBase->LibNode.lib_Version, (int)SysBase->SoftVer,
             (unsigned long)(AvailMem(MEMF_FAST | MEMF_TOTAL) >> 20), (unsigned long)(AvailMem(MEMF_CHIP | MEMF_TOTAL) >> 10),
             g_scr ? "full screen" : "window", AVP_CPU_STR,
             snd_mode == 2 ? "AHI" : snd_mode == 1 ? "Paula" : "off", g_pad_dev == 2 ? "CD32 pad" : g_pad_dev == 1 ? "joystick" : "keyboard");
}
static void bug_save_txt(void)
{
    static char t[1400];
    char mach[200];
    int n, play = g_gpu_c_draws && g_vb_n - g_last_maze_vb < 25;
    bug_machine(mach, sizeof mach);
    n = snprintf(t, sizeof t,
        "Alien vs Predator (Jaguar) for Amiga %s - bug report bug%03lu\n"
        "Machine: %s\n"
        "Options:%s\n"
        "Game: %s, level %u, player type %u, VBlanks %lu, game frames %lu, ticks %lu\n"
        "Files: bug%03lu-screen.bmp (the picture shown), bug%03lu.op (Jaguar RAM 2 MB, TOM 1 KB, CLUT 512 B, DSP RAM 8 KB)\n",
        AVP_VERSION, (unsigned long)g_bug_n, mach, g_argline[0] ? g_argline : " (none)",
        play ? "in play" : g_gpu_c_draws ? "out of play (menus, loading, text screens)" : "intro / menus before the first game",
        (unsigned)(g_ram[0x2F5AA] << 8 | g_ram[0x2F5AB]), (unsigned)(g_ram[0x2F1DA] << 8 | g_ram[0x2F1DB]),
        (unsigned long)g_vb_n, (unsigned long)*(volatile ULONG *)(g_ram + 0x2F548), (unsigned long)g_ticks,
        (unsigned long)g_bug_n, (unsigned long)g_bug_n);
    bug_write(g_bug_file[0], t, n > 0 ? (ULONG)n : 0);
}
static void wr_proc(void)
{
    BPTR in, out;
    WBenchToFront();
    in = Open((STRPTR)"NIL:", MODE_OLDFILE); out = Open((STRPTR)"NIL:", MODE_NEWFILE);
    g_wr_rc = SystemTags((STRPTR)g_wr_cmd, SYS_Input, (ULONG)in, SYS_Output, (ULONG)out, SYS_Asynch, FALSE,
                         NP_StackSize, 65536, NP_Priority, 0, TAG_DONE);
    if (in) Close(in);
    if (out) Close(out);
    g_wr_done = 1;
}
static void bug_resume(void)
{
    snd_paused = 0;
    g_bug = 0;
}
/* the ticker, the game waiting: the files, then WarpReport */
static void bug_start(void)
{
    char p[300], prog[300];
    int ok;
    BPTR l;
    snd_paused = 1;
    snprintf(p, sizeof p, "%suser", g_gamedir);
    bug_mkdir(p);
    for (g_bug_n = 1; g_bug_n < 1000; g_bug_n++) {             /* the first free drawer bugNNN */
        snprintf(p, sizeof p, "%suser/bug%03lu", g_gamedir, (unsigned long)g_bug_n);
        if (!(l = Lock((STRPTR)p, ACCESS_READ))) break;
        UnLock(l);
    }
    bug_mkdir(p);
    snprintf(g_bug_file[0], sizeof g_bug_file[0], "%s/bug%03lu.txt", p, (unsigned long)g_bug_n);
    snprintf(g_bug_file[1], sizeof g_bug_file[1], "%s/bug%03lu-screen.bmp", p, (unsigned long)g_bug_n);
    snprintf(g_bug_file[2], sizeof g_bug_file[2], "%s/bug%03lu.op", p, (unsigned long)g_bug_n);
    ok = bug_save_bmp(g_bug_file[1]);
    ok &= bug_save_state(g_bug_file[2]);
    bug_save_txt();
    nlog("[bug] F10 at VBlank %lu (game %s): %s, %s\n", (unsigned long)g_vb_n, g_in_wait ? "waiting" : "busy", p, ok ? "saved" : "NOT ALL SAVED");
    snprintf(prog, sizeof prog, "%sWarpReport", g_gamedir);
    if (!(l = Lock((STRPTR)prog, ACCESS_READ))) { nlog("[bug] no %s: the files stay in %s\n", prog, p); bug_resume(); return; }
    UnLock(l);
    if (snprintf(g_wr_cmd, sizeof g_wr_cmd, "\"%s\" GAME=\"Alien vs Predator\" VERSION=AvPJaguar-%s FILE \"%s\" \"%s\" \"%s\"",
                 prog, AVP_VERSION, g_bug_file[0], g_bug_file[1], g_bug_file[2]) >= (int)sizeof g_wr_cmd) { bug_resume(); return; }
    g_wr_done = 0; g_wr_rc = -1;
    if (!CreateNewProcTags(NP_Entry, (ULONG)wr_proc, NP_Name, (ULONG)"avp-report", NP_StackSize, 16384, NP_Priority, 0, TAG_DONE)) {
        nlog("[bug] could not start WarpReport\n"); bug_resume(); return; }
    nlog("[bug] %s\n", g_wr_cmd);
    g_bug = 2;
}
/* the ticker: WarpReport ended -> the game's screen in front, its window active, the game goes on */
static void bug_poll(void)
{
    if (g_bug != 2 || !g_wr_done) return;
    nlog("[bug] WarpReport ended, code %ld (0 sent, 5 not sent, 10 error)\n", (long)g_wr_rc);
    if (g_scr) ScreenToFront(g_scr);
    else if (g_win) WindowToFront(g_win);
    if (g_win) ActivateWindow(g_win);
    bug_resume();
}

static void tick_entry(void)
{
    struct MsgPort *tp = CreateMsgPort();
    struct timerequest *tr = tp ? (struct timerequest *)CreateIORequest(tp, sizeof *tr) : NULL;
    struct RenderInfo ri;
    char title[96];
    UWORD *nopointer = NULL;
    ULONG last_r = 0, last_v = 0, last_sw = 0, last_dr = 0, last_gt = 0;
    int shown = -1;
    int dx = 0, dy = 0;
    if (!tr || OpenDevice((STRPTR)"timer.device", UNIT_MICROHZ, (struct IORequest *)tr, 0)) { g_tick_done = 1; return; }
    if (g_full) {                          /* RTG mode nearest to 320x228, 16 bit; the game area centred */
        ULONG id = p96BestModeIDTags(P96BIDTAG_NominalWidth, 320, P96BIDTAG_NominalHeight, 228, P96BIDTAG_Depth, 16,
                                     P96BIDTAG_FormatsAllowed, RGBFF_HICOLOR, TAG_DONE);
        if (id != INVALID_ID) {
            LONG w = (LONG)p96GetModeIDAttr(id, P96IDA_WIDTH), h = (LONG)p96GetModeIDAttr(id, P96IDA_HEIGHT);
            g_scr = p96OpenScreenTags(P96SA_DisplayID, id, P96SA_Width, w, P96SA_Height, h, P96SA_Depth, 16,
                                      P96SA_Title, (ULONG)"AvP Jaguar", P96SA_ShowTitle, FALSE, P96SA_Quiet, TRUE,
                                      P96SA_Exclusive, TRUE, TAG_DONE);
            if (g_scr) {
                g_mode_w = w; g_mode_h = h; g_mode_id = id;
                dx = w > g_out_w ? (w - g_out_w) / 2 : 0; dy = h > g_out_h ? (h - g_out_h) / 2 : 0;
                g_win = OpenWindowTags(NULL, WA_CustomScreen, (ULONG)g_scr, WA_Left, 0, WA_Top, 0, WA_Width, w, WA_Height, h,
                                       WA_ScreenTitle, (ULONG)"AvP Jaguar", WA_IDCMP, IDCMP_RAWKEY, WA_Backdrop, TRUE,
                                       WA_Borderless, TRUE, WA_Activate, TRUE, WA_RMBTrap, TRUE, TAG_DONE);
                ShowTitle(g_scr, FALSE);       /* the screen bar would cover the top lines of the game */
                if (g_win) p96RectFill(g_win->RPort, 0, 0, (UWORD)(w - 1), (UWORD)(h - 1), 0x000000);   /* black around the game area (user 15.12) */
                if (g_win && g_vram && p96GetBitMapAttr(g_scr->RastPort.BitMap, P96BMA_RGBFORMAT) == RGBFB_R5G6B5) {
                    int i;
                    for (i = 0; i < 2; i++)
                        g_vbmp[i] = p96AllocBitMap(g_out_w, g_out_h, 16, BMF_USERPRIVATE, g_scr->RastPort.BitMap, RGBFB_R5G6B5);
                    if (g_vbmp[0] && g_vbmp[1]) {
                        int good = 0;
                        for (i = 0; i < 2; i++) {
                            struct RenderInfo r2;
                            LONG lk = p96LockBitMap(g_vbmp[i], (UBYTE *)&r2, sizeof r2);
                            if (lk && r2.Memory && !((ULONG)r2.Memory & 15) && !(r2.BytesPerRow & 15) && r2.RGBFormat == RGBFB_R5G6B5
                                && (!i || r2.BytesPerRow == g_vbpr)) { g_vaddr[i] = (UWORD *)r2.Memory; g_vbpr = r2.BytesPerRow; good++; }
                            if (lk) p96UnlockBitMap(g_vbmp[i], lk);
                        }
                        if (good == 2) g_vbm_ok = 1; else g_vram_fail++;
                    }
                    if (!g_vbm_ok)
                        for (i = 0; i < 2; i++) if (g_vbmp[i]) { p96FreeBitMap(g_vbmp[i]); g_vbmp[i] = NULL; }
                }
            }
        }
    }
    if (!g_win) {
        if (g_scr) { p96CloseScreen(g_scr); g_scr = NULL; }
        g_win = OpenWindowTags(NULL, WA_InnerWidth, g_out_w, WA_InnerHeight, g_out_h, WA_Title, (ULONG)"AvP Jaguar",
                               WA_IDCMP, IDCMP_RAWKEY | IDCMP_CLOSEWINDOW, WA_DragBar, TRUE, WA_DepthGadget, TRUE,
                               WA_CloseGadget, TRUE, WA_Activate, TRUE, WA_RMBTrap, TRUE, TAG_DONE);
        if (g_win) { dx = g_win->BorderLeft; dy = g_win->BorderTop; }
    }
    ri.BytesPerRow = g_out_w * 2; ri.pad = 0; ri.RGBFormat = RGBFB_R5G6B5;
    /* no mouse pointer over the game (user 15.12.2026): an empty sprite (Chip RAM) */
    if (g_win && (nopointer = AllocMem(16, MEMF_CHIP | MEMF_CLEAR))) SetPointer(g_win, nopointer, 1, 16, 0, 0);
    while (!g_tick_quit) {
        struct IntuiMessage *im;
        {   /* a fixed rhythm (15.12.2026): every tick has its own E-Clock time (709379 Hz), the wait is what is left
             * until it; before, 20 ms after the end of the last tick: ~21 ms a tick, the game 5% slow (12.0 fps
             * instead of 12.5).  More than 5 ticks behind: start again from now. */
            ULONG per = (ULONG)g_vb_us * 709u / 1000u + (ULONG)g_vb_us * 379u / 1000000u, now = pclk();
            LONG left;
            if (!g_tk_next || (LONG)(now - g_tk_next) > (LONG)(5 * per)) g_tk_next = now;
            g_tk_next += per;
            left = (LONG)(g_tk_next - now);
            if (left > 0) {
                tr->tr_node.io_Command = TR_ADDREQUEST;
                tr->tr_time.tv_secs = 0; tr->tr_time.tv_micro = (ULONG)left * 1410u / 1000u;   /* E-Clock ticks -> us */
                DoIO((struct IORequest *)tr);
            }
        }
        {   ULONG t = pclk(), d = (t - g_tk_last) / 709;   /* how long the 20 ms tick really took */
            if (g_ticks) g_tk_hist[d < 25 ? 0 : d < 40 ? 1 : d < 80 ? 2 : d < 200 ? 3 : 4]++;
            if (g_ticks && d >= 40 && g_tk_long_n < 24) { g_tk_long[g_tk_long_n][0] = g_ticks; g_tk_long[g_tk_long_n++][1] = d; }
            if (g_ticks && d > g_tk_max) { g_tk_max = d; g_tk_max_at = g_ticks; }
            g_tk_last = t; }
        g_ticks++;
        if (g_ticks - g_vb_done >= 2) {
            g_phase_hist[g_phase & 7]++;
            if (!g_phase) { int q; ULONG pc = g_fast_last_pc | (g_in_wait ? 0x80000000UL : 0) | (g_in_exc ? 0x40000000UL : 0);
                for (q = 0; q < 8 && g_held_pc_n[q] && g_held_pc[q] != pc; q++) ;
                if (q < 8) { g_held_pc[q] = pc; g_held_pc_n[q]++; } }
        }
        if (g_secs && g_ticks >= (ULONG)g_secs * (g_vb_us == 20000 ? 50 : 60)) g_quit = 1;
        pad_tick();
        if (!g_font_sum && !g_gpu_c_draws && g_ticks % 25 == 0 && menu_cursor_ok()) {   /* the title menu before any game */
            ULONG fs = font_sum();
            if (fs) { g_font_sum = fs; nlog("[menu] title menu font %08lX at VBlank %lu\n", (unsigned long)fs, (unsigned long)g_vb_n); }
        }
        if (g_livelog && g_ticks % 50 == 0) nlog_flush();   /* LIVELOG: the log on the disk every second (a hang keeps it) */
        if (g_tl_on && g_ticks % 50 == 0 && g_tl_n < 200) tl_snap();
        if (g_tl_on && g_ticks % 10 == 0 && (g_lev_wait_draw || g_tl_on > 1)) {   /* TIMELINE: while a level loads, where the game is (last I/O) */
            static ULONG lr, lw, lf;
            static ULONG lgo, lic, lgc, lbl, lrn, lgz; extern u32 gpu_blit_time;
            { static ULONG t0; if (!t0) t0 = pclk(); nlog("[load] %5lu ms ", (unsigned long)((pclk() - t0) / 709)); }
            nlog("[load] tick %lu vb %lu: last I/O pc %06lX, io %lu r %lu w, sleeps at vb %lu | GPU starts %lu, interp %lu instr, GPU C %lu ms, blobs %lu ms, blits %lu ms, pictures %lu ms, gunzip %lu ms\n",
                 (unsigned long)g_ticks, (unsigned long)g_vb_n, (unsigned long)g_fast_last_pc, (unsigned long)(g_io_r - lr), (unsigned long)(g_io_w - lw), (unsigned long)g_last_sleep_vb,
                 (unsigned long)(g_gpu_go - lgo), (unsigned long)(gpu_int_icount - lic), (unsigned long)((g_gpu_c_ticks - lgc) / 709),
                 (unsigned long)((g_blob_ticks + g_blob_cont_ticks - lbl) / 709), (unsigned long)0, (unsigned long)((g_render_ticks - lrn) / 709), (unsigned long)((g_gz_ticks - lgz) / 709));
            lr = g_io_r; lw = g_io_w; lf = g_fast_handled; lgo = g_gpu_go; lic = gpu_int_icount; lgc = g_gpu_c_ticks; lbl = g_blob_ticks + g_blob_cont_ticks; lrn = g_render_ticks; lgz = g_gz_ticks;
        }
        if (g_bug == 1 && (g_in_wait || ++g_bug_wait >= 50)) bug_start();   /* the game at its `stop` (or a second gone) */
        bug_poll();
        if (!(g_ticks & 7)) jc_write_new(0);   /* a new unpacked picture to the file (they come while a level loads) */
        if (g_game && ((!g_confirm && !g_bug) || g_quit)) Signal(g_game, g_quit ? (g_vbm | SIGBREAKF_CTRL_C) : g_vbm);   /* the box, the report: the game waits */
        if (!g_win) continue;
        while ((im = (struct IntuiMessage *)GetMsg(g_win->UserPort))) {
            /* without the keyboard's auto-repeat: a held Esc repeated after the reset to the title opened the quit box (user 16.12.2026) */
            if (im->Class == IDCMP_RAWKEY && !(im->Qualifier & IEQUALIFIER_REPEAT)) key((UWORD)(im->Code & 0x7F), !(im->Code & 0x80));
            else if (im->Class == IDCMP_CLOSEWINDOW) g_quit = 1;
            ReplyMsg((struct Message *)im);
        }
        if (g_confirm == 1) { draw_confirm(g_win->RPort, dx, dy, shown >= 0 ? shown : g_fb_shown); g_confirm = 2; }
        if (!g_confirm && shown == -2) shown = -1;   /* the box gone: the picture again */
        if (g_confirm == 2) shown = -2;
        if (g_fb_shown >= 0 && g_fb_shown != shown && !g_confirm) {
            shown = g_fb_shown;
            if (g_vbm_ok) BltBitMapRastPort(g_vbmp[shown], 0, 0, g_win->RPort, dx, dy, g_out_w, g_out_h, 0xC0);
            else {
                ri.Memory = g_fb[shown];
                p96WritePixelArray(&ri, 0, 0, g_win->RPort, dx, dy, g_out_w, g_out_h);
            }
        }
        if (g_ticks % (g_vb_us == 20000 ? 50 : 60) == 0) {   /* once a second */
            ULONG sw = *(volatile ULONG *)(g_ram + 0x2F548), dr = g_gpu_c_draws, gt = g_gpu_c_ticks;
            sprintf(title, "AvP game %lu fps vb %lu draws %lu gpu %lu ms/s go %lu", (unsigned long)(sw - last_sw),
                    (unsigned long)(g_vb_n - last_v), (unsigned long)(dr - last_dr),
                    (unsigned long)((gt - last_gt) / 709), (unsigned long)g_gpu_go);
            last_r = g_renders; last_v = g_vb_n; last_sw = sw; last_dr = dr; last_gt = gt;
            if (g_scr) SetWindowTitles(g_win, (UBYTE *)~0, (UBYTE *)title);   /* full screen: no window title bar */
            else SetWindowTitles(g_win, (UBYTE *)title, (UBYTE *)~0);
        }
    }
    while (g_bug == 2 && !g_wr_done) Delay(10);   /* the report process runs code of this program */
    if (g_win) { struct Window *w = g_win; g_win = NULL; if (nopointer) ClearPointer(w); CloseWindow(w); }
    if (nopointer) { FreeMem(nopointer, 16); nopointer = NULL; }
    if (g_vbm_ok) { g_vbm_ok = 0; p96FreeBitMap(g_vbmp[0]); p96FreeBitMap(g_vbmp[1]); g_vbmp[0] = g_vbmp[1] = NULL; }
    if (g_scr) { p96CloseScreen(g_scr); g_scr = NULL; }
    CloseDevice((struct IORequest *)tr);
    DeleteIORequest((struct IORequest *)tr);
    DeleteMsgPort(tp);
    Forbid();
    g_tick_done = 1;
}

/* ---- loading ---- */
static UBYTE *alloc_aligned(ULONG size, UBYTE **raw)
{
    *raw = AllocMem(size + 4096, MEMF_FAST | MEMF_CLEAR);
    if (!*raw) return NULL;
    return (UBYTE *)(((ULONG)*raw + 4095) & ~4095UL);
}

static int load_file(const char *name, UBYTE *dst, ULONG size)
{
    BPTR f = Open((STRPTR)name, MODE_OLDFILE);
    LONG n;
    if (!f) return -1;
    n = Read(f, dst, (LONG)size);
    Close(f);
    return (int)n;
}

/* cart gunzip ($803112) -> native inflate (avp_inflate.c; same output, pointers and result as the cart's
 * 68k + GPU code in all 35 calls up to the game, jagpc JAGPC_GZ=check) */
#include "../../src/avp_inflate.h"
extern void avp_gunzip_asm(void);
static int g_gz_native = 1;
long avp_gunzip_c(void)
{
    struct EClockVal e0, e1;
    int r;
    e0.ev_lo = pclk();
    g_phase = 6;
    r = avp_gunzip(g_ram, g_rom, ROM_SIZE);
    g_phase = 0;
    CacheClearU();                         /* the output may be code */
    e1.ev_lo = pclk();
    g_gz_n++; g_gz_ticks += e1.ev_lo - e0.ev_lo;
    g_gz_bytes += *(ULONG *)(g_ram + 0x7FFC);
    if (r) g_gz_err++;
    return r;
}

static int patch_rom(UBYTE *rom)
{
    static const UBYTE lea[4] = { 0x4F, 0xF8, 0x75, 0x48 }, jmp[6] = { 0x4E, 0xF9, 0x00, 0x00, 0x80, 0x00 };
    ULONG a, t = (ULONG)avp_ram_patch;
    int n = 0;
    if (memcmp(rom + 0x2054, lea, 4) || memcmp(rom + 0x20A6, jmp, 6)) { nlog("[rom] boot code differs, no patches\n"); return 1; }
    rom[0x2054] = 0x4E; rom[0x2055] = 0x71; rom[0x2056] = 0x4E; rom[0x2057] = 0x71;   /* lea STACK,a7: keep ours */
    rom[0x20A8] = (UBYTE)(t >> 24); rom[0x20A9] = (UBYTE)(t >> 16); rom[0x20AA] = (UBYTE)(t >> 8); rom[0x20AB] = (UBYTE)t;
    /* file table -> tail at $C00000; with its end ($15D34 = $BFD308, the end of the last file, the predator's level data)
     * and the pointer at $15C14 ($BFD30C): without them that file's length was garbage and the predator's first maze
     * frame jumped into nothing (16.12.2026) */
    for (a = 0x15C14; a <= 0x15D34; a += 4) {
        ULONG v = (ULONG)rom[a] << 24 | (ULONG)rom[a + 1] << 16 | (ULONG)rom[a + 2] << 8 | rom[a + 3];
        if (v >= 0xBFD000UL && v < 0xBFE000UL) {
            v += 0xC00000UL - 0xBFD000UL;
            rom[a] = (UBYTE)(v >> 24); rom[a + 1] = (UBYTE)(v >> 16); rom[a + 2] = (UBYTE)(v >> 8); rom[a + 3] = (UBYTE)v;
            n++;
        }
    }
    if (g_gz_native) {
        static const UBYTE gz[6] = { 0x4E, 0x56, 0xFF, 0xFC, 0x2F, 0x0A };   /* link a6,#-4; move.l a2,-(a7) */
        if (!memcmp(rom + 0x3112, gz, 6)) {
            ULONG g = (ULONG)avp_gunzip_asm;
            rom[0x3112] = 0x4E; rom[0x3113] = 0xF9;
            rom[0x3114] = (UBYTE)(g >> 24); rom[0x3115] = (UBYTE)(g >> 16); rom[0x3116] = (UBYTE)(g >> 8); rom[0x3117] = (UBYTE)g;
            nlog("[rom] gunzip $803112 -> native inflate %p\n", (void *)g);
        } else nlog("[rom] gunzip code differs, GPU inflate stays\n");
    }
    nlog("[rom] patched: stack, jmp $8000 -> %p, %d pointers to the tail\n", (void *)t, n);
    return 0;
}

static const char *reason(int r)
{
    switch (r) {
    case 1: return "library hook exit (fetch from INVALID / bad address / watchdog)";
    case 7: return "quit (Esc, window, Ctrl-C, SECS)";
    case 13: return "STOP without the wait stub";
    case 15: return "unknown privileged instruction";
    case 16: return "other CPU exception";
    default: return "?";
    }
}

int main(int argc, char **argv)
{
    const char *romname = "PROGDIR:rom/AvP.j64";
    struct MMUContext *ctx = NULL;
    struct Task *me = FindTask(NULL);
    int i, rc = 0, why;
    BPTR f;

    for (i = 1; i < argc; i++) {
        if (!strncmp(argv[i], "ROM=", 4)) romname = argv[i] + 4;
        else if (!strncmp(argv[i], "SECS=", 5)) g_secs = atol(argv[i] + 5);
        else if (!strncmp(argv[i], "GPULIMIT=", 9)) g_gpu_limit = atol(argv[i] + 9);
        else if (!strncmp(argv[i], "DUMPGO=", 7)) g_dumpgo = atol(argv[i] + 7);
        else if (!strncmp(argv[i], "DUMPAFTER", 9)) g_dumpafter = 1;
        else if (!strncmp(argv[i], "LOG=", 4)) g_logname = argv[i] + 4;
        else if (!strncmp(argv[i], "EEPROM=", 7)) g_eeprom_name = argv[i] + 7;
        else if (!stricmp(argv[i], "JPEGCACHE=OFF")) jc_on = 0;
        else if (!stricmp(argv[i], "JPEGCACHE=CHECK")) jc_check = 1;
        else if (!strncmp(argv[i], "JPEGCACHE=", 10)) g_jc_name = argv[i] + 10;
        else if (!strncmp(argv[i], "RAMDUMP=", 8)) g_ramdump = argv[i] + 8;
        else if (!strncmp(argv[i], "SCRIPT=", 7)) g_script = argv[i] + 7;
        else if (!strncmp(argv[i], "GOLEVEL=", 8)) g_golevel = argv[i] + 8;
        else if (!strcmp(argv[i], "INTERP")) g_gpu2c = 0;
        else if (!strcmp(argv[i], "NOWT")) g_no_wt = 1;
        else if (!strnicmp(argv[i], "WAVES=", 6)) g_wave_name = argv[i] + 6;   /* wave tables of the sound chip (4096 bytes) */
        else if (!stricmp(argv[i], "SOUND=AHI")) snd_mode = 2;         /* sound: Paula (default), AHI, off */
        else if (!stricmp(argv[i], "SOUND=PAULA")) snd_mode = 1;
        else if (!stricmp(argv[i], "SOUND=OFF") || !stricmp(argv[i], "NOSOUND")) snd_mode = 0;
        else if (!strnicmp(argv[i], "VOLUME=", 7)) snd_gain = atoi(argv[i] + 7) * 256 / 100;   /* percent, 100 = as the Jaguar */
        else if (!strcmp(argv[i], "GPUZIP")) g_gz_native = 0;
        else if (!strcmp(argv[i], "NOBLOBS")) g_blobs = 0;
        else if (!stricmp(argv[i], "MAZE=GPU")) g_maze_c = 0;
        else if (!stricmp(argv[i], "MAZE=CEIL")) g_maze_c = 1;
        else if (!stricmp(argv[i], "MTRATE=GAME")) g_mt_rate = 0;
        else if (!stricmp(argv[i], "OPPROF")) { jhw_op_prof_kind = 1; jhw_op_clock = pclk; }   /* test: picture time by kind of object */          /* motion tracker sweep once per game frame (faster than the Jaguar) */
        else if (!stricmp(argv[i], "TEXCOLS=OFF")) maze_tex_cols = 0;      /* old way: wall columns read the game's textures */
        else if (!stricmp(argv[i], "FLOOR=FIRST")) maze_floor_defer = 0;   /* old way: floor and ceiling whole, before the walls */
        else if (!stricmp(argv[i], "HUD=MINI")) jhw_hud_mini = 1;
        else if (!stricmp(argv[i], "DIFFICULTY=EASY")) g_dmg_mul = 3;       /* damage to creatures x1.5 */
        else if (!stricmp(argv[i], "DIFFICULTY=VERYEASY")) g_dmg_mul = 6;   /* x3 */
        else if (!stricmp(argv[i], "DIFFICULTY=NORMAL")) g_dmg_mul = 2;
        else if (!stricmp(argv[i], "TRACKER=ON")) g_tracker = 1;
        else if (!stricmp(argv[i], "GODMODE=ON")) g_godmode = 1;   /* own HUD layout; H switches in the game */
        else if (!strnicmp(argv[i], "FPS=", 4)) {     /* game frame rate cap; the game moves per frame, so it also plays faster */
            int f = atoi(argv[i] + 4);
            if (f >= 50) g_min_frames = 1;
            else if (f >= 25) g_min_frames = 2;
            else if (f >= 20) { g_min_frames = 3; g_vb_us = 16667; }   /* 60 VBlanks/s, 3 per frame */
            else if (f >= 16) g_min_frames = 3;
        }
        else if (!strncmp(argv[i], "SLOWSNAP=", 9)) g_slowsnap = argv[i] + 9;
        else if (!stricmp(argv[i], "TIMELINE")) g_tl_on = 1;
        else if (!stricmp(argv[i], "LIVELOG")) g_livelog = 1;
        else if (!stricmp(argv[i], "TIMELINE=ALL")) g_tl_on = 2;   /* also [load] lines all the time */
        else if (!stricmp(argv[i], "LOADPIC=ON")) g_load_pic = 1;
        else if (!stricmp(argv[i], "BLITFORBID")) { extern void (*gpu_blit_crit)(int); gpu_blit_crit = blit_crit; }   /* true blit times in the log */
        else if (!stricmp(argv[i], "MAPLAZY=OFF")) { extern int gpu_map_lazy; gpu_map_lazy = 0; }   /* the automap's two blits as they are */
        else if (!strncmp(argv[i], "KEYS=", 5)) {       /* the launcher: a key code (hex) per role R_UP..R_OPTION */
            const char *q = argv[i] + 5; int r;
            for (r = 0; r < R_N && *q; r++) { g_keys[r] = (UBYTE)strtoul(q, NULL, 16); q = strchr(q, ','); if (!q) break; q++; }
        }
        else if (!stricmp(argv[i], "PAD=JOY")) g_pad_dev = 1;
        else if (!stricmp(argv[i], "PAD=CD32")) g_pad_dev = 2;
        else if (!strncmp(argv[i], "PADBTN=", 7)) {     /* buttons of attack, doors, second attack, next weapon, L, R, pause */
            const char *q = argv[i] + 7; int r;
            for (r = 0; r < 7 && *q; r++) { int b = atoi(q); if (b >= 0 && b < 7) g_padbtn[r] = (UBYTE)b; q = strchr(q, ','); if (!q) break; q++; }
        }
        else if (!stricmp(argv[i], "SCREEN=FULL")) g_full = 1;
        else if (!stricmp(argv[i], "VRAM=OFF")) g_vram = 0;
        else if (!stricmp(argv[i], "VBEARLY=OFF")) g_vb_early = 0;
        else if (!stricmp(argv[i], "VBCATCHUP=OFF")) g_vb_catchup = 0;   /* old way: VBlanks that came while the game was busy are lost */  /* old way: `stop` sleeps to the next tick */
        else if (!stricmp(argv[i], "GPUSUPER")) g_gpu_user = 0;
        else if (!stricmp(argv[i], "GPUPOLL=SUPER")) g_gpu_cont_user = 0;
        else if (!stricmp(argv[i], "GPUVBL=ON")) g_gpu_vbl = 1;
        else if (!stricmp(argv[i], "GPUTIME=OFF")) g_gpu_time = 0;
        else if (!stricmp(argv[i], "GPUTIME=ALL")) g_gpu_time = 2;   /* also the menus' GPU programs at the Jaguar's speed */
        else if (!stricmp(argv[i], "SMOOTH=OFF")) g_smooth = 0;      /* the intro's big words in the game's steps, as on the Jaguar */   /* GPU programs outside the maze as fast as they run here */     /* test: VBlanks inside GPU programs outside the maze */     /* old way: the GPU runs inside the bus error */
        else if (!stricmp(argv[i], "RGB=ON")) jag_rgb = 1;     /* maze drawn straight in RGB565 */
        else if (!stricmp(argv[i], "LUT=FULL")) { extern int jhw_lut_small; jhw_lut_small = 0; }   /* 128 KB colour table */
        else if (!stricmp(argv[i], "QUICK") || !stricmp(argv[i], "QUICK=MARINE")) g_quick = 0;
        else if (!stricmp(argv[i], "QUICK=ALIEN")) g_quick = 4;
        else if (!stricmp(argv[i], "QUICK=PREDATOR")) g_quick = 8;
        else if (!strnicmp(argv[i], "RENDERMENU=", 11)) g_render_menu = atoi(argv[i] + 11) > 0 ? atoi(argv[i] + 11) : 1;
        else if (!strncmp(argv[i], "RENDER=", 7)) g_render_every = atoi(argv[i] + 7) > 0 ? atoi(argv[i] + 7) : 1;
    }
    nlog(AVP_NAME " " AVP_VERSION "\n");
    { int j; nlog("[args]"); for (j = 1; j < argc; j++) if (strncmp(argv[j], "SCRIPT=", 7)) nlog(" %s", argv[j]); nlog("\n");
      for (j = 1; j < argc; j++) if (strlen(g_argline) + strlen(argv[j]) + 2 < sizeof g_argline) { strcat(g_argline, " "); strcat(g_argline, argv[j]); } }
    {   BPTR pd = GetProgramDir();          /* the game's drawer by name: the ticker and the report process have no PROGDIR: */
        int n;
        if (!pd || !NameFromLock(pd, (STRPTR)g_gamedir, sizeof g_gamedir - 2)) strcpy(g_gamedir, "PROGDIR:");
        n = (int)strlen(g_gamedir);
        if (n && g_gamedir[n - 1] != ':' && g_gamedir[n - 1] != '/') { g_gamedir[n] = '/'; g_gamedir[n + 1] = 0; } }
    maze_native_set(g_maze_c);              /* maze renderer routines written in C (maze_fast.c) */
    if (g_full) { g_out_w = 320; g_out_h = 228; g_out_vc0 = 96; }   /* game area: lines 48-275 of the OP output */
    IntuitionBase = (struct IntuitionBase *)OpenLibrary((STRPTR)"intuition.library", 39);
    GfxBase = (struct GfxBase *)OpenLibrary((STRPTR)"graphics.library", 39);
    P96Base = OpenLibrary((STRPTR)"Picasso96API.library", 2);
    MMUBase = OpenLibrary((STRPTR)"mmu.library", 46);
    if (!IntuitionBase || !GfxBase || !P96Base || !MMUBase) { nlog("libraries missing (P96 %p, mmu %p)\n", P96Base, MMUBase); rc = 20; goto out; }
    if (!OpenDevice((STRPTR)"timer.device", UNIT_MICROHZ, (struct IORequest *)&g_tr0, 0)) TimerBase = g_tr0.tr_node.io_Device;
    pclk_init();
    { extern u32 (*gpu_clock)(void); gpu_clock = pclk; }
    g_wall0 = pclk();

    g_rom = alloc_aligned(ROM_SIZE, &g_rom_raw);
    g_ram = alloc_aligned(RAM_SIZE, &g_ram_raw);
    for (i = 0; i < 2; i++) {
        g_fb_raw[i] = AllocMem(OUT_W * OUT_H * 2 + 16, MEMF_FAST | MEMF_CLEAR);
        g_fb[i] = g_fb_raw[i] ? (UWORD *)(((ULONG)g_fb_raw[i] + 15) & ~15UL) : NULL;
    }
    if (!g_rom || !g_ram || !g_fb[0] || !g_fb[1]) { nlog("out of memory\n"); rc = 21; goto out; }
    if (g_dumpgo >= 0) g_snap = AllocMem(RAM_SIZE + 0x1800, MEMF_ANY);
    g_stack_top = (void *)0x207548UL;               /* Jaguar STACK $7548 through the RAM mirror (us_mmu_map_default) */
    if (g_pad_dev && (LowLevelBase = OpenLibrary((STRPTR)"lowlevel.library", 40)))   /* joystick / CD32 pad in port 2 */
        SetJoyPortAttrs(1, SJA_Type, g_pad_dev == 2 ? SJA_TYPE_GAMECTLR : SJA_TYPE_JOYSTK, TAG_DONE);
    nlog("[pad] %s%s\n", g_pad_dev == 2 ? "CD32" : g_pad_dev ? "joystick" : "none", g_pad_dev && !LowLevelBase ? " (no lowlevel.library)" : "");
    if (g_dmg_mul != 2) nlog("[difficulty] %s: damage to creatures x%s\n", g_dmg_mul == 3 ? "EASY" : "VERYEASY", g_dmg_mul == 3 ? "1.5" : "3");
    if (load_file(romname, g_rom, ROM_SIZE) != (int)ROM_SIZE) { nlog("ROM %s: not 4 MB\n", romname); printf("ROM %s not found or not 4 MB\n", romname); rc = 22; goto out; }
    if (patch_rom(g_rom)) { rc = 23; goto out; }
    g_ram[7] = 4;                                   /* stop object at $0 (InitJagu, patched out) */
    for (i = 0; i < 64; i++) jhw_ee[i] = 0xFFFF;
    if ((f = Open((STRPTR)g_eeprom_name, MODE_OLDFILE))) { Read(f, jhw_ee, 128); Close(f); nlog("[ee] %s\n", g_eeprom_name); }
    jc_load_file();

    gpu_init_runtime(g_ram, g_rom, ROM_SIZE);
    gpu_code_overlays();
    gpu_overlay_any = 1;
    jag_rom_c00 = 1;
    gpu_spin_yield = 1;
    gpu_io_rd32 = gio_rd32; gpu_io_wr32 = gio_wr32; gpu_io_rd = gio_rd; gpu_io_wr = gio_wr;
    jhw_gpu_go = avp_gpu_go;
    g_tramp_top = (ULONG)(g_tramp_stack + 16384 - 4) & ~15UL;
    jhw_gpu_running = gpu_running;

    if (us_mmu_map_default(g_ram)) { rc = 28; goto out; }
    if (!g_no_wt && us_mmu_wt_fb(g_ram)) nlog("[mmu] write-through FAIL (goes on)\n");   /* before the copy: our context's supervisor side inherits it */
    ctx = us_mmu_create_context(g_ram, g_rom);
    if (!ctx) { rc = 24; goto out; }
    if (us_bus_err_install(ctx)) { nlog("hook FAIL\n"); rc = 25; goto out; }
    CacheClearU();

    g_vb_sig = AllocSignal(-1);
    if (g_vb_sig < 0) { rc = 26; goto out; }
    g_vbm = 1UL << g_vb_sig;
    g_us_phys_ram = (ULONG)g_ram; g_us_phys_rom = (ULONG)g_rom;
    g_avp_wait_pc = (ULONG)avp_wait_asm;
    g_us_priv_exit_pc = (ULONG)avp_priv_exit;
    g_vb_handler_addr = VB_HANDLER;
    g_md_sr_hi = 0x27;
    g_us_exit_trampoline = (ULONG)avp_exit_c;
    g_game = me;
    if (!CreateNewProcTags(NP_Entry, (ULONG)tick_entry, NP_Name, (ULONG)"avp-tick", NP_StackSize, 16000, NP_Priority, 1, TAG_DONE)) { rc = 27; goto out; }
    Delay(10);
    if (g_gpu_vbl) gpu_poll_hook = gpu_poll;
    jhw_op_smooth = g_smooth;
    { extern int gpu_native_yield; gpu_native_yield = g_gpu_time; }
    avp_snd_init(jhw_dsp_ram, g_rom, ROM_SIZE, g_ram);
    {   /* wave tables of the Jaguar's sound chip for the FM voices (tracker beep, alarm, music): not in the cartridge */
        static UBYTE wave[0x1000];
        BPTR wf = Open((STRPTR)g_wave_name, MODE_OLDFILE);
        if (wf) { if (Read(wf, wave, 0x1000) == 0x1000) { avp_snd_set_wave(wave); g_wave_ok = 1; } Close(wf); }
        nlog("[sound] wave tables %s: %s\n", g_wave_name, g_wave_ok ? "loaded" : "not found (tracker beep, alarm and music are silent)");
    }
    if (snd_mode && !snd_start()) nlog("[sound] no output (%s), the game goes on without\n", snd_stat_out);
    nlog("[sound] %s\n", snd_mode ? snd_stat_out : "off (SOUND=OFF)");
    g_us_old_trapcode = me->tc_TrapCode;
    me->tc_TrapCode = (APTR)us_trap_entry;
    me->tc_ExceptCode = (APTR)us_wd_except_asm;
    me->tc_ExceptData = NULL;
    nlog("[boot] ram %p rom %p stack %p, jump $802000\n", g_ram, g_rom, g_stack_top);

    why = setjmp(g_jb);
    if (why == 0) {
        membench(0, g_ram);
        if (EnterMMUContext(ctx, me)) {
            {   /* supervisor view of the mirror */
                ULONG r;
                g_ram[0xFFF4] = 0xCA; g_ram[0xFFF5] = 0xFE; g_ram[0xFFF6] = 0xBA; g_ram[0xFFF7] = 0xBE;
                CacheClearU();
                r = Supervisor((ULONG (*)())avp_probe_super);
                nlog("[probe] supervisor read $20FFF4 = %08lX (want CAFEBABE), write seen in buffer: %02X%02X%02X%02X, user read %08lX\n",
                     (unsigned long)r, g_ram[0xFFF0], g_ram[0xFFF1], g_ram[0xFFF2], g_ram[0xFFF3], (unsigned long)*(volatile ULONG *)0x20FFF0);
            }
            g_us_new_vec2 = (ULONG)us_fast_bus_entry;
            g_us_old_vec2 = Supervisor((ULONG (*)())us_set_vec2_super);
            SetExcept(g_vbm, g_vbm);
            g_armed = 1;
            g_us_trap_armed = 1;
            us_call_on_stack((void (*)(void))0x802000UL, g_stack_top);
            why = 99;
        } else { nlog("EnterMMUContext FAIL\n"); why = 98; }
    }
    g_armed = 0;
    g_us_trap_armed = 0;
    SetExcept(0, g_vbm);
    LeaveMMUContext(me);
    if (g_us_old_vec2) { g_us_new_vec2 = g_us_old_vec2; Supervisor((ULONG (*)())us_set_vec2_super); g_us_old_vec2 = 0; }
    me->tc_TrapCode = g_us_old_trapcode;
    me->tc_ExceptCode = NULL;

    nlog("[exit] %d: %s\n", why, reason(why));
    nlog("[exit] ticks %lu, VBlanks %lu (masked %lu, from trap %lu), waits %lu, renders %lu\n",
         (unsigned long)g_ticks, (unsigned long)g_vb_n, (unsigned long)g_vb_masked, (unsigned long)g_vb_delivered_trap,
         (unsigned long)g_waits, (unsigned long)g_renders);
    {   /* Object Processor cost on the last picture: whole, without parts */
        static const int skip[8] = { 0, 1, 2, 4, 7, 8 | 16 << 4, 8 | 8 << 4, 8 | 1 << 4 };
        static const char *nm[8] = { "whole", "no object list", "no colour conversion", "no line fill", "nothing",
                                     "no 16-bit objects", "no 8-bit objects", "no 1-bit objects" };
        int m, n;
        for (m = 0; m < 8; m++) {
            struct EClockVal e0, e1;
            jhw_op_skip = skip[m];
            e0.ev_lo = pclk();
            for (n = 0; n < 10; n++) jhw_op_frame(g_fb[0], OUT_W, OUT_W, OUT_H, 0, 0);
            e1.ev_lo = pclk();
            nlog("[op] %s: %lu us per picture\n", nm[m], (unsigned long)((e1.ev_lo - e0.ev_lo) * 141 / 1000));
        }
        jhw_op_skip = 0;
    }
    { ULONG i; for (i = 0; i < g_script_nev; i++) nlog("[script] VBlank %lu key %lu %s\n", g_script_ev[i][0], g_script_ev[i][1], g_script_ev[i][2] ? "down" : "up");
      nlog("[script] keys now: up %d left %d b %d, first maze frame at VBlank %lu\n", jhw_keys[JK_UP], jhw_keys[JK_LEFT], jhw_keys[JK_B], g_first_draw_vb); }
    nlog("[exit] idle (game asleep waiting for the VBlank) %lu ms; VBlanks given early %lu (%s), late %lu, dropped %lu (%s)\n", (unsigned long)(g_idle_ticks / 709),
         (unsigned long)g_vb_borrowed, g_vb_early ? "on" : "off", (unsigned long)g_vb_late, (unsigned long)g_vb_dropped, g_vb_catchup ? "VBCATCHUP" : "VBCATCHUP=OFF");
    { ULONG w = (pclk() - g_wall0) / 709;
      nlog("[exit] GPU runs in user mode %lu (%s), of them slices of polled programs %lu (%s), GPU starts during them %lu; VBlanks given inside GPU programs %lu (%s)\n", (unsigned long)g_gpu_defer_n, g_gpu_user ? "on" : "off, GPUSUPER",
           (unsigned long)g_gpu_cont_n, g_gpu_cont_user ? "on" : "off, GPUPOLL=SUPER", (unsigned long)g_gpu_go_nested, (unsigned long)g_gpu_vbl_n, g_gpu_vbl ? "on, GPUVBL=ON" : "off");
      { int q; for (q = 0; q < 8 && g_pp_pc[q]; q++)
          nlog("[exit] GPU overlay %lu $%06lX: %lu runs, %lu us each, longest %lu us, blits %lu (%lu px, %lu us) each\n", (unsigned long)(g_pp_pc[q] >> 24), (unsigned long)(g_pp_pc[q] & 0xFFFFFF), (unsigned long)g_pp_n[q],
               (unsigned long)(g_pp_t[q] / g_pp_n[q] * 141 / 100), (unsigned long)(g_pp_max[q] * 141 / 100), (unsigned long)(g_pp_bl[q] / g_pp_n[q]), (unsigned long)(g_pp_px[q] / g_pp_n[q]), (unsigned long)(g_pp_bt[q] / g_pp_n[q] * 141 / 100)); }
      nlog("[exit] memory 256 KB read / copy, frame buffer 144 KB copy (us): outside %lu %lu %lu, game (GPU start) %lu %lu %lu\n",
           (unsigned long)g_mb[0][0], (unsigned long)g_mb[0][1], (unsigned long)g_mb[0][2], (unsigned long)g_mb[1][0], (unsigned long)g_mb[1][1], (unsigned long)g_mb[1][2]);
      { extern long gpu_blits8; extern u32 gpu_bt_kind[3], gpu_bt_n[3], gpu_bt_max[3], gpu_bt_maxcmd[3], gpu_bt_maxcnt[3]; int k;
        static const char *nm[3] = { "pixel model", "8-bit lines", "other fast" };
        nlog("[exit] 8-bit blits by lines %ld\n", gpu_blits8);
        for (k = 0; k < 3; k++) nlog("[exit] blits %s: %lu, %lu ms, longest %lu us (cmd %08lX count %08lX)\n", nm[k], (unsigned long)gpu_bt_n[k],
                                     (unsigned long)(gpu_bt_kind[k] / 709), (unsigned long)(gpu_bt_max[k] * 141 / 100), (unsigned long)gpu_bt_maxcmd[k], (unsigned long)gpu_bt_maxcnt[k]); }
      nlog("[exit] tick lengths: <25 ms %lu, 25-40 %lu, 40-80 %lu, 80-200 %lu, longer %lu; longest %lu ms at tick %lu\n",
           (unsigned long)g_tk_hist[0], (unsigned long)g_tk_hist[1], (unsigned long)g_tk_hist[2], (unsigned long)g_tk_hist[3],
           (unsigned long)g_tk_hist[4], (unsigned long)g_tk_max, (unsigned long)g_tk_max_at);
      if (g_wall_draw) { ULONG ms = ((g_sw_last_t ? g_sw_last_t : pclk()) - g_wall_draw) / 709, fr = (g_sw_last_t ? g_sw_last_n : *(volatile ULONG *)(g_ram + 0x2F548)) - g_sw_draw;
          fq_log();
          { int m; for (m = 0; m < 2; m++) { ULONG n = 0, k; for (k = 1; k < 10; k++) n += g_sw_map[m][k];
              nlog("[exit] map %s: %lu frames, %lu.%lu fps; VBlanks per frame (1..8, 9+): %lu %lu %lu %lu %lu %lu %lu %lu %lu\n", m ? "on " : "off",
                   (unsigned long)n, (unsigned long)(n * 10000UL / (g_sw_mapt[m] / 709 + 1) / 10), (unsigned long)(n * 10000UL / (g_sw_mapt[m] / 709 + 1) % 10),
                   (unsigned long)g_sw_map[m][1], (unsigned long)g_sw_map[m][2], (unsigned long)g_sw_map[m][3], (unsigned long)g_sw_map[m][4],
                   (unsigned long)g_sw_map[m][5], (unsigned long)g_sw_map[m][6], (unsigned long)g_sw_map[m][7], (unsigned long)g_sw_map[m][8],
                   (unsigned long)g_sw_map[m][9]); } }
          nlog("[exit] VBlanks per game frame (1..8, 9+): %lu %lu %lu %lu %lu %lu %lu %lu %lu\n", (unsigned long)g_sw_hist[1],
               (unsigned long)g_sw_hist[2], (unsigned long)g_sw_hist[3], (unsigned long)g_sw_hist[4], (unsigned long)g_sw_hist[5],
               (unsigned long)g_sw_hist[6], (unsigned long)g_sw_hist[7], (unsigned long)g_sw_hist[8], (unsigned long)g_sw_hist[9]);
          nlog("[exit] REAL SPEED: %lu game frames in %lu ms since the first maze picture = %lu.%lu fps\n", (unsigned long)fr, (unsigned long)ms,
               (unsigned long)(fr * 1000 / (ms ? ms : 1)), (unsigned long)(fr * 10000 / (ms ? ms : 1) % 10)); }
      nlog("[exit] real time %lu ms (profile clock %s), ticks %lu = %lu ms at 20 ms\n", (unsigned long)w,
           g_fclk ? "Warp FPGA" : "ReadEClock", (unsigned long)g_ticks, (unsigned long)g_ticks * 20); }
    nlog("[exit] time: OP render %lu ms, VBlank handler %lu ms, GPU C continued %lu ms (%lu times), interpreter slices %lu ms, total %lu s\n",
         (unsigned long)(g_render_ticks / 709), (unsigned long)(g_vb_ticks / 709), (unsigned long)(g_blob_cont_ticks / 709),
         (unsigned long)g_blob_conts, (unsigned long)(g_interp_ticks / 709), (unsigned long)g_ticks / 50);
    if (g_pad_reset) nlog("[exit] CD32 pad: port set to a game controller again %lu times (another program had reset it)\n", g_pad_reset);
    nlog("[exit] object pointer code patched at %d of 2 places\n", g_objptr_patched);
    if (g_dmg_mul != 2)
        nlog("[exit] difficulty: damage x%d/2, creature loop %s, %lu hits made stronger\n", g_dmg_mul,
             g_easy_patched ? "patched" : "NOT patched (code differs)", g_easy_hits);
    nlog("[exit] pictures straight into VRAM: %s, failures %lu, bitmaps %p %p, %ld bytes per row\n", g_vram ? "on" : "off (VRAM=OFF)", (unsigned long)g_vram_fail, (void *)g_vaddr[0], (void *)g_vaddr[1], (long)g_vbpr);
    nlog("[exit] maze routines in C: %s, %ld calls, %ld blits through the model\n", g_maze_c == 3 ? "DrawCeiling, DrawWalls" : g_maze_c ? "DrawCeiling (MAZE=CEIL)" : "off (MAZE=GPU)", maze_native_calls, maze_native_slow);
    if (g_gpu_c_draws) { int k; for (k = 0; k < GPU_BT_TAB && gpu_bt_tab[k].n; k++)
        nlog("[exit] blits since the first maze frame, per frame: cmd %08lX %s: %lu.%lu blits, %lu px, %lu us (last: A1 $%06lX A2 $%06lX count %08lX)\n",
             (unsigned long)gpu_bt_tab[k].cmd, gpu_bt_tab[k].kind == 0 ? "model" : gpu_bt_tab[k].kind == 1 ? "8-bit lines" : "fast",
             (unsigned long)(gpu_bt_tab[k].n / g_gpu_c_draws), (unsigned long)(gpu_bt_tab[k].n * 10 / g_gpu_c_draws % 10), (unsigned long)(gpu_bt_tab[k].px / g_gpu_c_draws),
             (unsigned long)(gpu_bt_tab[k].ticks / g_gpu_c_draws * 141 / 100), (unsigned long)gpu_bt_tab[k].a1, (unsigned long)gpu_bt_tab[k].a2, (unsigned long)gpu_bt_tab[k].cnt); }
    if (g_gpu_c_draws) { int k; for (k = 0; k < GAP_MAX && g_gap[k].n; k++)
        nlog("[exit] game time from %s%06lX to %s%06lX: %lu times, %lu us each, %lu us per frame\n",
             g_gap[k].from < 16 ? (g_gap[k].from == 1 ? "wait " : "wait end ") : (g_gap[k].from >> 31) ? "end of $" : "start of $", (unsigned long)(g_gap[k].from & 0xFFFFFF),
             g_gap[k].to < 16 ? (g_gap[k].to == 1 ? "wait " : "wait end ") : (g_gap[k].to >> 31) ? "end of $" : "start of $", (unsigned long)(g_gap[k].to & 0xFFFFFF),
             (unsigned long)g_gap[k].n, (unsigned long)(g_gap[k].ticks / g_gap[k].n * 141 / 100), (unsigned long)(g_gap[k].ticks / g_gpu_c_draws * 141 / 100)); }
    nlog("[exit] wall textures by columns: %s, %ld built, %ld found changed, %ld pixels per frame\n", maze_tex_cols ? "on" : "off (TEXCOLS=OFF)",
         maze_tex_built, maze_tex_stale, g_gpu_c_draws ? maze_tex_px / (long)g_gpu_c_draws : 0L);
    nlog("[exit] sound %s: %lu buffers of 20 ms, %lu underruns (since the first maze frame: %lu of %lu), mixing %lu us per buffer, peak %lu of 32767, %lu clipped samples; voice blocks %ld, voices of unknown types %ld; music ticks %ld, notes %ld; buffers mixed in the interrupt %lu\n",
         snd_stat_out, (unsigned long)snd_stat_bufs, (unsigned long)snd_stat_underrun, (unsigned long)(snd_stat_underrun - g_snd_ur0), (unsigned long)(snd_stat_bufs - g_snd_b0), (unsigned long)(snd_stat_bufs ? snd_stat_mix_ticks / snd_stat_bufs * 141 / 100 : 0),
         (unsigned long)snd_stat_peak, (unsigned long)snd_stat_clip, avp_snd_voices_mixed, avp_snd_unknown, avp_snd_ticks, avp_snd_notes, (unsigned long)snd_stat_irq_mix);
    nlog("[exit] motion tracker: %s, %lu steps, %lu frames held\n", g_mt_rate ? "12.5 steps a second (MTRATE)" : "one step per game frame (MTRATE=GAME)", (unsigned long)g_mt_steps, (unsigned long)g_mt_holds);
    if (jhw_op_prof_kind) { int k; for (k = 0; k < 32 && jhw_op_prof[k].calls; k++)
        nlog("[opprof] %s depth %lu width %lu flags %lX: %lu ms in %lu lines, %lu us per picture\n", (jhw_op_prof[k].addr >> 31) ? "scaled" : "plain ",
             (unsigned long)((jhw_op_prof[k].addr >> 16) & 7), (unsigned long)(jhw_op_prof[k].addr & 0x3FF), (unsigned long)((jhw_op_prof[k].addr >> 25) & 7),
             (unsigned long)(jhw_op_prof[k].ticks / 709), (unsigned long)jhw_op_prof[k].calls, (unsigned long)(g_renders ? jhw_op_prof[k].ticks / g_renders * 141 / 100 : 0)); }
    nlog("[exit] GPU time of the Jaguar for programs outside the maze: %s, slices held back %lu\n", g_gpu_time ? "on (GPUTIME)" : "off", (unsigned long)g_gpu_held);
    nlog("[exit] pictures left out while a level loaded (unchanged): %lu\n", (unsigned long)g_load_skipped);
    { int q; for (q = 0; q < 8 && g_bp_name[q]; q++) nlog("[exit] GPU program %s: %lu slices, %lu ms (blits %lu ms), longest %lu us\n", g_bp_name[q], (unsigned long)g_bp_n[q],
        (unsigned long)(g_bp_ticks[q] / 709), (unsigned long)(g_bp_blit[q] / 709), (unsigned long)(g_bp_max[q] * 141 / 100)); }
    nlog("[exit] VBlank held back at a tick (game 68k, GPU first run, polled slice, picture, slice in exc, slice in wait, gunzip, VBlank): %lu %lu %lu %lu %lu %lu %lu %lu\n",
         (unsigned long)g_phase_hist[0], (unsigned long)g_phase_hist[1], (unsigned long)g_phase_hist[2], (unsigned long)g_phase_hist[3],
         (unsigned long)g_phase_hist[4], (unsigned long)g_phase_hist[5], (unsigned long)g_phase_hist[6], (unsigned long)g_phase_hist[7]);
    { int q; nlog("[exit] held back in game code, last I/O pc (bit 31 in wait, 30 in the exception):"); for (q = 0; q < 8 && g_held_pc_n[q]; q++) nlog(" %08lX:%lu", (unsigned long)g_held_pc[q], (unsigned long)g_held_pc_n[q]); nlog("\n"); }
    { ULONG i; nlog("[exit] VBlanks dropped (tick:count:last GPU pc):"); for (i = 0; i < g_vb_drop_n; i++) nlog(" %lu:%lu:%lX", (unsigned long)g_vb_drop_at[i][0], (unsigned long)g_vb_drop_at[i][1], (unsigned long)g_vb_drop_at[i][2]); nlog("\n"); }
    { ULONG i; nlog("[exit] long ticks (tick:ms):"); for (i = 0; i < g_tk_long_n; i++) nlog(" %lu:%lu", (unsigned long)g_tk_long[i][0], (unsigned long)g_tk_long[i][1]); nlog("\n"); }
    { int k; for (k = 0; k < 8; k++) { const UBYTE *v = jhw_dsp_ram + 0xC00 + 0x50 * k; int j; nlog("[exit] DSP voice %d:", k);
        for (j = 0; j < 0x20; j += 4) nlog(" %02X%02X%02X%02X", v[j], v[j + 1], v[j + 2], v[j + 3]); nlog("\n"); } }
    { ULONG i; nlog("[exit] sound underruns at buffer:"); for (i = 0; i < snd_ur_n; i++) nlog(" %lu", (unsigned long)snd_ur_at[i]); nlog("\n"); }
    if (g_gpu_c_draws) nlog("[exit] maze per frame: DrawCeiling %lu us, DrawWalls %lu us (its column blits %lu us), floor after the walls %lu us (%ld of %ld pixels drawn), %s\n",
         (unsigned long)(maze_ticks[0] / g_gpu_c_draws * 141 / 100), (unsigned long)(maze_ticks[1] / g_gpu_c_draws * 141 / 100), (unsigned long)(maze_ticks[3] / g_gpu_c_draws * 141 / 100),
         (unsigned long)(maze_ticks[2] / g_gpu_c_draws * 141 / 100), maze_fd_px_drawn / (long)g_gpu_c_draws, maze_fd_px / (long)g_gpu_c_draws, maze_floor_defer ? "FLOOR=AFTER" : "FLOOR=FIRST");
    nlog("[exit] screen: %s mode $%08lX %ldx%ld; QUICK %d patched %d\n", g_full ? "full" : "window", (unsigned long)g_mode_id,
         (long)g_mode_w, (long)g_mode_h, g_quick, g_quick_patched);
    tl_log();
    nlog("[exit] native gunzip %lu calls, %lu bytes, %lu ms, errors %lu\n", (unsigned long)g_gz_n, (unsigned long)g_gz_bytes,
         (unsigned long)(g_gz_ticks / 709), (unsigned long)g_gz_err);
    nlog("[exit] translated other GPU programs: %lu starts (to interpreter %lu, last %s at $%06lX), %lu ms in first runs\n", (unsigned long)g_blob_runs,
         (unsigned long)g_blob_fallback, g_blob_fb_name, (unsigned long)g_blob_fb_pc, (unsigned long)(g_blob_ticks / 709));
    nlog("[exit] translated GPU runs %lu (DrawScreen %lu), %lu ms; game frames (swaps) %lu\n", (unsigned long)g_gpu_c_runs,
         (unsigned long)g_gpu_c_draws, (unsigned long)(g_gpu_c_ticks / 709), (unsigned long)*(ULONG *)(g_ram + 0x2F548));
    nlog("[exit] GPU starts %lu, slices %lu, errors %lu (fail %s $%06lX), last start $%06lX, running %d, instr %ld\n",
         (unsigned long)g_gpu_go, (unsigned long)g_gpu_slices, (unsigned long)g_gpu_err, gpu_fail_what ? gpu_fail_what : "-",
         (unsigned long)gpu_fail_addr, (unsigned long)g_last_gpu_pc, gpu_interp_running(), gpu_int_icount);
    nlog("[exit] io R %lu W %lu; fast %lu, fallback %lu (mismatch %lu); library %lu; bad %lu ($%08lX at PC $%08lX); fetch $%08lX\n",
         (unsigned long)g_io_r, (unsigned long)g_io_w, (unsigned long)g_fast_handled, (unsigned long)g_fast_fallback,
         (unsigned long)g_fast_mismatch, (unsigned long)g_us_fault_counter, (unsigned long)g_us_bad_n,
         (unsigned long)g_us_bad_addr, (unsigned long)g_us_bad_pc, (unsigned long)g_us_instr_fault_addr);
    for (i = 0; i < (int)g_fast_fb_count && i < 16; i++)
        nlog("[fast] fallback PC $%08lX op $%04lX\n", (unsigned long)g_fast_fb_pc[i], (unsigned long)g_fast_fb_op[i]);
    for (i = 0; i < 16 && i < (int)g_lib_n; i++) {
        ULONG k = (g_lib_n - 1 - i) & 63;
        nlog("[lib] PC $%08lX addr $%08lX\n", (unsigned long)g_lib_pc[k], (unsigned long)g_lib_addr[k]);
    }
    nlog("[priv] usp %lu move#sr %lu logic %lu moveDn %lu movesr %lu stop %lu rte %lu unknown %lu; last PC $%06lX op $%04lX SR_hi $%02X\n",
         (unsigned long)g_priv_count[0], (unsigned long)g_priv_count[1], (unsigned long)g_priv_count[2],
         (unsigned long)g_priv_count[3], (unsigned long)g_priv_count[4], (unsigned long)g_priv_count[5],
         (unsigned long)g_priv_count[6], (unsigned long)g_priv_count[7], (unsigned long)g_priv_last_pc,
         (unsigned long)g_priv_last_op, (unsigned)g_md_sr_hi);
    if (why == 16) {   /* the game stack read three ways: buffer, mirror in user mode, mirror in supervisor mode */
        ULONG a;
        for (a = 0x7400; a < 0x7550; a += 16) {
            ULONG j, d = 0;
            nlog("[stk] $%04lX buf", (unsigned long)a);
            for (j = 0; j < 16; j += 4) nlog(" %08lX", (unsigned long)*(volatile ULONG *)(g_ram + a + j));
            nlog(" | user");
            for (j = 0; j < 16; j += 4) { ULONG u = *(volatile ULONG *)(0x200000 + a + j); d |= u ^ *(volatile ULONG *)(g_ram + a + j); nlog(" %08lX", (unsigned long)u); }
            nlog(" | super");
            for (j = 0; j < 16; j += 4) { ULONG v; g_avp_peek_addr = 0x200000 + a + j; v = Supervisor((ULONG (*)())avp_peek_super); d |= v ^ *(volatile ULONG *)(g_ram + a + j); nlog(" %08lX", (unsigned long)v); }
            nlog("%s\n", d ? "  DIFFERENT" : "");
        }
    }
    if (why == 16) {
        nlog("[exc] vector %lu frame SR %04X PC %04X%04X fmt %04X | %04X %04X %04X %04X\n[exc] d0-d7:", (unsigned long)g_priv_last_vec,
             g_priv_last_frame[0], g_priv_last_frame[1], g_priv_last_frame[2], g_priv_last_frame[3], g_priv_last_frame[4],
             g_priv_last_frame[5], g_priv_last_frame[6], g_priv_last_frame[7]);
        for (i = 0; i < 8; i++) nlog(" %08lX", (unsigned long)g_priv_exc_regs[i]);
        nlog("\n[exc] a0-a6:"); for (i = 8; i < 15; i++) nlog(" %08lX", (unsigned long)g_priv_exc_regs[i]);
        nlog(" usp %08lX\n[exc] stack:", (unsigned long)g_priv_exc_usp);
        for (i = 0; i < 8; i++) nlog(" %08lX", (unsigned long)g_priv_exc_stk[i]);
        nlog("\n");
    }
    for (i = (int)g_priv_ring_count - 12; i < (int)g_priv_ring_count; i++) if (i >= 0)
        nlog("[ring] %d: PC $%08lX vec %lu op $%04lX usp $%08lX\n", i, (unsigned long)g_priv_ring_pc[i & 1023],
             (unsigned long)(g_priv_ring_op[i & 1023] >> 16), (unsigned long)(g_priv_ring_op[i & 1023] & 0xFFFF), (unsigned long)g_priv_ring_usp[i & 1023]);
    for (i = (int)g_gpu_go - 32; i < (int)g_gpu_go; i++) if (i >= 0)
        nlog("[gpu] %d: $%06lX from 68k $%06lX tick %lu, %lu instr%s\n", i, (unsigned long)g_gs_pc[i & 31], (unsigned long)g_gs_68k[i & 31],
             (unsigned long)g_gs_tick[i & 31], (unsigned long)(g_gs_res[i & 31] & 0x7FFFFFFF), (g_gs_res[i & 31] & 0x80000000UL) ? " (still running)" : "");
    for (i = (int)g_gpu_go - 32; i < (int)g_gpu_go; i++) if (i >= 0) {
        int j; nlog("[gpu] %d crc %08lX $7F80 before:", i, (unsigned long)g_gs_crc[i & 31]);
        for (j = 0; j < 8; j++) nlog(" %lX", (unsigned long)g_gs_p0[i & 31][j]);
        nlog(" after:"); for (j = 0; j < 8; j++) nlog(" %lX", (unsigned long)g_gs_p1[i & 31][j]); nlog("\n");
    }
    nlog("[exit] GPU spin exits %ld\n", gpu_int_spins);
    nlog("[exit] last fast-path PC $%06lX\n", (unsigned long)g_fast_last_pc);
    if (g_us_foreign_n) nlog("[trap] other traps %lu, last vector %lu PC $%08lX\n", (unsigned long)g_us_foreign_n,
                             (unsigned long)g_us_foreign_vec, (unsigned long)g_us_foreign_pc);
    if (g_us_foreign_n) {
        nlog("[trap] d0-d7:"); for (i = 0; i < 8; i++) nlog(" %08lX", (unsigned long)g_us_foreign_regs[i]);
        nlog("\n[trap] a0-a6:"); for (i = 8; i < 15; i++) nlog(" %08lX", (unsigned long)g_us_foreign_regs[i]);
        nlog(" usp %08lX\n[trap] stack:", (unsigned long)g_us_foreign_usp);
        for (i = 0; i < 16; i++) nlog(" %08lX", (unsigned long)g_us_foreign_stk[i]);
        nlog("\n");
    }
    if (g_snap && g_ramdump && (f = Open((STRPTR)g_ramdump, MODE_NEWFILE))) { Write(f, g_snap, RAM_SIZE + 0x1800); Close(f); g_ramdump = NULL; }
    if (g_snap) { FreeMem(g_snap, RAM_SIZE + 0x1800); g_snap = NULL; }
    if (g_ramdump && (f = Open((STRPTR)g_ramdump, MODE_NEWFILE))) { Write(f, g_ram, RAM_SIZE); Write(f, jhw_tom, 0x400); Write(f, jhw_clut, 0x200); Close(f); }
    if (jhw_ee_dirty && (f = Open((STRPTR)g_eeprom_name, MODE_NEWFILE))) { Write(f, jhw_ee, 128); Close(f); }

out:
#define QSTEP(t) do { nlog("[quit] " t "\n"); if (g_livelog) nlog_flush(); } while (0)
    QSTEP("1 out");
    snd_stop();
    QSTEP("3 sound stopped");
    g_tick_quit = 1;
    if (g_game) { int n = 0; while (!g_tick_done && n++ < 200) Delay(1); }
    QSTEP("4 ticker ended");
    jc_write_new(1);
    nlog("[jpegcache] copied %ld, unpacked %ld (new %ld), checked %ld, different %ld; written to %s: %lu (%lu KB), errors %lu\n",
         jc_hits, jc_misses, jc_new, jc_checked, jc_bad, g_jc_name, (unsigned long)g_jc_written, (unsigned long)(g_jc_wbytes >> 10), (unsigned long)g_jc_werr);
    jc_clear();
    us_bus_err_remove();
    QSTEP("6 bus error handler removed");
    us_mmu_destroy_context();
    us_mmu_unmap_default();
    us_mmu_wt_restore();
    QSTEP("7 mmu restored");
    if (g_vb_sig >= 0) FreeSignal(g_vb_sig);
    if (g_slowsnap_buf) {
        BPTR sf = Open((STRPTR)g_slowsnap, MODE_NEWFILE);
        if (sf) { Write(sf, g_slowsnap_buf, 0x200600); Close(sf); }
        nlog("[slowsnap] picture of %lu us at VBlank %lu -> %s\n", (unsigned long)g_slowsnap_us, (unsigned long)g_slowsnap_vb, g_slowsnap);
        FreeVec(g_slowsnap_buf); g_slowsnap_buf = NULL;
    }
    nlog_flush();
    if (g_fb_raw[1]) FreeMem(g_fb_raw[1], OUT_W * OUT_H * 2 + 16);
    if (g_fb_raw[0]) FreeMem(g_fb_raw[0], OUT_W * OUT_H * 2 + 16);
    if (g_ram_raw) FreeMem(g_ram_raw, RAM_SIZE + 4096);
    if (g_rom_raw) FreeMem(g_rom_raw, ROM_SIZE + 4096);
    if (TimerBase) CloseDevice((struct IORequest *)&g_tr0);
    if (LowLevelBase) { SetJoyPortAttrs(1, SJA_Reinitialize, TRUE, TAG_DONE); CloseLibrary(LowLevelBase); LowLevelBase = NULL; }
    if (MMUBase) CloseLibrary(MMUBase);
    if (P96Base) CloseLibrary(P96Base);
    if (GfxBase) CloseLibrary((struct Library *)GfxBase);
    if (IntuitionBase) CloseLibrary((struct Library *)IntuitionBase);
    return rc;
}
