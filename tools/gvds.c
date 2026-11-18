/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Laine Jones
 *
 * gvds - reads as PFS3's direct-SCSI mode (PDS dostypes) does: READ(10)
 * through HD_SCSICMD, into fast and chip RAM, compared with CMD_READ of the
 * same blocks; then a sweep of READ(10)s. Each failure is printed with the
 * driver's record of it (CSR, the chip's phase). Reads only.
 *
 *   gvds [UNIT=<n>] [BLOCK=<n>] [COUNT=<n>] [SWEEP=<blocks>] [LOG=<file>]
 */
#include <exec/types.h>
#include <exec/io.h>
#include <exec/memory.h>
#include <devices/scsidisk.h>
#include <devices/trackdisk.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

static const char ver[] __attribute__((used)) = "$VER: gvds 1.1 (17.11.2026) GVPSCSI";

struct GVStats { ULONG cmds, isr_calls, isr_ours, bsy_spins, waits, bounced, timeouts, romstep, rommounted,
                 romnode_type, romnode_name, romnode_addr, open1_type, open1_name, scan_nodes, scan_startup, scan_dev,
                 romfs, fast, fast_fb,
                 fb_csr, fails, fail_csr, fail_cdb0, fail_cdb1, fail_len, fail_got, fail_data, parity, aborts, handst; };

static STRPTR logname;
static struct IOStdReq *io;

static void out(const char *fmt, ...)
{
    char line[300];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    printf("%s", line);
    fflush(stdout);
    if (logname) {                      /* open, append, close: a hang still leaves the lines on disk */
        BPTR fh = Open(logname, MODE_READWRITE);
        if (fh) { Seek(fh, 0, OFFSET_END); Write(fh, line, strlen(line)); Close(fh); }
    }
}

/* the driver's counters (they start over): what it saw of the last failure */
static void drvstat(void)
{
    struct GVStats st;
    memset(&st, 0, sizeof(st));
    io->io_Command = 0x7ff0;
    io->io_Data = &st;
    io->io_Length = sizeof(st);
    if (DoIO((struct IORequest *)io) || io->io_Actual != sizeof(st)) { out("    (driver has no failure record)\n"); return; }
    out("    driver: cmds %lu fast %lu, handed back %lu", st.cmds, st.fast, st.fast_fb);
    if (st.fast_fb) out(" (CSR $%02lx phase $%02lx status $%02lx)", st.fb_csr & 0xff, (st.fb_csr >> 8) & 0xff, (st.fb_csr >> 16) & 0xff);
    out(", timeouts %lu, failed %lu, parity %lu, ABORTs %lu, status by hand %lu\n", st.timeouts, st.fails, st.parity, st.aborts, st.handst);
    if (st.fails)
        out("    last failure: CSR $%02lx phase $%02lx resumes %lu drained %luK, CDB %08lx %08lx, len %lu moved %lu buf $%08lx\n",
            st.fail_csr & 0xff, (st.fail_csr >> 8) & 0xff, (st.fail_csr >> 16) & 0xff, st.fail_csr >> 24,
            st.fail_cdb0, st.fail_cdb1, st.fail_len, st.fail_got, st.fail_data);
}

/* READ(10) as PFS3 sends it: 0 = fine */
static int ds_read(ULONG blk, ULONG n, UBYTE *buf, int quiet)
{
    struct SCSICmd sc;
    UBYTE cdb[10], sense[18];
    memset(&sc, 0, sizeof(sc));
    memset(sense, 0, sizeof(sense));
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x28;
    cdb[2] = blk >> 24; cdb[3] = blk >> 16; cdb[4] = blk >> 8; cdb[5] = blk;
    cdb[7] = n >> 8; cdb[8] = n;
    sc.scsi_Data = (UWORD *)buf;
    sc.scsi_Length = n * 512;
    sc.scsi_Command = cdb;
    sc.scsi_CmdLength = 10;
    sc.scsi_Flags = SCSIF_READ | SCSIF_AUTOSENSE;
    sc.scsi_SenseData = sense;
    sc.scsi_SenseLength = sizeof(sense);
    io->io_Command = HD_SCSICMD;
    io->io_Data = &sc;
    io->io_Length = sizeof(sc);
    DoIO((struct IORequest *)io);
    if (io->io_Error || sc.scsi_Status || sc.scsi_Actual != n * 512) {
        out("  READ(10) %lu+%lu buf $%08lx: err %d status %d got %lu", blk, n, (ULONG)buf, io->io_Error,
            sc.scsi_Status, sc.scsi_Actual);
        if (sc.scsi_SenseActual)
            out(" sense key %x ASC %02x ASCQ %02x", sense[2] & 15, sense[12], sense[13]);
        out("\n");
        drvstat();
        return 1;
    }
    if (!quiet) out("  READ(10) %lu+%lu buf $%08lx: ok\n", blk, n, (ULONG)buf);
    return 0;
}

