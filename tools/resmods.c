/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Laine Jones
 *
 * resmods - the Kickstart's resident modules in init order (priority),
 * to see what is up before strap boots: a test aid for the ROM build.
 */
#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/resident.h>
#include <proto/exec.h>
#include <stdio.h>

static const char ver[] __attribute__((used)) = "$VER: resmods 1.0 (3.11.2026) GVPSCSI";

static void list(ULONG *p, int depth)
{
    for (; *p; p++) {
        if (*p & 0x80000000UL) { if (depth < 4) list((ULONG *)(*p & 0x7fffffffUL), depth + 1); continue; }
        {
            struct Resident *r = (struct Resident *)*p;
            printf("%4d  %-28s v%-3d %s%s\n", r->rt_Pri, r->rt_Name, r->rt_Version,
                   (r->rt_Flags & RTF_COLDSTART) ? "coldstart " : "",
                   (r->rt_Flags & RTF_AFTERDOS) ? "afterdos" : "");
        }
    }
}

int main(void)
{
    list((ULONG *)SysBase->ResModules, 0);
    return 0;
}
