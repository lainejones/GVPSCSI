/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Laine Jones
 *
 * rdbseg - what the ROM would do with a drive's RDB, without the ROM: reads
 * the RigidDiskBlock, lists the partitions (name, DosType, flags) and the
 * file systems it carries (FSHD), loads each file system's LSEG chain with
 * the ROM's own loader (rm_loadseg) AND with dos's LoadSeg, and compares
 * them. Run on the real machine under the old ROM before burning the new one.
 *
 *   rdbseg [DEVICE=<name>] UNIT=<n>
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/expansion.h>
#include <stdio.h>

static const char ver[] __attribute__((used)) = "$VER: rdbseg 1.0 (3.11.2026) GVPSCSI";

#define RM_PRINTF(...)
#include "../dev/rdbmountcore.h"

static void dt(ULONG v, char *s)
{
    int i;
    for (i = 0; i < 4; i++) { UBYTE c = v >> (24 - 8 * i); s[i] = c >= 32 && c < 127 ? c : '.'; }
    s[4] = 0;
}

/* the two loads compared byte-exactly through the file's RELOC32 tables
 * (as tools/segtest.c does) */
static int compare(const UBYTE *img, ULONG len, BPTR a, BPTR b)
{
    UBYTE *ca[RM_MAXHUNKS], *cb[RM_MAXHUNKS], *mark[RM_MAXHUNKS];
    ULONG size[RM_MAXHUNKS], p = 4, w, t, h = 0;
    int na = 0, nb = 0, rc = 0;
    BPTR s;

    for (s = a; s && na < RM_MAXHUNKS; s = (BPTR)((ULONG *)BADDR(s))[0], na++) {
        ca[na] = (UBYTE *)BADDR(s) + 4; size[na] = ((ULONG *)BADDR(s))[-1] - 8;
    }
    for (s = b; s && nb < RM_MAXHUNKS; s = (BPTR)((ULONG *)BADDR(s))[0], nb++) cb[nb] = (UBYTE *)BADDR(s) + 4;
    if (na != nb) { printf("    segment counts differ: %d vs %d\n", na, nb); return 1; }
    for (h = 0; (int)h < na; h++) mark[h] = AllocMem(size[h], MEMF_CLEAR);
    while (p + 4 <= len && (w = rm_long(img + p)) != 0) p += 4 + w * 4;
    p += 16 + na * 4;
    h = 0;
    while ((int)h < na && p + 4 <= len) {
        t = rm_long(img + p) & 0x3fffffff; p += 4;
        switch (t) {
        case 0x3E9: case 0x3EA: w = rm_long(img + p); p += 4 + w * 4; break;
        case 0x3EB: p += 4; break;
        case 0x3EC:
            for (;;) {
                ULONG c = rm_long(img + p), hk; p += 4;
                if (!c) break;
                hk = rm_long(img + p); p += 4;
                while (c--) { ULONG off = rm_long(img + p); p += 4; if (off < size[h]) mark[h][off] = hk + 1; }
            }
            break;
        case 0x3F7: case 0x3FC: {
            ULONG start = p;
            for (;;) {
                ULONG c = ((ULONG)img[p] << 8) | img[p + 1], hk; p += 2;
                if (!c) break;
                hk = ((ULONG)img[p] << 8) | img[p + 1]; p += 2;
                while (c--) { ULONG off = ((ULONG)img[p] << 8) | img[p + 1]; p += 2; if (off < size[h]) mark[h][off] = hk + 1; }
            }
            if ((p - start) & 2) p += 2;
            break;
        }
        case 0x3F0: for (;;) { w = rm_long(img + p) & 0xffffff; p += 4; if (!w) break; p += w * 4 + 4; } break;
        case 0x3E8: case 0x3F1: w = rm_long(img + p); p += 4 + w * 4; break;
        case 0x3F2: h++; break;
        default: h = na; rc = 1; printf("    unknown hunk block $%lx\n", (unsigned long)t);
        }
    }
    for (h = 0; (int)h < na; h++) {
        ULONG k, reloc = 0, bad = 0;
        for (k = 0; k < size[h]; ) {
            if (mark[h][k]) {
                int hk = mark[h][k] - 1;
                if (hk >= na || rm_long(ca[h] + k) - rm_long(cb[h] + k) != (ULONG)ca[hk] - (ULONG)cb[hk]) bad++;
                else reloc++;
                k += 4;
            } else {
                if (ca[h][k] != cb[h][k]) bad++;
                k++;
            }
        }
        printf("    hunk %lu: %lu bytes, %lu relocations, %lu wrong\n", (unsigned long)h, (unsigned long)size[h],
               (unsigned long)reloc, (unsigned long)bad);
        if (bad) rc = 1;
        FreeMem(mark[h], size[h]);
    }
    return rc;
}

