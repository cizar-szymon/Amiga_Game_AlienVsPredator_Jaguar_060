/* MMU context for running the cartridge 68000 code natively (method C, as the Mega Drive ports,
 * MegaDrive_PORTING.md ch. 4).  Map of Amiga 1 in docs/PORTING.md (memprobe).
 *
 *   $001000-$1FFFFF  Jaguar RAM (2 MB buffer + $1000)           REMAPPED, copyback
 *   $200000-$3FFFFF  RAM mirror (same buffer)                    REMAPPED
 *   $800000-$BFCFFF  cartridge copy in Fast RAM                  REMAPPED
 *   $C00000-$C00FFF  cartridge $BFD000-$BFDFFF (tail moved off the CIA-B page; pointers patched)
 *   $F00000-$F1FFFF  TOM / JERRY                                  INVALID|REPAIRABLE -> bus_fast.c / bus_err.c
 *
 * Page $0-$FFF stays default (ExecBase at $4).  Kickstart, custom chips and CIA are never touched. */
#include <exec/types.h>
#include <exec/memory.h>
#include <mmu/mmubase.h>
#include <mmu/context.h>
#include <mmu/mmutags.h>
#include <mmu/descriptor.h>
#include <proto/exec.h>
#include <proto/mmu.h>

extern struct Library *MMUBase;
void nlog(const char *fmt, ...);

#define CACHEFLAGS (MAPP_CACHEINHIBIT|MAPP_COPYBACK|MAPP_NONSERIALIZED|MAPP_IMPRECISE)
#define CLEARFLAGS (MAPP_ROM|MAPP_WRITEPROTECTED|MAPP_INVALID|MAPP_BLANK|MAPP_SWAPPED|MAPP_SUPERVISORONLY)

struct MMUContext *g_us_ctx = NULL;

static int map(struct MMUContext *ctx, ULONG lo, ULONG size, ULONG dest, const char *what)
{
    if (!SetProperties(ctx, MAPP_REMAPPED | MAPP_COPYBACK, MAPP_REMAPPED | CACHEFLAGS | CLEARFLAGS,
                       lo, size, MAPTAG_DESTINATION, dest, TAG_DONE)) {
        nlog("[mmu] %s $%06lX +$%lX -> $%08lX FAIL\n", what, lo, size, dest);
        return 1;
    }
    nlog("[mmu] %s $%06lX-$%06lX -> $%08lX\n", what, lo, lo + size - 1, dest);
    return 0;
}

struct MMUContext *us_mmu_create_context(UBYTE *ram, UBYTE *rom)
{
    struct MMUContext *def = DefaultContext(), *ctx;
    ULONG io = MAPP_INVALID | MAPP_CACHEINHIBIT | MAPP_IMPRECISE | MAPP_REPAIRABLE;
    if (!def) return NULL;
    ctx = CreateMMUContext(MCXTAG_COPY, (ULONG)def, TAG_DONE);
    if (!ctx) { nlog("[mmu] CreateMMUContext FAIL\n"); return NULL; }
    nlog("[mmu] page size %lu, ram %p rom %p\n", (unsigned long)GetPageSize(ctx), ram, rom);
    if (map(ctx, 0x001000, 0x1FF000, (ULONG)ram + 0x1000, "RAM") ||
        map(ctx, 0x200000, 0x200000, (ULONG)ram, "RAM mirror") ||
        map(ctx, 0x800000, 0x3FD000, (ULONG)rom, "ROM") ||
        map(ctx, 0xC00000, 0x001000, (ULONG)rom + 0x3FD000, "ROM tail")) goto fail;
    if (!SetProperties(ctx, io, MAPP_INVALID | MAPP_REMAPPED | CACHEFLAGS | MAPP_REPAIRABLE | CLEARFLAGS,
                       0xF00000, 0x20000, TAG_DONE)) { nlog("[mmu] TOM/JERRY INVALID FAIL\n"); goto fail; }
    nlog("[mmu] $F00000-$F1FFFF TOM/JERRY -> INVALID|REPAIRABLE\n");
    if (!RebuildTree(ctx)) { nlog("[mmu] RebuildTree FAIL\n"); goto fail; }
    g_us_ctx = ctx;
    return ctx;
fail:
    DeleteMMUContext(ctx);
    return NULL;
}

/* The RAM mirror $200000-$3FFFFF also in the global supervisor tree (SuperContext(DefaultContext()): one for
 * all contexts, mmu.doc): the game stack lives there ($207548 = Jaguar $7548), and Exec pushes the task's
 * context (registers, FPU) to its USP in supervisor mode.  Without it the frames went to BLANK memory and the
 * task came back with zeros (WinUAE 13.12.2026).  The blitter / GPU (24-bit addresses) reach the same memory.
 * On the A1200 the range is empty (BLANK) and nobody else uses it. */
