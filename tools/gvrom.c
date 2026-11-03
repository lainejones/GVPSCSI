/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Laine Jones
 *
 * gvrom - what expansion.library saw of the GVP board's ROM: the ConfigDev,
 * the diag vector, the raw words at the ROM window, and the DiagArea copy
 * (if the diag ran). A test aid for the ROM build.
 *
 *   gvrom [WORDS=<n>]
 */
#include <exec/types.h>
#include <libraries/configvars.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/expansion.h>
#include <stdio.h>

static const char ver[] __attribute__((used)) = "$VER: gvrom 1.0 (3.11.2026) GVPSCSI";
struct ExpansionBase *ExpansionBase;

int main(void)
{
    LONG args[1] = { 0 };
    struct RDArgs *rda = ReadArgs((STRPTR)"WORDS/K/N", args, NULL);
    struct ConfigDev *cd = NULL;
    int n = args[0] ? *(LONG *)args[0] : 32, found = 0;

    ExpansionBase = (struct ExpansionBase *)OpenLibrary((STRPTR)"expansion.library", 36);
    if (!ExpansionBase) { printf("no expansion.library\n"); return 20; }
    while ((cd = FindConfigDev(cd, 2017, -1))) {
        volatile UWORD *w = (volatile UWORD *)((UBYTE *)cd->cd_BoardAddr + cd->cd_Rom.er_InitDiagVec);
        struct DiagArea *da = (struct DiagArea *)cd->cd_Rom.er_Reserved0c;
        int i;
        found++;
        printf("GVP product %d at $%08lx (%lu KB), type $%02x flags $%02x, diag vec $%04x, driver $%08lx\n",
               cd->cd_Rom.er_Product, (unsigned long)cd->cd_BoardAddr, (unsigned long)cd->cd_BoardSize >> 10,
               cd->cd_Rom.er_Type, cd->cd_Rom.er_Flags, cd->cd_Rom.er_InitDiagVec, (unsigned long)cd->cd_Driver);
        printf("  cd_Unused: $%08lx $%08lx $%08lx $%08lx\n", (unsigned long)cd->cd_Unused[0],
               (unsigned long)cd->cd_Unused[1], (unsigned long)cd->cd_Unused[2], (unsigned long)cd->cd_Unused[3]);
        if (!(cd->cd_Rom.er_Type & ERTF_DIAGVALID)) { printf("  no diag area\n"); continue; }
        printf("  words at the diag vector:");
        for (i = 0; i < n; i++) printf("%s%04x", (i & 7) ? " " : "\n    ", w[i]);
        printf("\n  DiagArea copy (er_Reserved0c): $%08lx\n", (unsigned long)da);
        if (da && TypeOfMem(da)) {
            printf("    da_Config $%02x da_Flags $%02x da_Size %u DiagPoint $%04x BootPoint $%04x Name $%04x\n",
                   da->da_Config, da->da_Flags, da->da_Size, da->da_DiagPoint, da->da_BootPoint, da->da_Name);
            if (da->da_Name && da->da_Name < da->da_Size) printf("    name: \"%s\"\n", (char *)da + da->da_Name);
        }
    }
    if (!found) printf("no GVP board\n");
    CloseLibrary((struct Library *)ExpansionBase);
    if (rda) FreeArgs(rda);
    return 0;
}