int main(void)
{
    LONG args[2] = { 0, 0 };
    struct RDArgs *rda = ReadArgs((STRPTR)"DEVICE/K,UNIT/N/A", args, NULL);
    const char *devname = args[0] ? (const char *)args[0] : "gvpscsi.device";
    ULONG unit = args[1] ? *(LONG *)args[1] : 0;
    struct MsgPort *port = CreateMsgPort();
    struct IOStdReq *io = port ? (struct IOStdReq *)CreateIORequest(port, sizeof(*io)) : NULL;
    UBYTE *buf;
    ULONG bs, i, partlist = 0xffffffff, fshd = 0xffffffff, rblk = 0;
    int rc = 0;
    char s[8];

    if (!rda) { printf("rdbseg [DEVICE=<name>] UNIT=<n>\n"); return 5; }
    if (!io || OpenDevice((STRPTR)devname, unit, (struct IORequest *)io, 0)) { printf("can't open %s unit %lu\n", devname, (unsigned long)unit); return 10; }
    bs = rm_blocksize(SysBase, io);
    buf = AllocMem(bs, MEMF_PUBLIC | MEMF_CLEAR);
    printf("%s unit %lu, %lu-byte blocks\n", devname, (unsigned long)unit, (unsigned long)bs);
    for (i = 0; i < 16; i++)
        if (rm_read(SysBase, io, buf, i, bs) == 0 && rm_long(buf) == RDSK_ID) { rblk = i; break; }
    if (i == 16) { printf("no RDSK in blocks 0-15\n"); return 10; }
    partlist = rm_long(buf + 28); fshd = rm_long(buf + 32);
    printf("RDSK at block %lu: block size %lu, flags $%lx, RDB blocks %lu-%lu, cylinders %lu heads %lu sectors %lu\n",
           (unsigned long)rblk, (unsigned long)rm_long(buf + 16), (unsigned long)rm_long(buf + 20), (unsigned long)rm_long(buf + 128),
           (unsigned long)rm_long(buf + 132), (unsigned long)rm_long(buf + 64), (unsigned long)rm_long(buf + 72), (unsigned long)rm_long(buf + 68));
    for (i = 0; partlist != 0xffffffff && i < 16; i++) {
        UBYTE len;
        ULONG flags, tabsize, dostype;
        if (rm_read(SysBase, io, buf, partlist, bs) != 0 || rm_long(buf) != PART_ID) { printf("  PART chain broken at %lu\n", (unsigned long)partlist); break; }
        len = buf[36] > 30 ? 30 : buf[36];
        flags = rm_long(buf + 32); tabsize = rm_long(buf + 128);
        dostype = tabsize >= 16 ? rm_long(buf + 128 + 16 * 4) : 0x444f5300;
        dt(dostype, s);
        printf("  partition \"%.*s\": DosType %s $%08lx, flags $%lx%s%s, bootpri %ld, cyl %lu-%lu, MaxTransfer $%lx Mask $%lx\n",
               len, buf + 37, s, (unsigned long)dostype, (unsigned long)flags, flags & 1 ? " BOOTABLE" : "", flags & 2 ? " NOMOUNT" : "",
               tabsize >= 15 ? (long)rm_long(buf + 128 + 15 * 4) : 0L, (unsigned long)rm_long(buf + 128 + 9 * 4),
               (unsigned long)rm_long(buf + 128 + 10 * 4), (unsigned long)rm_long(buf + 128 + 13 * 4), (unsigned long)rm_long(buf + 128 + 14 * 4));
        partlist = rm_long(buf + 16);
    }
    for (i = 0; fshd != 0xffffffff && i < 16; i++) {
        ULONG dostype, version, pf, first, lseg, len = 0, n, pass;
        UBYTE *code = NULL;
        BPTR a, b = 0, fh;
        if (rm_read(SysBase, io, buf, fshd, bs) != 0 || rm_long(buf) != FSHD_ID) { printf("  FSHD chain broken at %lu\n", (unsigned long)fshd); break; }
        dostype = rm_long(buf + 32); version = rm_long(buf + 36); pf = rm_long(buf + 40); first = rm_long(buf + 72);
        dt(dostype, s);
        printf("  file system %s $%08lx version %lu.%lu, patch flags $%lx (stack %lu, priority %ld, globvec $%lx), LSEG from block %lu\n",
               s, (unsigned long)dostype, (unsigned long)(version >> 16), (unsigned long)(version & 0xffff), (unsigned long)pf,
               (unsigned long)rm_long(buf + 60), (long)rm_long(buf + 64), (unsigned long)rm_long(buf + 76), (unsigned long)first);
        fshd = rm_long(buf + 16);
        /* the LSEG chain twice: its length, then the copy (as the ROM does) */
        for (pass = 0; pass < 2; pass++) {
            ULONG at = 0;
            for (lseg = first, n = 0; lseg != 0xffffffff && n < RM_MAXFS / 256; n++) {
                ULONG longs, k;
                if (rm_read(SysBase, io, buf, lseg, bs) != 0 || rm_long(buf) != LSEG_ID) break;
                longs = rm_long(buf + 4);
                if (longs < 5 || longs * 4 > bs) break;
                if (code) for (k = 0; k < (longs - 5) * 4; k++) code[at + k] = buf[20 + k];
                at += (longs - 5) * 4;
                lseg = rm_long(buf + 16);
            }
            if (lseg != 0xffffffff || !at) { printf("    LSEG chain broken after %lu blocks (%lu bytes)\n", (unsigned long)n, (unsigned long)at); rc = 10; break; }
            if (!code && !(code = AllocMem(len = at, MEMF_PUBLIC))) { printf("    no memory for %lu bytes\n", (unsigned long)at); rc = 10; break; }
        }
        if (pass < 2) { if (code) FreeMem(code, len); continue; }
        printf("    %lu bytes in %lu LSEG blocks; hunk header: %lu hunk(s)\n", (unsigned long)len, (unsigned long)n,
               (unsigned long)(len > 24 && rm_long(code) == 0x3f3 ? rm_long(code + 8) : 0));
        a = rm_loadseg(SysBase, code, len);
        if ((fh = Open((STRPTR)"T:rdbseg.fs", MODE_NEWFILE))) {
            if (Write(fh, code, len) == (LONG)len) { Close(fh); b = LoadSeg((STRPTR)"T:rdbseg.fs"); }
            else Close(fh);
            DeleteFile((STRPTR)"T:rdbseg.fs");
        }
        printf("    ROM loader: %s, LoadSeg: %s\n", a ? "loaded" : "FAILED", b ? "loaded" : "FAILED");
        if (a && b) { if (compare(code, len, a, b)) { printf("    MISMATCH\n"); rc = 10; } else printf("    same: the ROM would load this file system\n"); }
        else rc = 10;
        if (a) rm_unloadseg(SysBase, a);
        if (b) UnLoadSeg(b);
        FreeMem(code, len);
    }
    FreeMem(buf, bs);
    CloseDevice((struct IORequest *)io);
    DeleteIORequest((struct IORequest *)io);
    DeleteMsgPort(port);
    FreeArgs(rda);
    return rc;
}
