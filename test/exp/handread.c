/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Laine Jones
 *
 * handread - long data-in transfers read by hand, against the DMA's.
 *
 *   handread [unit]
 *
 * For a driver built with -DTEST_NET, which treats every unit as a network
 * adapter: a READ(6) then goes through the byte-by-byte path at any length,
 * while CMD_READ still takes the DMA. Lengths odd and even, shorter than,
 * equal to and longer than what the target sends. Reads only.
 */
#include <exec/types.h>
#include <exec/io.h>
#include <exec/memory.h>
#include <devices/scsidisk.h>
#include <proto/exec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLKS 64
#define SIZE (BLKS * 512UL)

int main(int argc, char **argv)
{
    static const ULONG lens[] = { 4095, 4096, 4097, 4098, 5001, 8191, 32767, 32768, 32769, 40001, 60000 };
    struct MsgPort *p = CreateMsgPort();
    struct IOStdReq *io = (struct IOStdReq *)CreateIORequest(p, sizeof(*io));
    UBYTE *ref = AllocMem(SIZE, MEMF_PUBLIC), *buf = AllocMem(65540, MEMF_PUBLIC);
    int i, odd, round, bad = 0, n = 0;
    if (OpenDevice((STRPTR)"gvpscsi.device", argc > 1 ? atoi(argv[1]) : 0, (struct IORequest *)io, 0)) {
        printf("no device\n");
        return 20;
    }
    printf("%s", (char *)io->io_Device->dd_Library.lib_IdString);
    for (round = 0; round < 8; round++) {
        ULONG lba = round * 731;
        io->io_Command = CMD_READ; io->io_Data = ref; io->io_Length = SIZE; io->io_Offset = lba * 512;
        if (DoIO((struct IORequest *)io)) { printf("CMD_READ error %d\n", io->io_Error); return 20; }
        for (i = 0; i < (int)(sizeof(lens) / sizeof(lens[0])); i++) for (odd = 0; odd < 2; odd++) {
            UBYTE cdb[6] = { 0x08, (UBYTE)(lba >> 16), (UBYTE)(lba >> 8), (UBYTE)lba, BLKS, 0 }, sense[18];
            struct SCSICmd sc;
            UBYTE *d = buf + odd;
            ULONG want = lens[i] < SIZE ? lens[i] : SIZE;
            memset(buf, 0xA5, 65540);
            memset(&sc, 0, sizeof(sc));
            sc.scsi_Data = (UWORD *)d; sc.scsi_Length = lens[i];
            sc.scsi_Command = cdb; sc.scsi_CmdLength = 6;
            sc.scsi_Flags = SCSIF_READ | SCSIF_AUTOSENSE;
            sc.scsi_SenseData = sense; sc.scsi_SenseLength = 18;
            io->io_Command = HD_SCSICMD; io->io_Data = &sc; io->io_Length = sizeof(sc);
            DoIO((struct IORequest *)io);
            n++;
            if (io->io_Error || sc.scsi_Status || sc.scsi_Actual != want || memcmp(d, ref, want) || d[want] != 0xA5) {
                bad++;
                printf("block %lu length %lu at %s address: error %d status %d got %lu, data %s, byte behind %s\n",
                       (unsigned long)lba, (unsigned long)lens[i], odd ? "odd" : "even", io->io_Error, sc.scsi_Status,
                       (unsigned long)sc.scsi_Actual, memcmp(d, ref, want) ? "DIFFERENT" : "same",
                       d[want] == 0xA5 ? "untouched" : "WRITTEN");
            }
        }
    }
    printf("%d transfers, %d bad\n", n, bad);
    CloseDevice((struct IORequest *)io);
    return bad ? 10 : 0;
}
