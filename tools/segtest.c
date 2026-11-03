/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Laine Jones
 *
 * segtest - loads a hunk file with the ROM's own loader (rm_loadseg in
 * rdbmountcore.h) and with dos's LoadSeg, and compares the segments byte
 * by byte, reading the file's own RELOC32 tables: a relocated long must
 * differ by exactly the two loads' distance for its target hunk, every
 * other byte must be equal. A test aid for the ROM build.
 *
 *   segtest FILE
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/expansion.h>
#include <stdio.h>

static const char ver[] __attribute__((used)) = "$VER: segtest 1.1 (3.11.2026) GVPSCSI";

#define RM_PRINTF(...)
#include "../dev/rdbmountcore.h"

#define MAXH 16

/* mark[h][off] = target hunk + 1 for every RELOC32 (and short form) entry */
static int marks(const UBYTE *img, ULONG len, UBYTE **mark, ULONG *size, int n)
{
    ULONG p = 4, w, t, h = 0;
    while (p + 4 <= len && (w = rm_long(img + p)) != 0) p += 4 + w * 4;
    p += 16 + n * 4;
    while ((int)h < n && p + 4 <= len) {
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
        default: return 0;
        }
    }
    return (int)h == n;
}

int main(int argc, char **argv)
{
    BPTR fh, a, b, s;
    UBYTE *img, *ca[MAXH], *cb[MAXH], *mark[MAXH];
    ULONG size[MAXH];
    LONG len;
    int rc = 0, na = 0, nb = 0, h;

    if (argc < 2) { printf("segtest FILE\n"); return 5; }
    if (!(fh = Open(argv[1], MODE_OLDFILE))) { printf("can't open %s\n", argv[1]); return 10; }
    Seek(fh, 0, OFFSET_END); len = Seek(fh, 0, OFFSET_BEGINNING);
    img = AllocMem(len, MEMF_PUBLIC);
    if (!img || Read(fh, img, len) != len) { printf("read failed\n"); Close(fh); return 10; }
    Close(fh);
    a = rm_loadseg(SysBase, img, len);
    b = LoadSeg(argv[1]);
    printf("%s: %ld bytes; ROM loader seglist $%08lx, LoadSeg $%08lx\n", argv[1], (long)len, (unsigned long)a, (unsigned long)b);
    if (!a || !b) { printf("a load failed\n"); return 10; }
    for (s = a; s && na < MAXH; s = (BPTR)((ULONG *)BADDR(s))[0], na++) {
        ca[na] = (UBYTE *)BADDR(s) + 4; size[na] = ((ULONG *)BADDR(s))[-1] - 8;
    }
    for (s = b; s && nb < MAXH; s = (BPTR)((ULONG *)BADDR(s))[0], nb++) {
        cb[nb] = (UBYTE *)BADDR(s) + 4;
        if (nb < na && ((ULONG *)BADDR(s))[-1] - 8 != size[nb]) { printf("segment %d: sizes differ\n", nb + 1); rc = 10; }
    }
    if (na != nb) { printf("segment counts differ: %d vs %d\n", na, nb); rc = 10; }
    for (h = 0; h < na; h++) mark[h] = AllocMem(size[h], MEMF_CLEAR);
    if (!marks(img, len, mark, size, na)) { printf("reloc walk failed\n"); rc = 10; }
    for (h = 0; h < na && rc == 0; h++) {
        ULONG k, reloc = 0, bad = 0;
        for (k = 0; k < size[h]; ) {
            if (mark[h][k]) {
                int hk = mark[h][k] - 1;
                ULONG va = rm_long(ca[h] + k), vb = rm_long(cb[h] + k);
                if (hk >= na || va - vb != (ULONG)ca[hk] - (ULONG)cb[hk]) {
                    if (bad++ < 5) printf("  hunk %d offset %lu: ROM $%08lx dos $%08lx (reloc to hunk %d)\n", h, (unsigned long)k,
                                          (unsigned long)va, (unsigned long)vb, hk);
                } else reloc++;
                k += 4;
            } else {
                if (ca[h][k] != cb[h][k] && bad++ < 5)
                    printf("  hunk %d offset %lu: ROM $%02x dos $%02x\n", h, (unsigned long)k, ca[h][k], cb[h][k]);
                k++;
            }
        }
        printf("hunk %d: %lu bytes, %lu relocations, %lu wrong\n", h, (unsigned long)size[h], (unsigned long)reloc, (unsigned long)bad);
        if (bad) rc = 10;
    }
    printf(rc ? "MISMATCH\n" : "same\n");
    UnLoadSeg(b);
    rm_unloadseg(SysBase, a);
    for (h = 0; h < na; h++) if (mark[h]) FreeMem(mark[h], size[h]);
    FreeMem(img, len);
    return rc;
}
