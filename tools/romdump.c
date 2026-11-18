/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Laine Jones
 *
 * romdump - the GVP board's 16 KB ROM as the Amiga reads it (one ROM byte
 * in the high byte of each word of the ROM window), to a file, and how far
 * the ROM's diag code got (cd_Unused[0]: 1 entered, 2 loaded, 3 ROMTag,
 * 4 device made, 5 mounted). Compare the file with out/gvpscsi.rom.
 *
 *   romdump TO=<file>
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <libraries/configvars.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/expansion.h>
#include <stdio.h>

static const char ver[] __attribute__((used)) = "$VER: romdump 1.0 (18.11.2026) GVPSCSI";
struct ExpansionBase *ExpansionBase;

int main(void)
{
    LONG args[1] = { 0 };
    struct RDArgs *rda = ReadArgs((STRPTR)"TO/A", args, NULL);
    struct ConfigDev *cd = NULL;
    UBYTE *buf;
    BPTR fh;
    int i;

    if (!rda) { PrintFault(IoErr(), (STRPTR)"romdump"); return 20; }
    ExpansionBase = (struct ExpansionBase *)OpenLibrary((STRPTR)"expansion.library", 36);
    if (!ExpansionBase) { printf("no expansion.library\n"); return 20; }
    while ((cd = FindConfigDev(cd, -1, -1)))        /* every board, as expansion configured it */
        printf("board $%08lx size $%lx: maker %u product %u type $%02x flags $%02x diag $%04x serial $%08lx\n",
               (ULONG)cd->cd_BoardAddr, cd->cd_BoardSize, cd->cd_Rom.er_Manufacturer, cd->cd_Rom.er_Product,
               cd->cd_Rom.er_Type, cd->cd_Flags, cd->cd_Rom.er_InitDiagVec, cd->cd_Rom.er_SerialNumber);
    while ((cd = FindConfigDev(cd, 2017, -1)))
        if (cd->cd_Rom.er_InitDiagVec) break;
    if (!cd) { printf("no GVP board with a ROM\n"); return 20; }
    printf("board $%08lx product %u, diag vector $%04x, cd_Unused %lu $%08lx $%08lx $%08lx\n",
           (ULONG)cd->cd_BoardAddr, cd->cd_Rom.er_Product, cd->cd_Rom.er_InitDiagVec,
           cd->cd_Unused[0], cd->cd_Unused[1], cd->cd_Unused[2], cd->cd_Unused[3]);
    buf = AllocMem(16384, MEMF_PUBLIC);
    if (!buf) return 20;
    {
        volatile UWORD *w = (volatile UWORD *)((UBYTE *)cd->cd_BoardAddr + cd->cd_Rom.er_InitDiagVec);
        for (i = 0; i < 16384; i++) buf[i] = (UBYTE)(w[i] >> 8);
    }
    if ((fh = Open((STRPTR)args[0], MODE_NEWFILE))) {
        Write(fh, buf, 16384);
        Close(fh);
        printf("16384 bytes to %s\n", (char *)args[0]);
    }
    FreeMem(buf, 16384);
    CloseLibrary((struct Library *)ExpansionBase);
    FreeArgs(rda);
    return 0;
}
