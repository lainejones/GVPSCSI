/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Laine Jones
 *
 * bootnodes - expansion's boot list (eb_MountList) as strap sees it: each
 * node's priority, flags, the DOS device, its handler/seglist/DosType and
 * startup, and its boot block (read through the device): a test aid for
 * the ROM build.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dosextens.h>
#include <dos/filehandler.h>
#include <libraries/expansionbase.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/expansion.h>
#include <stdio.h>

static const char ver[] __attribute__((used)) = "$VER: bootnodes 1.0 (3.11.2026) GVPSCSI";
struct ExpansionBase *ExpansionBase;

static const char *bstr(BPTR b, char *out)
{
    UBYTE *p = (UBYTE *)BADDR(b);
    int n = p ? p[0] : 0, i;
    for (i = 0; i < n && i < 60; i++) out[i] = p[1 + i];
    out[i] = 0;
    return out;
}

int main(void)
{
    struct BootNode *bn;
    char name[64], dev[64];
    int n = 0;

    ExpansionBase = (struct ExpansionBase *)OpenLibrary((STRPTR)"expansion.library", 36);
    if (!ExpansionBase) { printf("no expansion.library\n"); return 20; }
    Forbid();
    for (bn = (struct BootNode *)ExpansionBase->MountList.lh_Head; bn->bn_Node.ln_Succ;
         bn = (struct BootNode *)bn->bn_Node.ln_Succ) {
        struct DeviceNode *dn = (struct DeviceNode *)bn->bn_DeviceNode;
        struct FileSysStartupMsg *fssm;
        ULONG *env;
        n++;
        printf("node %d at $%08lx: pri %d type %d flags $%04x ConfigDev $%08lx\n", n, (unsigned long)bn, bn->bn_Node.ln_Pri,
               bn->bn_Node.ln_Type, bn->bn_Flags, (unsigned long)bn->bn_Node.ln_Name);
        if (!dn) { printf("  no device node\n"); continue; }
        printf("  %s: handler $%08lx seglist $%08lx task $%08lx startup $%08lx\n", bstr(dn->dn_Name, name),
               (unsigned long)dn->dn_Handler, (unsigned long)dn->dn_SegList, (unsigned long)dn->dn_Task,
               (unsigned long)dn->dn_Startup);
        if (dn->dn_Startup <= 0x1000) continue;             /* a handler name/number, not an FSSM */
        fssm = (struct FileSysStartupMsg *)BADDR(dn->dn_Startup);
        env = (ULONG *)BADDR(fssm->fssm_Environ);
        printf("  device \"%s\" unit %lu flags $%lx; environ: tabsize %lu sizeblock %lu surfaces %lu bpt %lu "
               "lowcyl %lu highcyl %lu bufmem $%lx maxxfer $%lx mask $%lx bootpri %ld dostype $%08lx\n",
               bstr(fssm->fssm_Device, dev), (unsigned long)fssm->fssm_Unit, (unsigned long)fssm->fssm_Flags,
               (unsigned long)env[0], (unsigned long)env[1], (unsigned long)env[3], (unsigned long)env[5],
               (unsigned long)env[9], (unsigned long)env[10], (unsigned long)env[13], (unsigned long)env[14],
               (unsigned long)env[15], (long)env[16], (unsigned long)(env[0] >= 16 ? env[17] : 0));
    }
    Permit();
    if (!n) printf("the boot list is empty\n");
    CloseLibrary((struct Library *)ExpansionBase);
    return 0;
}
