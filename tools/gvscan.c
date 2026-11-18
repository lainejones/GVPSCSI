/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Laine Jones
 *
 * gvscan - what each SCSI id answers, and how long it takes: the commands
 * the ROM's scan sends (TEST UNIT READY, INQUIRY, MODE SENSE, READ
 * CAPACITY), through gvpscsi.device's HD_SCSICMD, with the sense data of
 * any CHECK CONDITION. For a slow boot: which id, which command. Reads
 * only.
 *
 *   gvscan [DEVICE=<name>] [LOG=<file>]
 */
#include <exec/types.h>
#include <exec/io.h>
#include <exec/memory.h>
#include <devices/scsidisk.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

static const char ver[] __attribute__((used)) = "$VER: gvscan 1.0 (17.11.2026) GVPSCSI";

static BPTR logfh;

static void out(const char *fmt, ...)
{
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    printf("%s", line);
    fflush(stdout);
    if (logfh) { Write(logfh, line, strlen(line)); }
}

static ULONG ms_now(void)
{
    struct DateStamp ds;
    DateStamp(&ds);
    return (ULONG)ds.ds_Minute * 60000UL + (ULONG)ds.ds_Tick * 20UL;
}

static void scsi(struct IOStdReq *io, const char *what, const UBYTE *cdb, int n, UBYTE *buf, ULONG len)
{
    struct SCSICmd sc;
    UBYTE sense[18];
    ULONG t0, t;
    memset(&sc, 0, sizeof(sc));
    memset(sense, 0, sizeof(sense));
    sc.scsi_Data = (UWORD *)buf;
    sc.scsi_Length = len;
    sc.scsi_Command = (UBYTE *)cdb;
    sc.scsi_CmdLength = n;
    sc.scsi_Flags = SCSIF_READ | SCSIF_AUTOSENSE;
    sc.scsi_SenseData = sense;
    sc.scsi_SenseLength = sizeof(sense);
    io->io_Command = HD_SCSICMD;
    io->io_Data = &sc;
    io->io_Length = sizeof(sc);
    t0 = ms_now();
    DoIO((struct IORequest *)io);
    t = ms_now() - t0;
    out("  %-14s %5lu ms  err %d status %d got %lu", what, (unsigned long)t, io->io_Error,
        sc.scsi_Status, (unsigned long)sc.scsi_Actual);
    if (sc.scsi_Status == 2)
        out("  sense key %x ASC %02x ASCQ %02x (sense bytes %u)", sense[2] & 15, sense[12], sense[13],
            sc.scsi_SenseActual);
    out("\n");
}

int main(void)
{
    LONG args[2] = { 0, 0 };
    struct RDArgs *rda = ReadArgs((STRPTR)"DEVICE/K,LOG/K", args, NULL);
    const char *dev = "gvpscsi.device";
    struct MsgPort *port;
    struct IOStdReq *io;
    UBYTE *buf;
    int id;

    if (!rda) { PrintFault(IoErr(), (STRPTR)"gvscan"); return 20; }
    if (args[0]) dev = (const char *)args[0];
    if (args[1] && (logfh = Open((STRPTR)args[1], MODE_READWRITE))) Seek(logfh, 0, OFFSET_END);
    port = CreateMsgPort();
    io = port ? (struct IOStdReq *)CreateIORequest(port, sizeof(*io)) : NULL;
    buf = AllocMem(256, MEMF_PUBLIC | MEMF_CLEAR);
    if (!io || !buf) { out("gvscan: no memory\n"); return 20; }
    out("gvscan 1.0: %s, LUN 0 of ids 0-6\n", dev);
    for (id = 0; id < 7; id++) {
        static const UBYTE tur[6] = { 0x00, 0, 0, 0, 0, 0 };
        static const UBYTE inq[6] = { 0x12, 0, 0, 0, 36, 0 };
        static const UBYTE ms[6] = { 0x1a, 0, 0x3f, 0, 4, 0 };
        static const UBYTE cap[10] = { 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
        ULONG t0 = ms_now(), t;
        BYTE e = OpenDevice((STRPTR)dev, id, (struct IORequest *)io, 0);
        t = ms_now() - t0;
        if (e) { out("id %d: no unit (open error %d, %lu ms)\n", id, e, (unsigned long)t); continue; }
        out("id %d: open %lu ms\n", id, (unsigned long)t);
        scsi(io, "INQUIRY", inq, 6, buf, 36);
        out("  type %u, \"%.8s %.16s\"\n", buf[0] & 0x1f, buf + 8, buf + 16);
        scsi(io, "TEST UNIT RDY", tur, 6, NULL, 0);
        scsi(io, "MODE SENSE 3F", ms, 6, buf, 4);
        scsi(io, "READ CAPACITY", cap, 10, buf, 8);
        CloseDevice((struct IORequest *)io);
    }
    out("done\n");
    FreeMem(buf, 256);
    DeleteIORequest((struct IORequest *)io);
    DeleteMsgPort(port);
    if (logfh) Close(logfh);
    FreeArgs(rda);
    return 0;
}
