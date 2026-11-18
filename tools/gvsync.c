/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Laine Jones
 *
 * gvsync - synchronous SCSI transfers for one target on gvpscsi.device.
 * The driver starts every target asynchronous; ON asks the target for
 * synchronous transfers (SDTR), OFF asks for asynchronous ones again.
 * Without ON or OFF it shows what is agreed. Lasts until the next reboot.
 *
 * SLOW and FAST set the pace of asynchronous transfers: the driver runs
 * disks at the chip's 4-cycle transfer period (FAST, about twice the data
 * rate) and everything else at its slowest (SLOW). If a drive misreads,
 * try it SLOW: no parity is checked on asynchronous transfers.
 *
 *   gvsync UNIT=<n> [ON|OFF|SLOW|FAST]
 */
#include <exec/types.h>
#include <exec/io.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <stdio.h>

static const char ver[] __attribute__((used)) = "$VER: gvsync 1.1 (18.11.2026) GVPSCSI";

int main(void)
{
    LONG args[5] = { 0, 0, 0, 0, 0 };
    struct RDArgs *rda = ReadArgs((STRPTR)"UNIT/K/N/A,ON/S,OFF/S,SLOW/S,FAST/S", args, NULL);
    struct MsgPort *port;
    struct IOStdReq *io;
    ULONG unit, a, per, off;
    int rc = 0;

    if (!rda) { PrintFault(IoErr(), (STRPTR)"gvsync"); return 20; }
    unit = *(LONG *)args[0];
    port = CreateMsgPort();
    io = port ? (struct IOStdReq *)CreateIORequest(port, sizeof(*io)) : NULL;
    if (!io || OpenDevice((STRPTR)"gvpscsi.device", unit, (struct IORequest *)io, 0)) {
        printf("gvsync: can't open gvpscsi.device unit %lu\n", (unsigned long)unit);
        rc = 20;
    } else {
        io->io_Command = 0x7fe1;
        io->io_Length = args[1] ? 1 : args[2] ? 0 : args[3] ? 3 : args[4] ? 4 : 2;
        if (DoIO((struct IORequest *)io)) {
            printf("gvsync: this gvpscsi.device has no synchronous transfers\n");
            rc = 10;
        } else {
            a = io->io_Actual;
            per = ((a >> 8) & 0xff) * 4;
            off = (a >> 16) & 0xff;
            if (a & 0xff)
                printf("unit %lu: synchronous, period %lu ns (%lu.%lu MB/s at most), offset %lu (register $%02lx)\n",
                       (unsigned long)unit, (unsigned long)per, (unsigned long)(1000 / per),
                       (unsigned long)(10000 / per % 10), (unsigned long)off, (unsigned long)(a & 0xff));
            else
                printf("unit %lu: asynchronous%s\n", (unsigned long)unit,
                       ((a >> 24) & 1) ? " (synchronous was asked for: the target said no, or it failed)" : "");
            {
                static const char *const how[16] = {
                    "", "agreed", "the target did not answer", "the target answered MESSAGE REJECT",
                    "its answer could not be done, rejected",
                    "a parity error: back to asynchronous",
                    "a transfer went wrong: back to asynchronous", "",
                    "failed at the selection", "failed reading the answer",
                    "failed: no command phase after it", "failed: the command did not finish" };
                ULONG r = a >> 28;
                if (r && how[r] && *how[r]) printf("  last request: %s\n", how[r]);
            }
            if (!(a & (1UL << 26))) {
                if (args[3] || args[4]) { printf("  this gvpscsi.device has no SLOW / FAST\n"); rc = 5; }
            } else if (!(a & 0xff))
                printf("  asynchronous pace: %s\n", (a & (1UL << 25)) ? "fast (4 cycles a byte)" : "slow (8 cycles a byte)");
            if (args[1] && !(a & 0xff)) rc = 5;
        }
        CloseDevice((struct IORequest *)io);
    }
    if (io) DeleteIORequest((struct IORequest *)io);
    if (port) DeleteMsgPort(port);
    FreeArgs(rda);
    return rc;
}
