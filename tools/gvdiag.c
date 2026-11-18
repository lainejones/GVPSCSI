/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Laine Jones
 *
 * gvdiag - does the board's DMA work? Commands to one target, first by
 * programmed I/O (the chip and the bus alone), then by DMA set up in
 * several ways. An INQUIRY, then block 0 read by PIO and by DMA into chip
 * and fast RAM and compared. Each line goes to the log at once (open,
 * append, close), so a hang still leaves what came before it. Reads only:
 * nothing is written to the target. BANK is never written: on an A530 it
 * reads back $00ff and its low bits are the MapROM setting (a write
 * crashed the machine in gvdiag 1.0).
 *
 *   gvdiag [ID=<n>] [LOG=<file>] [NODPD]   (defaults: ID 0, LOG DF0:gvdiag.txt)
 *
 * NODPD: also the 1.0b4 way, without the data-direction bit (the real
 * WD33C93A then stops with $49 before a byte has moved).
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/execbase.h>
#include <libraries/configvars.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/expansion.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

static const char ver[] __attribute__((used)) = "$VER: gvdiag 2.0 (17.11.2026) GVPSCSI";

struct ExpansionBase *ExpansionBase;
static volatile UBYTE *gb;
#define CNTR     (*(volatile UWORD *)(gb + 0x40))
#define SASR     (*(volatile UBYTE *)(gb + 0x61))
#define SCMD     (*(volatile UBYTE *)(gb + 0x63))
#define ACR      (*(volatile ULONG *)(gb + 0x70))
#define SECRET1  (*(volatile UWORD *)(gb + 0x74))
#define ST_DMA   (*(volatile UWORD *)(gb + 0x76))
#define SP_DMA   (*(volatile UWORD *)(gb + 0x78))
#define SECRET2  (*(volatile UWORD *)(gb + 0x7a))
#define SECRET3  (*(volatile UWORD *)(gb + 0x7c))
#define VERSION  (*(volatile UBYTE *)(gb + 0x8001))

#define ASR_INT 0x80
#define ASR_DBR 0x01
#define DPD     0x40

static char logname[128] = "DF0:gvdiag.txt";

static void out(const char *fmt, ...)
{
    char line[256];
    va_list ap;
    BPTR f;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    printf("%s", line);
    fflush(stdout);
    if ((f = Open((STRPTR)logname, MODE_READWRITE))) {
        Seek(f, 0, OFFSET_END);
        Write(f, line, strlen(line));
        Close(f);
    }
}

static void wd_w(UBYTE reg, UBYTE v) { SASR = reg; SCMD = v; }
static UBYTE wd_r(UBYTE reg) { SASR = reg; return SCMD; }
static void spin(ULONG n) { while (n--) (void)*(volatile UBYTE *)0xBFE001UL; }

static ULONG wd_tc(void)
{
    ULONG t;
    SASR = 0x12;
    t = (ULONG)SCMD << 16;
    t |= (ULONG)SCMD << 8;
    t |= SCMD;
    return t;
}

static void set_tc(ULONG n) { SASR = 0x12; SCMD = (UBYTE)(n >> 16); SCMD = (UBYTE)(n >> 8); SCMD = (UBYTE)n; }

/* the chip's next status, polled; 0xff after about n * 1.4 us */
static UBYTE poll(ULONG n)
{
    while (n--) {
        if (SASR & ASR_INT) return wd_r(0x17);
        (void)*(volatile UBYTE *)0xBFE001UL;
    }
    return 0xff;
}

static UBYTE wd_reset(void)
{
    UBYTE fs = (VERSION & 0x08) ? 0 : 0x40;
    UBYTE st;
    Disable();
    wd_w(0x00, 7 | fs | 0x08);
    wd_w(0x18, 0x00);
    spin(50);
    st = poll(140000);
    wd_w(0x01, 0x08);
    wd_w(0x02, 45);
    wd_w(0x11, 0);
    wd_w(0x16, 0);
    Enable();
    return st;
}

