/* memprobe: what does this Amiga have where the Jaguar keeps its cartridge ($800000-$BFFFFF) and hardware
 * ($F00000-$F1FFFF)?  Memory list, expansion boards, resident modules, VBR, MMU properties of the default context. */
#include <stdio.h>
#include <exec/execbase.h>
#include <exec/resident.h>
#include <exec/memory.h>
#include <libraries/configvars.h>
#include <proto/exec.h>
#include <proto/expansion.h>
#include <proto/mmu.h>
#include <mmu/context.h>
#include <mmu/mmutags.h>

extern struct ExecBase *SysBase;
struct Library *MMUBase;
struct ExpansionBase *ExpansionBase;

static ULONG get_vbr(void)
{
	ULONG v;
	__asm__ volatile("movec %%vbr,%0" : "=d"(v));
	return v;
}

int main(void)
{
	struct MemHeader *mh;
	ULONG *rm;
	ULONG a;
	printf("Kickstart %u.%u, AttnFlags $%04X\n", SysBase->LibNode.lib_Version, SysBase->SoftVer, SysBase->AttnFlags);
	printf("Memory:\n");
	for (mh = (struct MemHeader *)SysBase->MemList.lh_Head; mh->mh_Node.ln_Succ; mh = (struct MemHeader *)mh->mh_Node.ln_Succ)
		printf("  %-24s $%08lX-$%08lX attr $%04X\n", mh->mh_Node.ln_Name ? mh->mh_Node.ln_Name : "?",
		       (unsigned long)mh->mh_Lower, (unsigned long)mh->mh_Upper, mh->mh_Attributes);
	ExpansionBase = (struct ExpansionBase *)OpenLibrary("expansion.library", 0);
	if (ExpansionBase) {
		struct ConfigDev *cd = NULL;
		printf("Boards:\n");
		while ((cd = FindConfigDev(cd, -1, -1)))
			printf("  man %u prod %u at $%08lX size $%lX\n", cd->cd_Rom.er_Manufacturer, cd->cd_Rom.er_Product,
			       (unsigned long)cd->cd_BoardAddr, (unsigned long)cd->cd_BoardSize);
		CloseLibrary((struct Library *)ExpansionBase);
	}
	printf("Resident modules outside $F80000-$FFFFFF:\n");
	for (rm = (ULONG *)SysBase->ResModules; rm && *rm; rm++) {
		ULONG r = *rm;
		if (r & 0x80000000UL) { rm = (ULONG *)(r & 0x7FFFFFFFUL); rm--; continue; }
		if (r < 0xF80000UL || r > 0xFFFFFFUL)
			printf("  $%08lX %s\n", (unsigned long)r, ((struct Resident *)r)->rt_IdString ? (char *)((struct Resident *)r)->rt_IdString : "");
	}
	MMUBase = OpenLibrary("mmu.library", 0);
	if (!MMUBase) { printf("no mmu.library\n"); return 0; }
	printf("mmu.library %u.%u, MMU type %d, page size %lu\n", MMUBase->lib_Version, MMUBase->lib_Revision, GetMMUType(),
	       (unsigned long)GetPageSize(DefaultContext()));
	printf("Default context properties (flags), 64 KB steps where they change:\n");
	{
		ULONG prev = 0xFFFFFFFFUL;
		for (a = 0x00000000UL; a < 0x01000000UL; a += 0x10000UL) {
			ULONG p = GetProperties(DefaultContext(), a, TAG_DONE);
			if (p != prev) { printf("  $%08lX: $%08lX\n", (unsigned long)a, (unsigned long)p); prev = p; }
		}
		printf("  ($F00000-$F1FFFF in 4 KB pages:)\n");
		prev = 0xFFFFFFFFUL;
		for (a = 0xF00000UL; a < 0xF20000UL; a += 0x1000UL) {
			ULONG p = GetProperties(DefaultContext(), a, TAG_DONE);
			if (p != prev) { printf("  $%08lX: $%08lX\n", (unsigned long)a, (unsigned long)p); prev = p; }
		}
	}
	CloseLibrary(MMUBase);
	return 0;
}
