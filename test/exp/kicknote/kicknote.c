/* kicknote - try the ROM's "CD0 again after the restart" note outside the ROM.
 * kicknote LEAVE   leave the note (same code as dev/gvp.c cdnote_leave)
 * kicknote CHECK   say whether the note is there, and the kick pointers
 * kicknote REBOOT  ColdReboot
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/execbase.h>
#include <exec/resident.h>
#include <proto/exec.h>
#include <libraries/expansionbase.h>
#include <libraries/configvars.h>
#include <dos/filehandler.h>
#include <graphics/gfxbase.h>
#include <stdio.h>
#include <string.h>

#ifndef MEMF_KICK
#define MEMF_KICK (1L<<11)
#endif
#ifndef MEMF_REVERSE
#define MEMF_REVERSE (1L<<18)
#endif

struct CdNote { struct MemList ml; struct Resident rt; ULONG tags[2]; char name[12]; };
static const char cdnote_name[] = "gvpscsi.cd0";
extern struct ExecBase *SysBase;

static void leave(void)
{
    struct CdNote *n = AllocMem(sizeof(*n), MEMF_KICK | MEMF_REVERSE | MEMF_CLEAR);
    int k;
    if (!n) { printf("no memory\n"); return; }
    for (k = 0; k < (int)sizeof(cdnote_name); k++) n->name[k] = cdnote_name[k];
    n->ml.ml_NumEntries = 1; n->ml.ml_ME[0].me_Addr = n; n->ml.ml_ME[0].me_Length = sizeof(*n);
    n->rt.rt_MatchWord = RTC_MATCHWORD; n->rt.rt_MatchTag = &n->rt; n->rt.rt_EndSkip = &n->rt + 1;
    n->rt.rt_Name = n->name; n->rt.rt_IdString = n->name;
    n->tags[0] = (ULONG)&n->rt;
    Forbid();
    n->ml.ml_Node.ln_Succ = SysBase->KickMemPtr;
    if (SysBase->KickTagPtr) n->tags[1] = (ULONG)SysBase->KickTagPtr | 0x80000000UL;
    SysBase->KickMemPtr = n; SysBase->KickTagPtr = n->tags;
    SysBase->KickCheckSum = (APTR)SumKickData();
    Permit();
    printf("note left at %08lx\n", (ULONG)n);
}

/* Store what the Kickstart 3.2 boot menu (bootmenu 47.12) stores when a boot
 * device is picked: its own kick tag with a one-entry device list. The ROM's
 * bootmenu then applies it on the next start, as after a click on Boot. */
static void fakemenu(const char *dev)
{
    static const char want[] = "Amiga Early Startup Control";
    struct GfxBase *gfx = (struct GfxBase *)OpenLibrary((STRPTR)"graphics.library", 39);
    struct Library *eb = OpenLibrary((STRPTR)"expansion.library", 39);
    UBYTE *b = AllocMem(120, MEMF_CHIP | MEMF_CLEAR | MEMF_REVERSE);
    UBYTE *e = AllocMem(120, MEMF_CHIP | MEMF_CLEAR | MEMF_REVERSE), *en, *p;
    struct Resident *rt; ULONG *tags; struct MemList *ml; struct MinList *l;
    UBYTE rev, lvl = 0;
    if (!gfx || !eb || !b || !e) { printf("fakemenu: no memory/library\n"); return; }
    for (p = (UBYTE *)0xF80000; p < (UBYTE *)0xFFFFE0; p += 2)
        if (p[0] == 'A' && !memcmp(p, want, sizeof(want))) break;
    if (p >= (UBYTE *)0xFFFFE0) { printf("fakemenu: no bootmenu in this ROM\n"); return; }
    rt = (struct Resident *)(b + 8); tags = (ULONG *)(b + 34); ml = (struct MemList *)(b + 42);
    l = (struct MinList *)(b + 74); en = e + 8;
    rt->rt_MatchWord = RTC_MATCHWORD; rt->rt_MatchTag = rt; rt->rt_EndSkip = b + 42;
    rt->rt_Pri = -50; rt->rt_Name = (char *)p;
    ml->ml_Node.ln_Type = NT_KICKMEM; ml->ml_NumEntries = 2;
    ml->ml_ME[0].me_Addr = b; ml->ml_ME[0].me_Length = 120;
    ml->ml_ME[1].me_Addr = e; ml->ml_ME[1].me_Length = 120;
    l->mlh_Head = (struct MinNode *)en; l->mlh_Tail = 0; l->mlh_TailPred = (struct MinNode *)en;
    *(APTR *)en = &l->mlh_Tail; *(APTR *)(en + 4) = l;
    en[9] = 1; *(APTR *)(en + 10) = en + 46; strcpy((char *)en + 14, dev); strcpy((char *)en + 46, dev);
    *(APTR *)(b + 86) = en;
    *(ULONG *)(b + 90) = (gfx->DisplayFlags & 1) ? 0 : 1;
    rev = gfx->ChipRevBits0;
    if (rev & 1) { lvl = 1; if (rev & 2) { lvl = 2; if (rev & 16) lvl = 3; } }
    *(ULONG *)(b + 94) = (lvl == 2) ? 1 : 2;
    b[102] = (((UBYTE *)eb)[34] & 8) ? 0 : 1;
    *(ULONG *)(b + 104) = 1;
    tags[0] = (ULONG)rt;
    Forbid();
    ml->ml_Node.ln_Succ = SysBase->KickMemPtr;
    if (SysBase->KickTagPtr) tags[1] = (ULONG)SysBase->KickTagPtr | 0x80000000UL;
    SysBase->KickMemPtr = ml; SysBase->KickTagPtr = tags;
    SysBase->KickCheckSum = (APTR)SumKickData();
    Permit();
    printf("fakemenu: choice %s stored at %08lx\n", dev, (ULONG)b);
}

static void mounts(void)
{
    struct ExpansionBase *eb = (struct ExpansionBase *)OpenLibrary((STRPTR)"expansion.library", 37);
    struct BootNode *bn;
    if (!eb) return;
    Forbid();
    for (bn = (struct BootNode *)eb->MountList.lh_Head; bn->bn_Node.ln_Succ; bn = (struct BootNode *)bn->bn_Node.ln_Succ) {
        struct DeviceNode *dn = (struct DeviceNode *)bn->bn_DeviceNode;
        UBYTE *nm = dn ? (UBYTE *)((ULONG)dn->dn_Name << 2) : (UBYTE *)"\0";
        printf("  bootnode type %d pri %d %.*s handler %08lx\n", bn->bn_Node.ln_Type, bn->bn_Node.ln_Pri,
            nm[0], nm + 1, dn ? (ULONG)dn->dn_Handler : 0);
    }
    Permit();
}

int main(int argc, char **argv)
{
    if (argc > 2 && !strcmp(argv[1], "FAKEMENU")) { fakemenu(argv[2]); return 0; }
    if (argc > 1 && !strcmp(argv[1], "LEAVE")) leave();
    else if (argc > 1 && !strcmp(argv[1], "REBOOT")) ColdReboot();
    else {
        struct Resident *rt = FindResident((STRPTR)cdnote_name);
        struct Resident *bm = FindResident((STRPTR)"Amiga Early Startup Control");
        printf("note %08lx bootmenu %08lx KickMemPtr %08lx KickTagPtr %08lx sum %08lx\n",
            (ULONG)rt, (ULONG)bm, (ULONG)SysBase->KickMemPtr, (ULONG)SysBase->KickTagPtr, (ULONG)SysBase->KickCheckSum);
        mounts();
    }
    return 0;
}