/* PIO: read bytes while the chip offers them, until it interrupts */
static UBYTE pio_in(UBYTE *buf, ULONG max, ULONG *got)
{
    ULONG n = 1400000;
    UBYTE asr;
    while (n--) {
        asr = SASR;
        if (asr & ASR_INT) return wd_r(0x17);
        if (asr & ASR_DBR) {
            UBYTE b = wd_r(0x19);
            if (*got < max) buf[*got] = b;
            (*got)++;
        }
    }
    return 0xff;
}

/* one command with data in; dma 0 = programmed I/O, else CNTR value cntr
 * and WD control ctl; dpd = the data-direction bit. 1 = it worked */
static int cmd(const char *name, int id, const UBYTE *cdb, int cdblen, ULONG len,
               UBYTE *buf, int dma, UWORD cntr, UBYTE ctl, int dpd)
{
    UBYTE csr, st = 0xff;
    ULONG got = 0, tc;
    UWORD cn_after = 0;
    int i, ok;

    out("\n%s: buffer $%08lx\n", name, (unsigned long)buf);
    memset(buf, 0xee, len);
    CacheClearU();
    Disable();
    wd_w(0x00, (UBYTE)cdblen);                      /* the CDB size */
    for (i = 0; i < 12; i++) wd_w(0x03 + i, i < cdblen ? cdb[i] : 0);
    wd_w(0x0f, 0);                                  /* LUN 0 */
    wd_w(0x15, (UBYTE)(id | (dpd ? DPD : 0)));
    wd_w(0x11, 0);
    wd_w(0x01, ctl);
    set_tc(len);
    if (dma) {
        CNTR = cntr;                                /* data in: no direction bit */
        ACR = (ULONG)buf;
        ST_DMA = 1;
    }
    wd_w(0x10, 0);
    wd_w(0x18, 0x08);                               /* select with ATN and transfer */
    if (dma) csr = poll(1400000);
    else csr = pio_in(buf, len, &got);
    if (!dma && (csr == 0x89 || csr == 0x49 || csr == 0x19)) {
        /* stopped at data in: the bytes by hand (Transfer Info), then on at status */
        out("  (PIO: chip stopped with $%02x at data in, moving the bytes by hand)\n", csr);
        set_tc(len);
        wd_w(0x18, 0x20);
        csr = pio_in(buf, len, &got);
        if (csr != 0xff && (csr & 7) == 3) {
            wd_w(0x10, 0x46);
            wd_w(0x18, 0x08);
            csr = poll(1400000);
        }
    }
    tc = wd_tc();
    if (csr == 0x16) st = wd_r(0x0f);
    if (dma) { cn_after = CNTR; SP_DMA = 1; CNTR = 0; }
    Enable();
    CacheClearU();
    ok = csr == 0x16 && st == 0 && tc == 0;
    out("  status $%02x (%s), target status $%02x, count left %lu", csr,
        csr == 0x16 ? "done" : csr == 0xff ? "NO INTERRUPT: stuck" : "stopped", st, (unsigned long)tc);
    if (!dma) out(", %lu bytes by PIO", (unsigned long)got);
    else out(", CNTR after $%04x", cn_after);
    out("\n  data: ");
    for (i = 0; i < 16; i++) out("%02x ", buf[i]);
    out("\n  -> %s\n", ok ? "WORKS" : "FAILED");
    if (csr != 0x16) {
        /* let go of the target: abort, reset, and give it time to give up */
        Disable(); wd_w(0x18, 0x01); Enable();
        poll(700000);
        out("  reset: $%02x; waiting 8 s for the target to let go\n", wd_reset());
        Delay(400);
    }
    return ok;
}

static void same(const UBYTE *a, const UBYTE *b, ULONG n)
{
    ULONG i;
    for (i = 0; i < n && a[i] == b[i]; i++) ;
    if (i == n) out("  the 512 bytes are the same as by PIO\n");
    else out("  DIFFERENT from PIO from byte %lu on ($%02x, PIO $%02x)\n", (unsigned long)i, b[i], a[i]);
}

