/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Laine Jones
 *
 * gvstat - gvpscsi.device's counters since the last call (they start over).
 *
 *   gvstat [UNIT=<n>]
 */
#include <exec/types.h>
#include <exec/io.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <stdio.h>

static const char ver[] __attribute__((used)) = "$VER: gvstat 1.1 (3.11.2026) GVPSCSI";

struct GVStats { ULONG cmds, isr_calls, isr_ours, bsy_spins, waits, bounced, timeouts, romstep, rommounted; };

int main(void)
{
    LONG args[1] = { 0 };
    struct RDArgs *rda = ReadArgs((STRPTR)"UNIT/K/N", args, NULL);
    struct MsgPort *port = CreateMsgPort();
    struct IOStdReq *io = port ? (struct IOStdReq *)CreateIORequest(port, sizeof(*io)) : NULL;
    struct GVStats st = { 0 };
    int rc = 0;

    if (!io || OpenDevice((STRPTR)"gvpscsi.device", args[0] ? *(LONG *)args[0] : 0, (struct IORequest *)io, 0)) {
        printf("gvstat: can't open gvpscsi.device\n");
        rc = 20;
    } else {
        io->io_Command = 0x7ff0;
        io->io_Data = &st;
        io->io_Length = sizeof(st);
        if (DoIO((struct IORequest *)io) || io->io_Actual != sizeof(st))
            printf("gvstat: this gvpscsi.device has no counters (or older ones)\n");
        else
            printf("commands %lu  INT2 calls %lu (ours %lu)  busy polls %lu  waits %lu  bounced %lu  timeouts %lu\n"
                   "ROM mount: step %lu (0 none, 1 entered, 2 buffer, 3 board, 4 expansion, 5 done), %lu partition(s)\n",
                   (unsigned long)st.cmds, (unsigned long)st.isr_calls, (unsigned long)st.isr_ours,
                   (unsigned long)st.bsy_spins, (unsigned long)st.waits, (unsigned long)st.bounced,
                   (unsigned long)st.timeouts, (unsigned long)st.romstep, (unsigned long)st.rommounted);
        CloseDevice((struct IORequest *)io);
    }
    if (io) DeleteIORequest((struct IORequest *)io);
    if (port) DeleteMsgPort(port);
    if (rda) FreeArgs(rda);
    return rc;
}
