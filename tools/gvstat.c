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

static const char ver[] __attribute__((used)) = "$VER: gvstat 1.3 (17.11.2026) GVPSCSI";

struct GVStats { ULONG cmds, isr_calls, isr_ours, bsy_spins, waits, bounced, timeouts, romstep, rommounted,
                 romnode_type, romnode_name, romnode_addr, open1_type, open1_name, scan_nodes, scan_startup, scan_dev,
                 romfs, fast, fast_fb,
                 fb_csr, fails, fail_csr, fail_cdb0, fail_cdb1, fail_len, fail_got, fail_data, parity, aborts, handst; };
#define OLDSIZE (20 * 4)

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
        if (DoIO((struct IORequest *)io) || (io->io_Actual != sizeof(st) && io->io_Actual != OLDSIZE))
            printf("gvstat: this gvpscsi.device has no counters (or older ones)\n");
        else
            printf("commands %lu  INT2 calls %lu (ours %lu)  busy polls %lu  waits %lu  bounced %lu  timeouts %lu\n"
                   "ROM mount: step %lu (0 none, 1 entered, 2 buffer, 3 board, 4 expansion, 5 done, 9 left button: skipped), %lu partition(s);"
                   " boot node $%08lx as AddBootNode left it: type $%lx name $%08lx; at the first open after: type $%lx name $%08lx\n",
                   (unsigned long)st.cmds, (unsigned long)st.isr_calls, (unsigned long)st.isr_ours,
                   (unsigned long)st.bsy_spins, (unsigned long)st.waits, (unsigned long)st.bounced,
                   (unsigned long)st.timeouts, (unsigned long)st.romstep, (unsigned long)st.rommounted,
                   (unsigned long)st.romnode_addr, (unsigned long)st.romnode_type, (unsigned long)st.romnode_name,
                   (unsigned long)st.open1_type, (unsigned long)st.open1_name);
        if (io->io_Actual >= OLDSIZE)
            printf("ROM scan: %lu node(s); first: dn_Startup $%08lx device BSTR starts $%08lx; "
                   "file system(s) loaded from RDBs: %lu\n"
                   "fast path: %lu finished in the ISR, %lu handed to the task\n",
                   (unsigned long)st.scan_nodes, (unsigned long)st.scan_startup, (unsigned long)st.scan_dev,
                   (unsigned long)st.romfs, (unsigned long)st.fast, (unsigned long)st.fast_fb);
        if (io->io_Actual == sizeof(st)) {
            if (st.fast_fb)
                printf("fast path, last handed back: CSR $%02lx phase $%02lx status $%02lx\n",
                       (unsigned long)(st.fb_csr & 0xff), (unsigned long)((st.fb_csr >> 8) & 0xff),
                       (unsigned long)((st.fb_csr >> 16) & 0xff));
            printf("failed commands (chip reset): %lu  parity errors %lu  ABORTs sent %lu  status by hand %lu\n",
                   (unsigned long)st.fails, (unsigned long)st.parity, (unsigned long)st.aborts, (unsigned long)st.handst);
            if (st.fails)
                printf("  last: CSR $%02lx phase $%02lx resumes %lu drained %lu KB; CDB %08lx %08lx;"
                       " length %lu, moved %lu, buffer $%08lx\n",
                       (unsigned long)(st.fail_csr & 0xff), (unsigned long)((st.fail_csr >> 8) & 0xff),
                       (unsigned long)((st.fail_csr >> 16) & 0xff), (unsigned long)(st.fail_csr >> 24),
                       (unsigned long)st.fail_cdb0, (unsigned long)st.fail_cdb1, (unsigned long)st.fail_len,
                       (unsigned long)st.fail_got, (unsigned long)st.fail_data);
        }
        CloseDevice((struct IORequest *)io);
    }
    if (io) DeleteIORequest((struct IORequest *)io);
    if (port) DeleteMsgPort(port);
    if (rda) FreeArgs(rda);
    return rc;
}
