/* mmu.library segfault hook (MMUEH_SEGFAULT) for what the fast path (bus_fast.c) does not decode
 * (MOVEM, BSET, ADD to hardware ...): the library completes the instruction, we only supply / take the data.
 * Supervisor, no OS calls.  A fetch from an INVALID page (wild jump) or the fault watchdog leaves through
 * EXDF_CALL into avp_exit_c (user mode, longjmp). */
#include <exec/types.h>
#include <mmu/mmubase.h>
#include <mmu/context.h>
#include <mmu/exceptions.h>
#include <mmu/mmutags.h>
#include <proto/mmu.h>

extern struct Library *MMUBase;
extern void bus_err_asm_entry(void);
ULONG avp_io_read(ULONG a, int size);
void avp_io_write(ULONG a, int size, ULONG v);
int avp_is_io(ULONG a);

static struct ExceptionHook *g_hook = NULL;
volatile ULONG g_us_fault_counter = 0;       /* faults through the library */
volatile ULONG g_us_fault_limit = 0;         /* 0 = no watchdog */
volatile ULONG g_us_exit_trampoline = 0;     /* user-mode exit (longjmp) */
volatile ULONG g_us_exit_fired = 0;
volatile ULONG g_us_instr_fault_addr = 0;    /* != 0: instruction fetch from an INVALID page */
volatile ULONG g_us_bad_addr = 0, g_us_bad_pc = 0, g_us_bad_n = 0;   /* faults outside the Jaguar hardware */
#define LRING 64
volatile ULONG g_lib_pc[LRING], g_lib_addr[LRING], g_lib_n = 0;

void bus_err_c_handler(struct ExceptionData *exd)
{
    ULONG addr = (ULONG)exd->exd_FaultAddress, flags = exd->exd_Flags, pc = (ULONG)exd->exd_ReturnPC;
    ULONG next = (ULONG)exd->exd_NextFaultAddress;
    int size = (int)((next >= addr) ? (next - addr + 1) : (addr - next + 1));
    g_us_fault_counter++;
    {
        ULONG k = g_lib_n++ & (LRING - 1);
        g_lib_pc[k] = pc; g_lib_addr[k] = addr | ((flags & EXDF_WRITE) ? 0x80000000UL : 0);
    }
    if ((flags & EXDF_INSTRUCTION) || !avp_is_io(addr) ||
        (g_us_fault_limit && g_us_fault_counter > g_us_fault_limit)) {
        if (!(flags & EXDF_INSTRUCTION) && !avp_is_io(addr)) { g_us_bad_addr = addr; g_us_bad_pc = pc; g_us_bad_n++; }
        if (g_us_exit_trampoline && !g_us_exit_fired) {
            g_us_exit_fired = 1;
            if (flags & EXDF_INSTRUCTION) g_us_instr_fault_addr = addr;
            exd->exd_ReturnPC = (APTR)g_us_exit_trampoline;
            exd->exd_Flags |= EXDF_CALL;
            return;
        }
    }
    if (size != 1 && size != 2) size = 4;
    if (flags & EXDF_WRITE) {
        avp_io_write(addr & 0xFFFFFF, size, exd->exd_Data);
        exd->exd_Flags |= EXDF_WRITECOMPLETE;
        return;
    }
    exd->exd_Data = avp_io_read(addr & 0xFFFFFF, size);
    exd->exd_Flags |= EXDF_READBACK;
}

int us_bus_err_install(struct MMUContext *ctx)
{
    g_hook = AddContextHook(MADTAG_CONTEXT, (ULONG)ctx, MADTAG_TYPE, MMUEH_SEGFAULT,
                            MADTAG_CODE, (ULONG)bus_err_asm_entry, MADTAG_NAME, (ULONG)"avp-jaguar-io",
                            MADTAG_PRI, 0L, TAG_DONE);
    if (!g_hook) return 1;
    ActivateException(g_hook);           /* without it the fault goes to vector 2 (MegaDrive_PORTING.md) */
    return 0;
}

void us_bus_err_remove(void)
{
    if (g_hook) { RemContextHook(g_hook); g_hook = NULL; }
}
