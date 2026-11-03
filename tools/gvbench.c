/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Laine Jones
 *
 * gvbench - how fast a disk driver moves data, and how much of the CPU the
 * rest of the system still gets while it does.
 *
 *   gvbench [DEVICE=<name>] UNIT=<n> [SECONDS=<n>] [WRITE=<first>,<count>]
 *           [FILES=<dir>] [CHIP] [ODD] [SIZE=<bytes>] [LOG=<file>]
 *
 *   Reads (and with WRITE, raw writes inside blocks first..first+count-1 -
 *   their old contents are saved and written back) at several request
 *   sizes, SECONDS each (default 3). FILES=<dir> also times DOS: one 4 MB
 *   file written and read back in 64 KB calls, then 200 files of 4 KB
 *   created, read and deleted. CHIP puts the buffer in chip RAM; ODD puts
 *   it at an odd address (a DMA driver's slow path). LOG=<file> appends
 *   everything printed to that file, under a line with the date and the
 *   driver's version, so runs under different drivers end up side by side.
 *
 *   "CPU free" is what a task at the lowest priority gets done during the
 *   test, against what it gets with the machine idle: a driver that waits
 *   for its interrupt leaves most of it, one that polls the bus takes it.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <devices/trackdisk.h>
#include <devices/timer.h>
#include <devices/scsidisk.h>
#include <dos/dos.h>
#include <dos/datetime.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/timer.h>
#include <clib/alib_protos.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>

/* everything printed also goes to the LOG= file */
static BPTR logfh;
static void pr(const char *fmt, ...)
{
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsprintf(line, fmt, ap);
    va_end(ap);
    fputs(line, stdout);
    if (logfh) Write(logfh, line, strlen(line));
}
#define printf pr

static const char ver[] __attribute__((used)) = "$VER: gvbench 1.1 (3.11.2026) GVPSCSI";

struct Device *TimerBase;
static struct timerequest *treq;
static ULONG efreq;

static volatile ULONG spins;
static volatile UBYTE spin_stop;

/* the lowest-priority task: counts while nothing else wants the CPU */
static void spinner(void)
{
    while (!spin_stop) spins++;
    spin_stop = 2;
}

/* milliseconds, from the E clock */
static ULONG now(void)
{
    struct EClockVal ev;
    ReadEClock(&ev);
    return (ULONG)((((unsigned long long)ev.ev_hi << 32) | ev.ev_lo) * 1000ULL / efreq);
}

static void sleep_s(ULONG s)
{
    treq->tr_node.io_Command = TR_ADDREQUEST;
    treq->tr_time.tv_secs = s;
    treq->tr_time.tv_micro = 0;
    DoIO((struct IORequest *)treq);
}

static ULONG idle_rate;             /* spins per second with nothing going on */

/* per second, for counts */
static ULONG per_s(ULONG n, ULONG ms) { if (!ms) ms = 1; return (ULONG)((unsigned long long)n * 1000ULL / ms); }

/* bytes in ms milliseconds -> KB/s */
static ULONG kbs(unsigned long long bytes, ULONG ms) { if (!ms) ms = 1; return (ULONG)(bytes * 1000ULL / 1024ULL / ms); }

/* percent of the idle rate the spinner reached in ms milliseconds */
static ULONG cpu_free(ULONG s0, ULONG ms)
{
    ULONG r = per_s(spins - s0, ms);
    r = (ULONG)((unsigned long long)r * 100ULL / idle_rate);
    return r > 100 ? 100 : r;
}

static struct IOStdReq *io;
static ULONG blocks, bsize;

static LONG xfer(UWORD cmd, ULONG blk, ULONG len, UBYTE *buf)
{
    io->io_Command = cmd;
    io->io_Offset = blk * bsize;    /* the test areas stay in the first 4 GB */
    io->io_Length = len;
    io->io_Data = buf;
    return DoIO((struct IORequest *)io);
}

/* requests of len bytes for secs, one after another from block first on,
 * wrapping inside count blocks. KB/s, or -1 on an error. */
static LONG run(UWORD cmd, ULONG first, ULONG count, ULONG len, UBYTE *buf, ULONG secs, ULONG *freep)
{
    ULONG nb = len / bsize, b = 0, s0 = spins, t0 = now(), t;
    unsigned long long bytes = 0;
    do {
        if (b + nb > count) b = 0;
        if (xfer(cmd, first + b, len, buf)) return -1;
        b += nb;
        bytes += len;
        t = now() - t0;
    } while (t < secs * 1000);
    *freep = cpu_free(s0, t);
    return (LONG)kbs(bytes, t);
}

static void files(const char *dir, UBYTE *buf)
{
    char name[256];
    char base[200];
    BPTR fh;
    ULONG i, s0, t0, t;
    const ULONG big = 4UL << 20, chunk = 65536, small = 4096, nsmall = 200;

    for (i = 0; i < chunk; i++) buf[i] = (UBYTE)(i * 7);
    /* dir + "/" unless it ends in ':' or '/' ("GV1:/x" would be the parent) */
    i = strlen(dir);
    sprintf(base, "%s%s", dir, i && (dir[i - 1] == ':' || dir[i - 1] == '/') ? "" : "/");
    sprintf(name, "%sgvbench.big", base);
    s0 = spins; t0 = now();
    if (!(fh = Open((STRPTR)name, MODE_NEWFILE))) { printf("  can't create %s\n", name); return; }
    for (i = 0; i < big; i += chunk) if (Write(fh, buf, chunk) != (LONG)chunk) break;
    Close(fh);
    t = now() - t0;
    printf("  file write 4 MB      %7lu KB/s     CPU free %3lu%%\n", (unsigned long)kbs(big, t), (unsigned long)cpu_free(s0, t));
    s0 = spins; t0 = now();
    if ((fh = Open((STRPTR)name, MODE_OLDFILE))) {
        while (Read(fh, buf, chunk) == (LONG)chunk) ;
        Close(fh);
    }
    t = now() - t0;
    printf("  file read 4 MB       %7lu KB/s     CPU free %3lu%%\n", (unsigned long)kbs(big, t), (unsigned long)cpu_free(s0, t));
    DeleteFile((STRPTR)name);

    s0 = spins; t0 = now();
    for (i = 0; i < nsmall; i++) {
        sprintf(name, "%sgvb%03lu", base, (unsigned long)i);
        if ((fh = Open((STRPTR)name, MODE_NEWFILE))) { Write(fh, buf, small); Close(fh); }
    }
    t = now() - t0;
    printf("  create %lu x 4 KB    %7lu files/s  CPU free %3lu%%\n", (unsigned long)nsmall,
           (unsigned long)per_s(nsmall, t), (unsigned long)cpu_free(s0, t));
    s0 = spins; t0 = now();
    for (i = 0; i < nsmall; i++) {
        sprintf(name, "%sgvb%03lu", base, (unsigned long)i);
        if ((fh = Open((STRPTR)name, MODE_OLDFILE))) { Read(fh, buf, small); Close(fh); }
    }
    t = now() - t0;
    printf("  read   %lu x 4 KB    %7lu files/s  CPU free %3lu%%\n", (unsigned long)nsmall,
           (unsigned long)per_s(nsmall, t), (unsigned long)cpu_free(s0, t));
    s0 = spins; t0 = now();
    for (i = 0; i < nsmall; i++) {
        sprintf(name, "%sgvb%03lu", base, (unsigned long)i);
        DeleteFile((STRPTR)name);
    }
    t = now() - t0;
    printf("  delete %lu files      %7lu files/s  CPU free %3lu%%\n", (unsigned long)nsmall,
           (unsigned long)per_s(nsmall, t), (unsigned long)cpu_free(s0, t));
}

int main(void)
{
    LONG args[9] = { 0 };
    struct RDArgs *rda = ReadArgs((STRPTR)"DEVICE/K,UNIT/A/K/N,SECONDS/K/N,WRITE/K,FILES/K,CHIP/S,ODD/S,SIZE/K/N,LOG/K", args, NULL);
    const char *dev = args[0] ? (const char *)args[0] : "gvpscsi.device";
    static const ULONG sizes[] = { 512, 4096, 16384, 65536, 262144, 0 };
    ULONG secs, wfirst = 0, wcount = 0, i, maxlen = 262144, fr;
    struct MsgPort *port, *tport;
    UBYTE *mem, *buf, *save = NULL;
    struct DriveGeometry dg;
    LONG kb;
    int rc = 0;

    if (!rda) { printf("gvbench [DEVICE=<name>] UNIT=<n> [SECONDS=<n>] [WRITE=<first>,<count>] [FILES=<dir>] [CHIP] [ODD]\n"); return 20; }
    secs = args[2] ? *(LONG *)args[2] : 3;
    if (args[3]) {
        char *p = (char *)args[3];
        wfirst = strtoul(p, &p, 10);
        if (*p == ',') wcount = strtoul(p + 1, NULL, 10);
        if (!wcount) { printf("gvbench: WRITE=<first>,<count>\n"); FreeArgs(rda); return 20; }
    }
    port = CreateMsgPort();
    tport = CreateMsgPort();
    io = (struct IOStdReq *)CreateIORequest(port, sizeof(*io));
    treq = (struct timerequest *)CreateIORequest(tport, sizeof(*treq));
    if (!io || !treq || OpenDevice((STRPTR)"timer.device", UNIT_VBLANK, (struct IORequest *)treq, 0)) {
        printf("gvbench: no timer\n"); FreeArgs(rda); return 20;
    }
    TimerBase = treq->tr_node.io_Device;
    {
        struct EClockVal ev;
        efreq = ReadEClock(&ev);
    }
    if (OpenDevice((STRPTR)dev, *(LONG *)args[1], (struct IORequest *)io, 0)) {
        printf("gvbench: can't open %s unit %ld\n", dev, (long)*(LONG *)args[1]);
        rc = 20; goto out_t;
    }
    if (args[8]) {
        struct DateTime dt;
        char day[LEN_DATSTRING], date[LEN_DATSTRING], tm[LEN_DATSTRING], idl[80];
        const char *id = (const char *)io->io_Device->dd_Library.lib_IdString;
        ULONG k;
        if (!(logfh = Open((STRPTR)args[8], MODE_READWRITE))) { printf("gvbench: can't open the log %s\n", (char *)args[8]); rc = 20; goto out_d; }
        Seek(logfh, 0, OFFSET_END);
        memset(&dt, 0, sizeof(dt));
        DateStamp(&dt.dat_Stamp);
        dt.dat_Format = FORMAT_DOS;
        dt.dat_StrDay = day; dt.dat_StrDate = date; dt.dat_StrTime = tm;
        DateToStr(&dt);
        for (k = 0; id && id[k] && id[k] != 13 && id[k] != 10 && k < sizeof(idl) - 1; k++) idl[k] = id[k];
        idl[k] = 0;
        printf("\n==== %s %s %s: %s ====\n", day, date, tm, idl);
    }
    io->io_Command = TD_GETGEOMETRY;
    io->io_Data = &dg;
    io->io_Length = sizeof(dg);
    if (!DoIO((struct IORequest *)io) && dg.dg_SectorSize) {
        blocks = dg.dg_TotalSectors;
        bsize = dg.dg_SectorSize;
    } else {
        /* no TD_GETGEOMETRY (GVP's own 4.15 has none): READ CAPACITY */
        static UBYTE cdb[10] = { 0x25 }, cap[8];
        struct SCSICmd sc;
        memset(&sc, 0, sizeof(sc));
        sc.scsi_Data = (UWORD *)cap;
        sc.scsi_Length = 8;
        sc.scsi_Command = cdb;
        sc.scsi_CmdLength = 10;
        sc.scsi_Flags = SCSIF_READ;
        io->io_Command = HD_SCSICMD;
        io->io_Data = &sc;
        io->io_Length = sizeof(sc);
        if (DoIO((struct IORequest *)io) || sc.scsi_Status) { printf("gvbench: no geometry, no capacity\n"); rc = 20; goto out_d; }
        blocks = ((ULONG)cap[0] << 24 | (ULONG)cap[1] << 16 | (ULONG)cap[2] << 8 | cap[3]) + 1;
        bsize = (ULONG)cap[4] << 24 | (ULONG)cap[5] << 16 | (ULONG)cap[6] << 8 | cap[7];
        printf("gvbench: (no TD_GETGEOMETRY in this driver: size from READ CAPACITY)\n");
    }
    mem = AllocMem(maxlen + 4, (args[5] ? MEMF_CHIP : MEMF_ANY) | MEMF_PUBLIC);
    if (!mem) { printf("gvbench: no memory\n"); rc = 20; goto out_d; }
    buf = mem + (args[6] ? 1 : 0);

    /* the spinner, and how fast it counts with the machine idle */
    if (!CreateTask((STRPTR)"gvbench idle", -127, (APTR)spinner, 4096)) { printf("gvbench: no task\n"); rc = 20; goto out_m; }
    {
        ULONG s0 = spins, t0 = now();
        sleep_s(2);
        idle_rate = per_s(spins - s0, now() - t0);
        if (idle_rate < 1) idle_rate = 1;
    }
    printf("gvbench: %s unit %ld, %lu blocks of %lu, buffer in %s RAM%s, %lu s per test\n",
           dev, (long)*(LONG *)args[1], (unsigned long)blocks, (unsigned long)bsize,
           (TypeOfMem(buf) & MEMF_CHIP) ? "chip" : "fast", args[6] ? " at an odd address" : "",
           (unsigned long)secs);
    printf("  request     read KB/s  CPU free   write KB/s  CPU free\n");
    if (wcount) {
        ULONG need = wcount * bsize;
        if (wfirst + wcount > blocks || !(save = AllocMem(need, MEMF_ANY))) { printf("gvbench: WRITE range: bad or no memory\n"); rc = 20; goto out_s; }
        if (xfer(CMD_READ, wfirst, need, save)) { printf("gvbench: can't read the WRITE range\n"); rc = 20; goto out_s; }
    }
    for (i = 0; sizes[i]; i++) {
        ULONG len = sizes[i] < bsize ? bsize : sizes[i], area = blocks > 32768 ? 32768 : blocks;
        if (args[7] && sizes[i] != (ULONG)*(LONG *)args[7]) continue;      /* SIZE=: that request size only */
        kb = run(CMD_READ, 0, area, len, buf, secs, &fr);
        if (kb < 0) { printf("  %6lu    read error %d\n", (unsigned long)len, io->io_Error); rc = 10; break; }
        printf("  %6lu    %9lu   %5lu%%", (unsigned long)len, (unsigned long)kb, (unsigned long)fr);
        if (wcount && len <= wcount * bsize) {
            memset(buf, (int)i * 37 + 1, len);
            kb = run(CMD_WRITE, wfirst, wcount, len, buf, secs, &fr);
            if (kb < 0) printf("    write error %d", io->io_Error);
            else printf("    %9lu   %5lu%%", (unsigned long)kb, (unsigned long)fr);
        }
        printf("\n");
    }
    if (save) {
        if (xfer(CMD_WRITE, wfirst, wcount * bsize, save)) printf("gvbench: COULD NOT WRITE BACK blocks %lu-%lu!\n",
                                                                  (unsigned long)wfirst, (unsigned long)(wfirst + wcount - 1));
        else printf("  (blocks %lu-%lu written back as they were)\n", (unsigned long)wfirst, (unsigned long)(wfirst + wcount - 1));
    }
    if (args[4]) files((const char *)args[4], buf);
out_s:
    spin_stop = 1;
    while (spin_stop != 2) sleep_s(1);
    if (save) FreeMem(save, wcount * bsize);
out_m:
    FreeMem(mem, maxlen + 4);
out_d:
    if (logfh) Close(logfh);
    CloseDevice((struct IORequest *)io);
out_t:
    CloseDevice((struct IORequest *)treq);
    DeleteIORequest((struct IORequest *)treq);
    DeleteIORequest((struct IORequest *)io);
    DeleteMsgPort(tport);
    DeleteMsgPort(port);
    FreeArgs(rda);
    return rc;
}
