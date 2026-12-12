/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Laine Jones
 *
 * gvhammer - the command patterns a network adapter gives gvpscsi.device,
 * sent to a disk: transfers through the driver task with the DMA that end
 * before the count runs out (the status then read by hand), to find what
 * makes the chip stop answering. Reads only.
 *
 *   gvhammer UNIT=<n> MODE=<name> [COUNT=<n>] [MIX]
 *
 *   EXACT  READ(6) of a block into 512 bytes: the task, DMA, no short end
 *   EVEN   READ(6) of a block into 2048 bytes: a short end, even count
 *   ODD    INQUIRY of 35 bytes into 8192: a short end, odd count
 *   ODD1   INQUIRY of 1 byte into 8192
 *   PIO    INQUIRY of 35 bytes into 255: read by hand, no DMA
 *   MIX    a CMD_READ of 4096 bytes (the fast path) after each command
 */
#include <exec/types.h>
#include <exec/io.h>
#include <exec/memory.h>
#include <devices/scsidisk.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <stdio.h>
#include <string.h>

static const char ver[] __attribute__((used)) = "$VER: gvhammer 1.3 (12.12.2026) GVPSCSI";

struct GVStats { ULONG cmds, isr_calls, isr_ours, bsy_spins, waits, bounced, timeouts, romstep, rommounted,
                 spare[8],
                 romfs, fast, fast_fb,
                 fb_csr, fails, fail_csr, fail_cdb0, fail_cdb1, fail_len, fail_got, fail_data, parity, aborts, handst; };

static void stats(struct IOStdReq *io, struct GVStats *st)
{
    memset(st, 0, sizeof(*st));
    io->io_Command = 0x7ff0;
    io->io_Data = st;
    io->io_Length = sizeof(*st);
    DoIO((struct IORequest *)io);
}

int main(void)
{
    LONG args[4] = { 0, 0, 0, 0 };
    struct RDArgs *rda = ReadArgs((STRPTR)"UNIT/K/N/A,MODE/K/A,COUNT/K/N,MIX/S", args, NULL);
    struct MsgPort *p;
    struct IOStdReq *io, *io2;
    struct SCSICmd sc;
    struct GVStats st;
    UBYTE *buf, *buf2, sense[18], cdb[6] = { 0, 0, 0, 0, 0, 0 };
    ULONG len, want, n, count, bad = 0, short_ = 0, firstbad = 0;
    const char *m;

    if (!rda) { PrintFault(IoErr(), (STRPTR)"gvhammer"); return 20; }
    m = (const char *)args[1];
    count = args[2] ? *(LONG *)args[2] : 20000;
    if (!stricmp(m, "EXACT"))     { cdb[0] = 0x08; cdb[3] = 16; cdb[4] = 1; len = 512;  want = 512; }
    else if (!stricmp(m, "EVEN")) { cdb[0] = 0x08; cdb[3] = 16; cdb[4] = 1; len = 2048; want = 512; }
    else if (!stricmp(m, "ODD"))  { cdb[0] = 0x12; cdb[4] = 35; len = 8192; want = 35; }
    else if (!stricmp(m, "ODD1")) { cdb[0] = 0x12; cdb[4] = 1;  len = 8192; want = 1; }
    else if (!stricmp(m, "PIO"))  { cdb[0] = 0x12; cdb[4] = 35; len = 255;  want = 35; }
    else { printf("gvhammer: MODE is EXACT, EVEN, ODD, ODD1 or PIO\n"); FreeArgs(rda); return 20; }

    p = CreateMsgPort();
    io = (struct IOStdReq *)CreateIORequest(p, sizeof(*io));
    io2 = (struct IOStdReq *)CreateIORequest(p, sizeof(*io2));
    buf = AllocMem(8192, MEMF_PUBLIC);
    buf2 = AllocMem(4096, MEMF_PUBLIC);
    if (!p || !io || !io2 || !buf || !buf2 ||
        OpenDevice((STRPTR)"gvpscsi.device", *(LONG *)args[0], (struct IORequest *)io, 0)) {
        printf("gvhammer: can't open gvpscsi.device\n");
        return 20;
    }
    *io2 = *io;
    stats(io, &st);                                 /* the counters start over */
    for (n = 0; n < count; n++) {
        memset(&sc, 0, sizeof(sc));
        sc.scsi_Data = (UWORD *)buf; sc.scsi_Length = len;
        sc.scsi_Command = cdb; sc.scsi_CmdLength = 6;
        sc.scsi_Flags = SCSIF_READ | SCSIF_AUTOSENSE;
        sc.scsi_SenseData = sense; sc.scsi_SenseLength = 18;
        io->io_Command = HD_SCSICMD; io->io_Data = &sc; io->io_Length = sizeof(sc);
        DoIO((struct IORequest *)io);
        if (io->io_Error || sc.scsi_Status) {
            if (!bad) firstbad = n;
            if (bad < 5) printf("command %lu: error %ld status %lu got %lu\n", (unsigned long)n,
                                (long)io->io_Error, (unsigned long)sc.scsi_Status, (unsigned long)sc.scsi_Actual);
            bad++;
        } else if (sc.scsi_Actual != want) short_++;
        if (args[3]) {
            io2->io_Command = CMD_READ; io2->io_Data = buf2; io2->io_Length = 4096;
            io2->io_Offset = (n & 1023) * 4096;
            DoIO((struct IORequest *)io2);
            if (io2->io_Error) {
                if (!bad) firstbad = n;
                if (bad < 5) printf("read after command %lu: error %ld\n", (unsigned long)n, (long)io2->io_Error);
                bad++;
            }
        }
        if (SetSignal(0, 0) & SIGBREAKF_CTRL_C) { n++; break; }
    }
    stats(io, &st);
    printf("%s%s: %lu commands, %lu bad (first at %lu), %lu with another count than %lu\n",
           m, args[3] ? " MIX" : "", (unsigned long)n, (unsigned long)bad, (unsigned long)firstbad,
           (unsigned long)short_, (unsigned long)want);
    printf("  driver: commands %lu, time-outs %lu, failed %lu, busy polls %lu, status by hand %lu, fast %lu, handed back %lu\n",
           (unsigned long)st.cmds, (unsigned long)st.timeouts, (unsigned long)st.fails, (unsigned long)st.bsy_spins,
           (unsigned long)st.handst, (unsigned long)st.fast, (unsigned long)st.fast_fb);
    if (st.fails)
        printf("  last failure: CSR $%02lx phase $%02lx resumes %lu; CDB %08lx %08lx; length %lu\n",
               (unsigned long)(st.fail_csr & 0xff), (unsigned long)((st.fail_csr >> 8) & 0xff),
               (unsigned long)((st.fail_csr >> 16) & 0xff), (unsigned long)st.fail_cdb0,
               (unsigned long)st.fail_cdb1, (unsigned long)st.fail_len);
    printf("  statuses by hand the target made the driver wait for: %lu, given up: %lu\n",
           (unsigned long)st.spare[0], (unsigned long)st.spare[1]);
    CloseDevice((struct IORequest *)io);
    FreeMem(buf, 8192); FreeMem(buf2, 4096);
    DeleteIORequest(io2); DeleteIORequest(io); DeleteMsgPort(p);
    FreeArgs(rda);
    return bad ? 10 : 0;
}