static ULONG g_def_old = 0;
static int g_def_mapped = 0;
int us_mmu_map_default(UBYTE *ram)
{
    struct MMUContext *def = DefaultContext() ? SuperContext(DefaultContext()) : NULL;
    if (!def) return 1;
    g_def_old = GetProperties(def, 0x200000, TAG_DONE);
    if (g_def_old & MAPP_REMAPPED) {       /* left by a run that ended badly: back to empty first, it is empty on the A1200 */
        nlog("[mmu] supervisor tree: $200000 still remapped ($%08lX) by an earlier run, cleared\n", (unsigned long)g_def_old);
        SetProperties(def, MAPP_BLANK, MAPP_REMAPPED | MAPP_BLANK | CACHEFLAGS | CLEARFLAGS, 0x200000, 0x200000, TAG_DONE);
        RebuildTree(def);
        g_def_old = MAPP_BLANK;
    }
    if (!SetProperties(def, MAPP_REMAPPED | MAPP_COPYBACK, MAPP_REMAPPED | CACHEFLAGS | CLEARFLAGS,
                       0x200000, 0x200000, MAPTAG_DESTINATION, (ULONG)ram, TAG_DONE)) { nlog("[mmu] default mirror FAIL\n"); return 2; }
    if (!RebuildTree(def)) { nlog("[mmu] default RebuildTree FAIL\n"); return 3; }
    g_def_mapped = 1;
    nlog("[mmu] supervisor tree: $200000-$3FFFFF -> %p (was $%08lX)\n", ram, (unsigned long)g_def_old);
    return 0;
}
void us_mmu_unmap_default(void)
{
    struct MMUContext *def = DefaultContext() ? SuperContext(DefaultContext()) : NULL;
    if (!g_def_mapped || !def) return;
    SetProperties(def, g_def_old & ~MAPP_REMAPPED, MAPP_REMAPPED | MAPP_BLANK | CACHEFLAGS | CLEARFLAGS, 0x200000, 0x200000, TAG_DONE);
    RebuildTree(def);
    g_def_mapped = 0;
}

/* Frame buffers of the maze ($95000-$DDFFF of the Jaguar RAM) write-through in the supervisor tree, where the
 * translated GPU code and the blitter run (bus-error path): column writes every 640 B then do not load cache
 * lines (gpubench, Amiga 1: 62.3 -> 56.2 ms per frame). */
static ULONG g_wt_lo, g_wt_old[2];
#define WT_LEN (0xDE000 - 0x95000)
/* both trees of the default context (our context is copied from it afterwards, user and supervisor side) */
int us_mmu_wt_fb(UBYTE *ram)
{
    struct MMUContext *c[2];
    int i;
    c[0] = DefaultContext(); c[1] = c[0] ? SuperContext(c[0]) : NULL;
    if (!c[0] || !c[1]) return 1;
    g_wt_lo = (ULONG)ram + 0x95000;
    CacheClearU();
    for (i = 0; i < 2; i++) {
        g_wt_old[i] = GetProperties(c[i], g_wt_lo, TAG_DONE);
        if (!SetProperties(c[i], 0, MAPP_COPYBACK | MAPP_CACHEINHIBIT, g_wt_lo, WT_LEN, TAG_DONE) || !RebuildTree(c[i])) {
            nlog("[mmu] write-through tree %d FAIL\n", i);
            return 2;
        }
    }
    nlog("[mmu] frame buffers write-through, were $%08lX / $%08lX\n", (unsigned long)g_wt_old[0], (unsigned long)g_wt_old[1]);
    return 0;
}
void us_mmu_wt_restore(void)
{
    struct MMUContext *c[2];
    int i;
    if (!g_wt_lo) return;
    c[0] = DefaultContext(); c[1] = c[0] ? SuperContext(c[0]) : NULL;
    CacheClearU();
    for (i = 0; i < 2; i++) if (c[i]) {
        SetProperties(c[i], g_wt_old[i] & (MAPP_COPYBACK | MAPP_CACHEINHIBIT), MAPP_COPYBACK | MAPP_CACHEINHIBIT, g_wt_lo, WT_LEN, TAG_DONE);
        RebuildTree(c[i]);
    }
    g_wt_lo = 0;
}

void us_mmu_destroy_context(void)
{
    if (g_us_ctx) { DeleteMMUContext(g_us_ctx); g_us_ctx = NULL; }
}