static int td_read(ULONG blk, ULONG n, UBYTE *buf)
{
    io->io_Command = CMD_READ;
    io->io_Data = buf;
    io->io_Length = n * 512;
    io->io_Offset = blk * 512;
    DoIO((struct IORequest *)io);
    out("  CMD_READ %lu+%lu buf $%08lx: err %d got %lu\n", blk, n, (ULONG)buf, io->io_Error, io->io_Actual);
    if (io->io_Error) drvstat();
    return io->io_Error;
}

int main(void)
{
    LONG args[5] = { 0 };
    struct RDArgs *rda = ReadArgs((STRPTR)"UNIT/K/N,BLOCK/K/N,COUNT/K/N,SWEEP/K/N,LOG/K", args, NULL);
    struct MsgPort *port;
    ULONG unit, blk, cnt, sweep, b, fails = 0, t0;
    UBYTE *fast, *chip, *ref;
    int i;
    struct DateStamp ds;

    if (!rda) { PrintFault(IoErr(), (STRPTR)"gvds"); return 20; }
    unit = args[0] ? *(LONG *)args[0] : 0;
    blk = args[1] ? *(LONG *)args[1] : 81370;
    cnt = args[2] ? *(LONG *)args[2] : 7;
    sweep = args[3] ? *(LONG *)args[3] : 200000;
    if (cnt < 1 || cnt > 128) cnt = 7;
    logname = (STRPTR)args[4];
    port = CreateMsgPort();
    io = port ? (struct IOStdReq *)CreateIORequest(port, sizeof(*io)) : NULL;
    fast = AllocMem(65536, MEMF_PUBLIC | MEMF_CLEAR);       /* fast RAM first, if there is any */
    chip = AllocMem(65536, MEMF_CHIP | MEMF_CLEAR);
    ref = AllocMem(65536, MEMF_PUBLIC | MEMF_CLEAR);
    if (!io || !fast || !chip || !ref) { out("gvds: no memory\n"); return 20; }
    if (OpenDevice((STRPTR)"gvpscsi.device", unit, (struct IORequest *)io, 0)) { out("gvds: can't open unit %lu\n", unit); return 20; }
    DateStamp(&ds);
    out("\ngvds 1.1: unit %lu, %lu+%lu, sweep %lu blocks (min %ld tick %ld)\n", unit, blk, cnt, sweep, ds.ds_Minute, ds.ds_Tick);
    drvstat();                                              /* start the counters over */

    out("PFS3's read, fast then chip RAM:\n");
    ds_read(blk, cnt, fast, 0);
    ds_read(blk, cnt, chip, 0);
    out("the same blocks the ordinary way:\n");
    td_read(blk, cnt, ref);
    out("  data: fast %s, chip %s the CMD_READ\n", memcmp(fast, ref, cnt * 512) ? "DIFFERS from" : "same as",
        memcmp(chip, ref, cnt * 512) ? "DIFFERS from" : "same as");
    out("one block at a time, and the 8-block pieces around it:\n");
    for (i = 0; i < (int)cnt; i++) ds_read(blk + i, 1, fast, 1);
    ds_read(blk & ~7UL, 8, fast, 0);
    ds_read((blk & ~7UL) + 8, 8, fast, 0);
    ds_read(blk, cnt, fast + 2, 0);                         /* a buffer at +2, as an AllocVec gives */

    out("sweep: READ(10) of 128 blocks, 0 to %lu\n", sweep);
    DateStamp(&ds);
    t0 = ds.ds_Minute * 3000 + ds.ds_Tick;
    for (b = 0; b < sweep && fails < 10; b += 128) {
        ULONG r0, r1;
        if (SetSignal(0, SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C) { out("  ^C at %lu\n", b); break; }
        if (!(b & 16383)) {
            DateStamp(&ds);
            out("  at block %lu, %lu s\n", b, (ds.ds_Minute * 3000 + ds.ds_Tick - t0) / 50);
        }
        DateStamp(&ds);
        r0 = ds.ds_Minute * 3000 + ds.ds_Tick;
        if (ds_read(b, 128, fast, 1)) fails++;
        DateStamp(&ds);
        r1 = ds.ds_Minute * 3000 + ds.ds_Tick;
        if (r1 - r0 > 100) { out("  %lu+128 took %lu s\n", b, (r1 - r0) / 50); drvstat(); }
    }
    DateStamp(&ds);
    out("sweep done to %lu: %lu failure(s), %lu s\n", b, fails, (ds.ds_Minute * 3000 + ds.ds_Tick - t0) / 50);
    drvstat();
    CloseDevice((struct IORequest *)io);
    FreeMem(fast, 65536); FreeMem(chip, 65536); FreeMem(ref, 65536);
    DeleteIORequest((struct IORequest *)io);
    DeleteMsgPort(port);
    FreeArgs(rda);
    return 0;
}
