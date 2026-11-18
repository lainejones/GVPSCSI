/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Laine Jones
 *
 * shortxfer - short transfers through gvpscsi.device: INQUIRY and MODE SENSE
 * asking for more than the target sends, interleaved with disk reads on
 * unit 0. Reads only.
 */
#include <exec/types.h>
#include <exec/io.h>
#include <exec/memory.h>
#include <devices/scsidisk.h>
#include <proto/exec.h>
#include <stdio.h>
#include <string.h>

static int cmd(struct IOStdReq *io, UBYTE *cdb, int n, UBYTE *buf, ULONG len, ULONG *act, UBYTE *status)
{
    struct SCSICmd sc;
    UBYTE sense[18];
    memset(&sc, 0, sizeof(sc));
    sc.scsi_Data = (UWORD *)buf; sc.scsi_Length = len;
    sc.scsi_Command = cdb; sc.scsi_CmdLength = n;
    sc.scsi_Flags = SCSIF_READ | SCSIF_AUTOSENSE;
    sc.scsi_SenseData = sense; sc.scsi_SenseLength = 18;
    io->io_Command = HD_SCSICMD; io->io_Data = &sc; io->io_Length = sizeof(sc);
    DoIO((struct IORequest *)io);
    *act = sc.scsi_Actual; *status = sc.scsi_Status;
    return io->io_Error;
}

int main(void)
{
    struct MsgPort *p = CreateMsgPort();
    struct IOStdReq *io = (struct IOStdReq *)CreateIORequest(p, sizeof(*io));
    UBYTE *buf = AllocMem(65536, MEMF_PUBLIC);
    int i, bad = 0;
    if (OpenDevice((STRPTR)"gvpscsi.device", 0, (struct IORequest *)io, 0)) { printf("no device\n"); return 20; }
    for (i = 0; i < 50; i++) {
        UBYTE inq[6] = { 0x12, 0, 0, 0, 255, 0 }, ms[6] = { 0x1a, 0, 0x3f, 0, 255, 0 };
        UBYTE rd[10] = { 0x28, 0, 0, 0, 0, (UBYTE)i, 0, 0, 8, 0 };
        ULONG a; UBYTE s; int e;
        e = cmd(io, inq, 6, buf, 255, &a, &s);
        if (i < 2 || e || s) printf("INQUIRY 255: err %d status %d got %lu\n", e, s, (unsigned long)a);
        if (e || s || a < 36) bad++;
        e = cmd(io, ms, 6, buf, 255, &a, &s);
        if (i < 2 || e || s) printf("MODE SENSE 255: err %d status %d got %lu\n", e, s, (unsigned long)a);
        if (e || s) bad++;
        e = cmd(io, rd, 10, buf, 4096, &a, &s);
        if (i < 2 || e || s || a != 4096) printf("READ(10) 8: err %d status %d got %lu\n", e, s, (unsigned long)a);
        if (e || s || a != 4096) bad++;
    }
    printf("150 commands, %d bad\n", bad);
    CloseDevice((struct IORequest *)io);
    return bad ? 10 : 0;
}