int main(void)
{
    static const UBYTE inq[6] = { 0x12, 0, 0, 0, 36, 0 };
    static const UBYTE rd0[10] = { 0x28, 0, 0, 0, 0, 0, 0, 0, 1, 0 };
    LONG args[3] = { 0, 0, 0 };
    struct RDArgs *rda = ReadArgs((STRPTR)"ID/K/N,LOG/K,NODPD/S", args, NULL);
    struct ConfigDev *cd = NULL;
    UBYTE *chip, *fast, *ref;
    int id = 0;

    if (!rda) { PrintFault(IoErr(), (STRPTR)"gvdiag"); return 20; }
    if (args[0]) id = *(LONG *)args[0] & 7;
    if (args[1]) { strncpy(logname, (char *)args[1], sizeof(logname) - 1); }
    out("gvdiag 2.0: target id %d, Kickstart %u.%u, AttnFlags $%04x, CACR bits $%08lx\n",
        id, SysBase->LibNode.lib_Version, SysBase->SoftVer, SysBase->AttnFlags,
        (unsigned long)CacheControl(0, 0));
    ExpansionBase = (struct ExpansionBase *)OpenLibrary((STRPTR)"expansion.library", 36);
    if (!ExpansionBase) { out("no expansion.library\n"); return 20; }
    while ((cd = FindConfigDev(cd, 2017, 11))) {
        gb = (volatile UBYTE *)cd->cd_BoardAddr;
        wd_w(0x02, 0x5a);
        if (wd_r(0x02) == 0x5a) break;
    }
    CloseLibrary((struct Library *)ExpansionBase);
    if (!cd) { out("no GVP Series II board with a WD33C93 found\n"); return 20; }
    out("board at $%08lx, version byte $%02x, CNTR $%04x\n", (unsigned long)gb, VERSION, CNTR);

    chip = AllocMem(512, MEMF_CHIP | MEMF_CLEAR);
    ref = AllocMem(512, MEMF_CHIP | MEMF_CLEAR);
    fast = AllocMem(512, MEMF_FAST | MEMF_CLEAR);
    if (!chip || !ref) { out("no chip memory\n"); return 20; }
    if (!fast) { out("no fast memory: the fast RAM tests use chip memory\n"); fast = chip; }

    SECRET2 = 1;
    SECRET1 = 0;
    SECRET3 = 15;
    { ULONG n; for (n = 0; (CNTR & 1) && n < 100000; n++) ; }
    CNTR = 0;
    out("chip reset: $%02x (expected $01)\n", wd_reset());

    cmd("1. INQUIRY by programmed I/O", id, inq, 6, 36, chip, 0, 0, 0x08, 1);
    out("  \"%.24s\"\n", chip + 8);
    if (args[2])
        cmd("2. INQUIRY by DMA, 1.0b4's way (no direction bit): chip RAM", id, inq, 6, 36, chip, 1, 0, 0x88, 0);
    cmd("3. INQUIRY by DMA with the direction bit: chip RAM", id, inq, 6, 36, chip, 1, 0, 0x88, 1);
    cmd("4. INQUIRY by DMA with the direction bit: fast RAM", id, inq, 6, 36, fast, 1, 0, 0x88, 1);
    cmd("5. INQUIRY by DMA, direction bit and INTEN: fast RAM", id, inq, 6, 36, fast, 1, 0x0008, 0x88, 1);
    cmd("6. INQUIRY by DMA, direction bit, burst mode: fast RAM", id, inq, 6, 36, fast, 1, 0, 0x28, 1);
    if (cmd("7. block 0 by programmed I/O (the reference)", id, rd0, 10, 512, ref, 0, 0, 0x08, 1)) {
        if (cmd("8. block 0 by DMA: chip RAM", id, rd0, 10, 512, chip, 1, 0, 0x88, 1)) same(ref, chip, 512);
        if (cmd("9. block 0 by DMA: fast RAM", id, rd0, 10, 512, fast, 1, 0, 0x88, 1)) same(ref, fast, 512);
    }
    cmd("10. INQUIRY by programmed I/O again (the bus still fine?)", id, inq, 6, 36, chip, 0, 0, 0x08, 1);

    out("\nCNTR $%04x. Done.\n", CNTR);
    wd_reset();
    if (fast != chip) FreeMem(fast, 512);
    FreeMem(ref, 512);
    FreeMem(chip, 512);
    FreeArgs(rda);
    return 0;
}
