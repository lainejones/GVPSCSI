/*
 * gvpscsi.device - a driver for GVP's Series II SCSI (A530, A2000 HC+8 and
 * the G-Force/Combo boards' SCSI part). Part of GVPSCSI. GPL-3.0-only, see LICENSE.
 *
 * The board is a WD33C93(A) with GVP's own DMA controller.
 * Every command is one "select-and-transfer": the CDB goes into the chip's
 * registers, the DMA controller is pointed at the buffer, and the chip runs
 * the whole SCSI conversation by itself and interrupts (INT2) when it is
 * done or something unexpected happened. One driver task runs the commands
 * and sleeps while they run.
 *
 * The DMA reaches the low 16 MB only, and only from an even address: other
 * buffers (an odd address, an accelerator's 32-bit RAM) go through a bounce
 * buffer.
 *
 * Unit number = SCSI id (0-6) + 10 * LUN.
 *
 * No dos.library, no static data that a ROM copy could not set up: the same
 * code runs from the board's 16 KB EPROM (rom/diag.S unpacks it at boot).
 */
#include <exec/types.h>
#include <exec/libraries.h>
#include <exec/devices.h>
#include <exec/io.h>
#include <exec/errors.h>
#include <exec/memory.h>
#include <exec/execbase.h>
#include <exec/resident.h>
#include <exec/tasks.h>
#include <exec/semaphores.h>
#include <exec/interrupts.h>
#include <hardware/intbits.h>
#include <devices/trackdisk.h>
#include <devices/timer.h>
#include <devices/scsidisk.h>
#include <devices/newstyle.h>
#include <libraries/configvars.h>
#include <proto/exec.h>
#include <proto/expansion.h>
#include <dos/dosextens.h>
#include <proto/dos.h>           /* rdbmountcore.h; the ROM's mount passes DOSBase NULL */

#define REG(r, decl) register decl __asm(#r)

struct ExecBase *SysBase;
extern const char gv_devname[], gv_idstring[];

/* ---- hardware ----------------------------------------------------------- */

#define GVP_MANUF   2017            /* Great Valley Products */
#define GVP_PROD    11              /* Series II (also the memory-only boards: the chip is probed) */

static volatile UBYTE *gb;          /* the board's base */
#define CNTR     (*(volatile UWORD *)(gb + 0x40))
#define SASR     (*(volatile UBYTE *)(gb + 0x61))   /* write: the WD register number; read: aux status */
#define SCMD     (*(volatile UBYTE *)(gb + 0x63))   /* the WD register itself */
#define BANK     (*(volatile UWORD *)(gb + 0x68))
#define ACR      (*(volatile ULONG *)(gb + 0x70))   /* DMA address */
#define SECRET1  (*(volatile UWORD *)(gb + 0x74))
#define ST_DMA   (*(volatile UWORD *)(gb + 0x76))
#define SP_DMA   (*(volatile UWORD *)(gb + 0x78))
#define SECRET2  (*(volatile UWORD *)(gb + 0x7a))
#define SECRET3  (*(volatile UWORD *)(gb + 0x7c))
#define VERSION  (*(volatile UBYTE *)(gb + 0x8001)) /* GVP's board code, odd bytes of the ROM space */

#define CNTR_BUSY      0x01
#define CNTR_INTPEND   0x02
#define CNTR_INTEN     0x08
#define CNTR_DIRWRITE  0x10         /* memory -> SCSI */

#define VER_CLK10      0x08         /* set: the chip runs at 8-10 MHz, else 14 MHz */

/* WD33C93 registers */
#define WD_OWN_ID       0x00        /* the CDB size after a reset */
#define WD_CONTROL      0x01
#define WD_TIMEOUT      0x02
#define WD_CDB1         0x03
#define WD_TARGET_LUN   0x0f        /* after the command: the target's status byte */
#define WD_PHASE        0x10
#define WD_SYNC         0x11
#define WD_TC_MSB       0x12
#define WD_DEST_ID      0x15
#define WD_SOURCE_ID    0x16
#define WD_STATUS       0x17
#define WD_COMMAND      0x18
#define WD_DATA         0x19

#define DID_DPD         0x40        /* WD_DEST_ID: data phase direction in (select-and-transfer, Transfer Info) */

#define CMD_WD_RESET    0x00
#define CMD_WD_ABORT    0x01
#define CMD_ASSERT_ATN  0x02
#define CMD_NEGATE_ACK  0x03
#define CMD_SEL_ATN     0x06
#define CMD_SEL_ATN_XFER 0x08
#define CMD_XFER_INFO   0x20
#define CMD_SBT         0x80        /* single byte */

#define ASR_INT         0x80
#define ASR_LCI         0x40
#define ASR_BSY         0x20
#define ASR_CIP         0x10
#define ASR_DBR         0x01

#define CTL_DMA         0x80        /* single-byte DMA: GVP's controller */
#define CTL_EDI         0x08        /* one interrupt at the end, not two */
#define CTL_HSP         0x01        /* halt on a SCSI parity error (synchronous targets only) */

#define OWN_EAF         0x08        /* advanced features: the CDB size register for odd groups */
#define OWN_FS_12_15    0x40
/* WD_SYNC for an asynchronous target: offset 0, and the transfer period the
 * chip paces its REQ/ACK by even then. 0 is its slowest (8 clock cycles a
 * byte): 1.1 MB/s on an A530 where GVP's 4.15 does 2.1. 4 cycles: 2.2 MB/s,
 * and 3 or 2 gain nothing more (measured, BlueSCSI v2, 1 MB reads) */
#define ASYNC_TP        0x40

/* the chip's answers (SCSI status register) */
#define CSR_RESET_EAF   0x01
#define CSR_SELECT      0x11        /* selected (Select with ATN) */
#define CSR_DONE        0x16        /* select-and-transfer completed */
#define CSR_MSGIN_ACK   0x20        /* a message byte in, ACK still asserted */
#define CSR_TIMEOUT     0x42        /* nobody answered the selection */
#define CSR_PARITY      0x43        /* a parity error in */
#define CSR_PARITY_ATN  0x44        /* ... with ATN asserted */
#define CSR_UNEXP_DOUT  0x48        /* the target wants data out we don't have */
#define CSR_UNEXP_DIN   0x49        /* the target has more data in than asked for */
#define CSR_UNEXP_STAT  0x4b        /* the target went to status early (short transfer) */
#define CSR_SRV_DIN     0x89
#define CSR_SRV_STAT    0x8b
#define CSR_NONE        0xff        /* no interrupt in time */

#define DMA_LIMIT   0x01000000UL    /* the DMA's reach */
#define BOUNCE_SIZE 32768           /* + 512 behind it: where unwanted data in goes */
#define BOUNCE_ALLOC (BOUNCE_SIZE + 512)
#define CHUNK       (8UL << 20)     /* the most in one command (the chip counts 24 bits) */

#define OUR_ID 7
#define MAX_UNITS 77                /* ids 0-6, LUNs 0-7: unit = id + 10 * lun */

/* results besides a status byte */
#define GV_NOTARGET (-1)
#define GV_PHASE    (-2)            /* the conversation went wrong; the chip was reset */
#define GV_NOMEM    (-3)
#define GV_PARITY   (-4)            /* a parity error in (only checked on a synchronous target) */

struct GVUnit {
    struct Unit u;
    UBYTE id, lun, removable, devtype;
    UBYTE wp;                       /* write protected (TD_PROTSTATUS) */
    UBYTE medium;                   /* the last poll: 0 unknown, 1 a medium in, 2 none */
    UBYTE quiet;                    /* polls left in which an attention alone is not a new change */
    ULONG blocks, bsize;            /* from READ CAPACITY (0 = not read yet, or no medium) */
    ULONG changes;
    struct List chgints;            /* pending TD_ADDCHANGEINT requests */
};

#define NEWLIST(l) do { (l)->lh_Head = (struct Node *)&(l)->lh_Tail; (l)->lh_Tail = NULL; \
                        (l)->lh_TailPred = (struct Node *)&(l)->lh_Head; } while (0)

/* private commands to the driver task */
#define GV_PROBE    0x7fe0          /* io_Offset = unit number; io_Data <- the unit or NULL */
#define GV_SYNC     0x7fe1          /* io_Length 1 = synchronous, 0 = asynchronous, 2 = ask,
                                     * 3 / 4 = the slow / fast asynchronous pace (asynctp),
                                     * $12-$17 = that pace as 2-7 clock cycles a byte;
                                     * io_Actual <- the WD sync register | period << 8 (4 ns
                                     * units) | offset << 16 | 1 << 24 when sync is wanted |
                                     * 1 << 25 the fast pace | 1 << 26 (this driver has the pace) |
                                     * the pace's cycles << 20 (0 = 8) | 1 << 27 (it takes them) */
#define GV_STATS    0x7ff0          /* io_Data/io_Length: a GVStats to fill; the counters start over */

/* what the driver did since the last GV_STATS (tools/gvstat) */
struct GVStats {
    ULONG cmds;             /* select-and-transfers started (resumes included) */
    ULONG isr_calls;        /* INT2 server calls */
    ULONG isr_ours;         /* ... with the board's interrupt pending */
    ULONG bsy_spins;        /* chip-busy polls before a command */
    ULONG waits;            /* Wait() calls in wait_int */
    ULONG bounced;          /* commands through the bounce buffer */
    ULONG timeouts;
    ULONG romstep;          /* how far the ROM's boot-time mount got (gv_rommount) */
    ULONG rommounted;       /* partitions it put on the boot list */
    ULONG spare[8];         /* [0] statuses by hand the target made us wait for, [1] of them given up;
                             * the rest unused (boot-node debugging up to 1.0b5; the layout stays) */
    ULONG romfs;            /* file systems loaded from RDBs at ROM boot */
    ULONG fast;             /* reads/writes finished on the fast path (started in the caller, ended in the ISR) */
    ULONG fast_fb;          /* ... handed to the task instead (an error, a time-out) */
    /* the last of each, for a failure on the real board: */
    ULONG fb_csr;           /* fast path handed back: its CSR | the chip's phase << 8 | status << 16 */
    ULONG fails;            /* run_cmd's failures (the chip reset) */
    ULONG fail_csr;         /* the last: CSR | phase << 8 | resumes << 16 | drained KB << 24 */
    ULONG fail_cdb0, fail_cdb1; /* its CDB bytes 0-3, 4-7 */
    ULONG fail_len, fail_got, fail_data;
    ULONG parity;           /* parity errors in (CSR $43/$44) */
    ULONG aborts;           /* ABORT messages to a target left in MESSAGE OUT */
    ULONG handst;           /* status bytes read by hand (short transfers) */
};
static struct GVStats stats;

/* ---- state -------------------------------------------------------------- */

static struct Device *gvdev;
static BPTR seglist;
static struct GVUnit *units[MAX_UNITS];
static struct Task *task;
static struct MsgPort *cmdport;     /* the task's; NULL until it runs */
static struct SignalSemaphore openlock;
static struct ConfigDev *board;
static UBYTE *bounce;               /* BOUNCE_SIZE bytes the DMA reaches */
static UBYTE sense_buf[32];
static struct Interrupt isr;
static struct timerequest *tmo;     /* the task's time-out timer */
static ULONG intmask, tmomask;
static volatile UBYTE irq_csr, irq_new;
static UBYTE fb_last = CSR_NONE;      /* the CSR of the fast path's last hand-back, for fast_release */
static void fast_release(void);
static UWORD cntr_on;               /* CNTR while idle: interrupts on */
static volatile UWORD cntr_cur;     /* CNTR as it is now (the direction during a DMA) */
static ULONG ticks;                 /* POLL_SECS periods since the task started */
static UBYTE copyback, caches;      /* a 68040/060; a 68020 or up */
static ULONG absent_at[7];          /* ticks + 1 when an id did not answer; 0 = not marked */
static UBYTE noboard;               /* no board: don't look again */
static UBYTE board_ready;           /* the board found and its chip reset */
static UBYTE romboot;               /* the ROM's mount at boot: no task, polled I/O */
/* synchronous transfers, per SCSI id: off unless asked for (GV_SYNC, tools/gvsync) */
static UBYTE asynctp[8];            /* WD_SYNC while asynchronous, per id: ASYNC_TP for a disk, 0 (the
                                     * chip's slowest) for anything else, which the faster pace was
                                     * never measured with; gvsync SLOW / FAST changes it */
static UBYTE syncreg[7];            /* the WD's sync register for that target, 0 = asynchronous */
static UBYTE syncwant[7];           /* 1 = wanted, 2 = wanted and to be agreed again (a reset) */
static UBYTE syncper[7], syncoff[7];    /* what the target agreed to */
static UBYTE syncres[7];            /* how the last SDTR went (GV_SYNC, bits 28-31):
                                     * 1 agreed, 2 no answer (straight to the command),
                                     * 3 MESSAGE REJECT, 4 we rejected its answer; failed:
                                     * 8 at the selection, 9 in the answer, 10 no command
                                     * phase after it, 11 the command did not finish */

/* The fast path: a plain read or write with a buffer the DMA reaches is
 * started in the caller's context (gv_beginio) and finished in the INT2
 * server - no driver task, no task switches. Anything but a clean
 * completion hands the request to the task, which redoes it the slow way
 * after a chip reset. The task owns the chip while chip_busy. */
static struct IOStdReq *volatile fast_io;   /* the request in flight on the fast path */
static ULONG fast_t0, fast_len;
static UBYTE fast_out;
static struct SCSICmd *fast_sc;     /* an HD_SCSICMD on the fast path (direct SCSI reads/writes) */
static volatile UBYTE chip_busy;    /* the task is in a command */
static volatile UBYTE task_busy;    /* the task is in a request (its sense data may still be on the target) */
static volatile UBYTE need_reset;   /* the fast path left the chip in doubt: reset before the next command */
#define FAST_SECS 10

extern void gv_isr(void);
static void dma_stop(void);

void *memcpy(void *d, const void *s, unsigned long n)
{
    UBYTE *a = d; const UBYTE *b = s;
    while (n--) *a++ = *b++;
    return d;
}

void *memset(void *d, int c, unsigned long n)
{
    UBYTE *a = d;
    while (n--) *a++ = (UBYTE)c;
    return d;
}

/* bounce copies: a 68020 and up reads and writes longs at any address, so
 * an odd buffer goes by the long too; a 68000 takes exec's CopyMem, which
 * falls back to bytes there */
static void bcopy_any(const void *s, void *d, ULONG n)
{
    if (SysBase->AttnFlags & AFF_68020) {
        const ULONG *a = s;
        ULONG *b = d;
        const UBYTE *c;
        UBYTE *e;
        for (; n >= 16; n -= 16) { *b++ = *a++; *b++ = *a++; *b++ = *a++; *b++ = *a++; }
        for (c = (const UBYTE *)a, e = (UBYTE *)b; n; n--) *e++ = *c++;
    } else
        CopyMem((APTR)s, d, n);
}

static ULONG be32(const UBYTE *p) { return ((ULONG)p[0] << 24) | ((ULONG)p[1] << 16) | ((ULONG)p[2] << 8) | p[3]; }

#ifdef GVDEBUG
/* a debug build (make DEBUG=1) logs every SCSI command to the serial port */
static void dbg_c(char c)
{
    register struct ExecBase *a6 __asm("a6") = SysBase;
    register ULONG d0 __asm("d0") = (UBYTE)c;
    __asm volatile ("jsr -516(%%a6)" : "+r"(d0) : "r"(a6) : "d1", "a0", "a1", "cc", "memory");
}
static void dbg_s(const char *s) { while (*s) dbg_c(*s++); }
static void dbg_x(ULONG v, int n) { while (n--) dbg_c("0123456789abcdef"[(v >> (4 * n)) & 15]); }
#define DBG(x) do { x; } while (0)
#else
#define DBG(x) do { } while (0)
#endif

/* ---- the WD33C93 -------------------------------------------------------- */

static void wd_w(UBYTE reg, UBYTE v) { SASR = reg; SCMD = v; }
static UBYTE wd_r(UBYTE reg) { SASR = reg; return SCMD; }

static ULONG wd_tc(void)
{
    ULONG t;
    SASR = WD_TC_MSB;               /* the register number counts up by itself */
    t = (ULONG)SCMD << 16;
    t |= (ULONG)SCMD << 8;
    return t | SCMD;
}

/* a short wait that needs no timer: a CIA read takes about 1.4 us */
static void spin(ULONG n) { while (n--) (void)*(volatile UBYTE *)0xBFE001UL; }

/* the chip's next interrupt, polled (before the server is in, and for a
 * reset): its SCSI status, or CSR_NONE after about n * 1.4 us */
static UBYTE wd_poll(ULONG n)
{
    while (n--) {
        if (irq_new) { irq_new = 0; return irq_csr; }     /* the server took it */
        if (SASR & ASR_INT) {
            UBYTE c = wd_r(WD_STATUS);
            if (irq_new) { irq_new = 0; c = irq_csr; }   /* ... between the two reads */
            return c;
        }
        (void)*(volatile UBYTE *)0xBFE001UL;
    }
    return CSR_NONE;
}

/* reset the chip and set it up: our id, the clock, advanced features */
static int wd_reset(void)
{
    UBYTE fs = (VERSION & VER_CLK10) ? 0 : OWN_FS_12_15;
    UBYTE st;
    Disable();
    irq_new = 0;
    wd_w(WD_OWN_ID, OUR_ID | fs | OWN_EAF);
    wd_w(WD_COMMAND, CMD_WD_RESET);
    Enable();
    spin(50);
    st = wd_poll(140000);
    wd_w(WD_CONTROL, CTL_EDI);
    wd_w(WD_TIMEOUT, 45);                           /* selection time-out: 45 * 80 / 14.3 MHz = 250 ms */
    wd_w(WD_SYNC, 0);                               /* asynchronous */
    wd_w(WD_SOURCE_ID, 0);                          /* no reselection: the IDENTIFY the chip sends
                                                     * with each command then denies disconnects */
    return st == CSR_RESET_EAF || st == 0x00;
}

/* is a WD33C93 at this board? Two values through a register that keeps them */
static int wd_there(void)
{
    wd_w(WD_TIMEOUT, 0x5a);
    if (wd_r(WD_TIMEOUT) != 0x5a) return 0;
    wd_w(WD_TIMEOUT, 0xa5);
    return wd_r(WD_TIMEOUT) == 0xa5;
}

/* the INT2 server: the board's interrupt pending? Then the chip's status
 * (reading it clears the chip's interrupt) goes to the task. */
/* the fast path's request goes to the task to be redone the slow way (the
 * task resets the chip first); from the ISR or the watchdog, under Disable */
static void fast_fallback(struct IOStdReq *io)
{
    dma_stop();
    need_reset = 1;
    stats.fast_fb++;
    PutMsg(cmdport, &io->io_Message);
    if (task) Signal(task, intmask);         /* a run_cmd waiting for the chip */
}

/* the chip's interrupt for the fast path's request */
static void fast_finish(UBYTE csr)
{
    struct IOStdReq *io = fast_io;
    ULONG got = fast_len - wd_tc();
    int st = -1;
    if (csr == CSR_DONE) st = wd_r(WD_TARGET_LUN);
    else if ((csr == CSR_PARITY || csr == CSR_PARITY_ATN) && syncreg[((struct GVUnit *)io->io_Unit)->id])
        syncwant[((struct GVUnit *)io->io_Unit)->id] = 3;   /* the task drops the target to asynchronous first */
    fast_io = NULL;
    if (st != 0 || got > fast_len) {
        stats.fb_csr = csr | (ULONG)wd_r(WD_PHASE) << 8 | (ULONG)(UBYTE)st << 16;
        fb_last = csr;
        fast_fallback(io);
        return;
    }
    dma_stop();
    if (!fast_out && caches) CacheClearU();
    if (fast_sc) {                          /* as scsicmd() reports a clean command */
        fast_sc->scsi_Actual = got;
        fast_sc->scsi_CmdActual = 10;
        fast_sc->scsi_SenseActual = 0;
        fast_sc->scsi_Status = 0;
        io->io_Actual = sizeof(struct SCSICmd);
        io->io_Error = 0;
    } else {
        io->io_Actual = got;
        io->io_Error = got == fast_len ? 0 : TDERR_NotSpecified;
    }
    stats.fast++;
    ReplyMsg(&io->io_Message);
    if (task) Signal(task, intmask);
}

ULONG gv_isr_c(void)
{
    stats.isr_calls++;
    if (!(CNTR & CNTR_INTPEND)) return 0;
    stats.isr_ours++;
    if (SASR & ASR_INT) {
        if (fast_io) {
            fast_finish(wd_r(WD_STATUS));
        } else {
            irq_csr = wd_r(WD_STATUS);
            irq_new = 1;
            if (task) Signal(task, intmask);
        }
    }
    CNTR = cntr_cur;                /* and the controller's pending bit */
    return 1;
}

/* the board: the first Series II whose chip answers and that no driver has */
static int find_board(void)
{
    struct Library *ExpansionBase = OpenLibrary((STRPTR)"expansion.library", 36);
    struct ConfigDev *cd = NULL;
    if (!ExpansionBase) return 0;
    while ((cd = FindConfigDev(cd, GVP_MANUF, GVP_PROD))) {
        if (cd->cd_Driver) continue;
        gb = (volatile UBYTE *)cd->cd_BoardAddr;
        if (wd_there()) break;
    }
    CloseLibrary(ExpansionBase);
    if (!cd) { gb = NULL; return 0; }
    board = cd;
    return 1;
}

/* the board and its chip, interrupts off (the ROM's boot-time mount runs so;
 * the task turns them on in board_up) */
static int board_init(struct ConfigDev *cd)
{
    ULONG n;
    if (board_ready) return 1;
    if (cd) {                       /* the ROM's diag: its own board, not yet on expansion's list */
        gb = (volatile UBYTE *)cd->cd_BoardAddr;
        if (!wd_there()) { gb = NULL; return 0; }
        board = cd;
    } else if (!find_board()) { noboard = 1; return 0; }
    /* the DMA controller's wake-up, as Linux's gvp11 driver does it (the
     * register names are its too). The BANK register is left alone: on an
     * A530 its low bits hold the MapROM setting (WinUAE's cpuboard_gvpmaprom),
     * and zeroing it would pull a remapped Kickstart from under the system. */
    SECRET2 = 1;
    SECRET1 = 0;
    SECRET3 = 15;
    for (n = 0; (CNTR & CNTR_BUSY) && n < 100000; n++) ;
    CNTR = 0;
    cntr_on = cntr_cur = 0;
    if (!wd_reset()) { gb = NULL; return 0; }   /* the chip did not answer its reset: not usable */
    board->cd_Driver = gvdev;
    board->cd_Flags &= ~CDF_CONFIGME;
    board_ready = 1;
    return 1;
}

static int board_up(void)
{
    if (!board_init(NULL)) return 0;
    isr.is_Node.ln_Type = NT_INTERRUPT;
    isr.is_Node.ln_Pri = 0;
    isr.is_Node.ln_Name = (char *)gv_devname;
    isr.is_Code = (void (*)())gv_isr;
    AddIntServer(INTB_PORTS, &isr);
    cntr_on = cntr_cur = CNTR_INTEN;
    CNTR = cntr_on;
    return 1;
}

static void board_down(void)
{
    if (!gb) return;
    CNTR = 0;
    cntr_on = cntr_cur = 0;
    RemIntServer(INTB_PORTS, &isr);
    board->cd_Driver = NULL;
    gb = NULL;
    board_ready = 0;
}

/* ---- one SCSI command --------------------------------------------------- */

/* How long a command may take: 10 s, except for the ones that do their work
 * before they answer (FORMAT UNIT, a START on an old drive, VERIFY, ...),
 * and 30 s on a target with no blocks: a BlueSCSI's DaynaPORT has held a
 * poll over 10 s (its Wi-Fi, it seems), and GVP's 4.15 waits for ever. */
static ULONG budget(int id, UBYTE op)
{
    switch (op) {
    case 0x04: case 0x48: case 0x19:                    /* FORMAT UNIT, SANITIZE, ERASE */
        return 600;
    case 0x41: case 0x93: case 0x1d: case 0x1b:         /* WRITE SAME, SEND DIAGNOSTIC, START STOP */
    case 0x2f: case 0x8f: case 0x35: case 0x91:         /* VERIFY, SYNCHRONIZE CACHE */
    case 0x01: case 0x11:                               /* REWIND, SPACE */
        return 120;
    }
    return asynctp[id] ? 10 : 30;                       /* asynctp: set for a disk (probe) */
}

/* The watchdog: a one-second timer that always runs, so a command needs no
 * timer request of its own (starting and aborting one per command cost a
 * small read about a third of its time). */
static volatile ULONG wd_secs;

static void watchdog(void)
{
    if (!GetMsg(tmo->tr_node.io_Message.mn_ReplyPort)) return;
    wd_secs++;
    /* a fast-path request whose interrupt never came: the task takes it
     * over (abort the chip's command; the slow way then times out properly) */
    Disable();
    if (fast_io && wd_secs - fast_t0 > FAST_SECS) {
        struct IOStdReq *io = fast_io;
        fast_io = NULL;
        stats.timeouts++;
        wd_w(WD_COMMAND, CMD_WD_ABORT);
        fast_fallback(io);
    }
    Enable();
    tmo->tr_node.io_Command = TR_ADDREQUEST;
    tmo->tr_time.tv_secs = 1;
    tmo->tr_time.tv_micro = 0;
    SendIO((struct IORequest *)tmo);
}

/* the task sleeps until the chip's interrupt or the watchdog's second:
 * every wait of the task's goes through here, so the watchdog runs whatever
 * the task is waiting for (waiting on the interrupt alone, a fast-path
 * request that lost its interrupt was never timed out once a second
 * request was queued) */
static void task_wait(void)
{
    if (Wait(intmask | tmomask) & tmomask) watchdog();
}

/* the next interrupt from the chip, or CSR_NONE after secs (to secs + 1) */
static UBYTE wait_int(ULONG secs)
{
    ULONG t0 = wd_secs;
    UBYTE c;
    if (!task) {
        /* no driver task (the ROM's mount at boot): poll the chip, one CIA
         * read (~1.4 us) per look */
        ULONG n = secs * 700000UL;
        while (n--) {
            if (irq_new) { irq_new = 0; return irq_csr; }
            if (SASR & ASR_INT) return wd_r(WD_STATUS);
            (void)*(volatile UBYTE *)0xBFE001UL;
        }
        stats.timeouts++;
        return CSR_NONE;
    }
    for (;;) {
        Disable();
        if (irq_new) { irq_new = 0; c = irq_csr; Enable(); return c; }
        Enable();
        if (wd_secs - t0 > secs) { stats.timeouts++; return CSR_NONE; }
        stats.waits++;
        task_wait();
    }
}

static void dma_go(UBYTE *p, int out)
{
    cntr_cur = cntr_on | (out ? CNTR_DIRWRITE : 0);
    CNTR = cntr_cur;
    ACR = (ULONG)p;
    ST_DMA = 1;
}

static void dma_stop(void)
{
    SP_DMA = 1;
    cntr_cur = cntr_on;
    CNTR = cntr_on;
}

/* (re)start the select-and-transfer at the chip's phase ph; 0 = the chip
 * stayed busy (about 100 ms) and took no command */
static int sat(UBYTE ph)
{
    ULONG n = 0;
    Disable();
    irq_new = 0;
    SetSignal(0, intmask);
    while (SASR & (ASR_BSY | ASR_CIP)) {
        stats.bsy_spins++;
        if (++n > 70000) { Enable(); return 0; }
    }
    stats.cmds++;
    wd_w(WD_PHASE, ph);
    wd_w(WD_COMMAND, CMD_SEL_ATN_XFER);
    Enable();
    return 1;
}

static void set_tc(ULONG n)
{
    SASR = WD_TC_MSB;
    SCMD = (UBYTE)(n >> 16);
    SCMD = (UBYTE)(n >> 8);
    SCMD = (UBYTE)n;
}

/* the chip for one command: wait for the fast path's request to finish (its
 * ISR signals us) and for another caller's command (without a task, two
 * openers can be here at once), then reset if the fast path left the chip
 * in doubt */
static void chip_take(void)
{
    for (;;) {
        Disable();
        if (!fast_io && !chip_busy) { chip_busy = 1; Enable(); break; }
        Enable();
        if (task) task_wait(); else spin(100);
    }
    if (need_reset) { need_reset = 0; fast_release(); wd_reset(); }
}

static UBYTE msg_out(const UBYTE *m, int n);

/* the chip's status says the target is in MESSAGE OUT: after a transfer
 * ($1E), unexpectedly ($4E) or asking for service ($8E) */
static int msgout_phase(UBYTE csr)
{
    return (csr & 0x0f) == 0x0e;                    /* CSR_NONE ($FF) is not */
}

/* ABORT to the target in MESSAGE OUT: it drops the command and goes bus free */
static void abort_target(void)
{
    static const UBYTE m = 0x06;
    stats.aborts++;
    wd_w(WD_CONTROL, CTL_EDI);                      /* the message byte by hand, no DMA */
    msg_out(&m, 1);
}

/* data in without the DMA: after a TRANSFER INFO the chip's bytes are read
 * one by one until its interrupt (which is left for wait_int), or until
 * none has come for about 5 s; the number kept. The board's DMA moves words: of an odd count the
 * last byte never reaches memory (seen on an A530: a 1-byte answer came
 * back as none) */
static ULONG pio_in(UBYTE *p, ULONG room)
{
    ULONG n = 2000000;
    UBYTE *q = p, a;
    while (!irq_new && !((a = SASR) & ASR_INT) && --n)
        if (a & ASR_DBR) {
            a = wd_r(WD_DATA);
            if (room) { *p++ = a; room--; }
            n = 2000000;
        }
    return p - q;
}


/* the target in STATUS before the transfer count ran out (a short
 * transfer: a DaynaPORT's packet is shorter than the buffer asked for it):
 * the status byte by hand, one byte of Transfer Info, as Linux's wd33c93
 * does; the select-and-transfer then goes on from phase $50 (status
 * received) for the COMMAND COMPLETE message. Resumed at $46 instead, a
 * real WD33C93A only stops with $4B again (WinUAE takes it), and after
 * the chip reset the target sat in STATUS: every command after it failed
 * until the BlueSCSI gave up (PFS3's "Read 2 Error 170" with PrismNet
 * running). The status byte, or -1.
 *
 * A target may take its time over that byte: a BlueSCSI whose Wi-Fi is
 * joining its access point again stands still for a second or more, in
 * the middle of this handshake as anywhere else. The first look is the
 * polled one (the byte is there within microseconds as a rule); after it
 * the wait goes on for secs, a look at each of the watchdog's seconds and
 * at each interrupt, with the system running in between. Given up after
 * one poll (to 1.0b12), the chip was left busy in its Transfer Info, the
 * select-and-transfer could not be started again and the command failed:
 * seen on an A530 as read errors whenever the BlueSCSI's Wi-Fi was
 * roaming, once in 10,000 of these commands. */
static int status_by_hand(ULONG secs)
{
    ULONG n = 70000, t0 = wd_secs, rounds = secs * 10;
    int b = -1, waited = 0;
    UBYTE asr = 0;
    wd_w(WD_CONTROL, CTL_EDI);                      /* polled: no DMA */
    Disable();
    irq_new = 0;
    wd_w(WD_COMMAND, CMD_XFER_INFO | CMD_SBT);
    for (;;) {
        while (n--) {
            asr = SASR;
            if (asr & ASR_DBR) b = wd_r(WD_DATA);
            if (asr & ASR_INT) break;
        }
        /* irq_new: the chip's interrupt came while we slept and the
         * interrupt server has taken it (no byte: the target is gone) */
        if ((asr & ASR_INT) || irq_new) break;
        if (task ? wd_secs - t0 > secs : !rounds--) { stats.spare[1]++; break; }
        if (!waited) { waited = 1; stats.spare[0]++; }
        Enable();
        if (task) task_wait(); else spin(70000);
        Disable();
        n = 5000;
    }
    (void)wd_r(WD_STATUS);                          /* the transfer's interrupt, ours */
    spin(8);                                        /* 7 us before the next command (the WD33C93A's rule, as Linux waits) */
    irq_new = 0;
    Enable();
    stats.handst++;
    return b;
}

/* the fast path's request failed in the ISR: before the chip is reset, a
 * target left in MESSAGE OUT (a parity error raised ATN) gets its ABORT,
 * one left in STATUS gives its status byte and finishes */
static void fast_release(void)
{
    UBYTE csr = fb_last;
    fb_last = CSR_NONE;
    if (csr == CSR_UNEXP_STAT || csr == CSR_SRV_STAT) {
        if (status_by_hand(10) >= 0 && sat(0x50)) wait_int(1);
        return;
    }
    if (csr == CSR_PARITY || csr == CSR_PARITY_ATN) {
        stats.parity++;
        csr = wait_int(1);                          /* the target's next phase */
    }
    if (msgout_phase(csr)) abort_target();
}

/* Returns the status byte, GV_NOTARGET, GV_PHASE or GV_NOMEM. *actual = the
 * bytes that really moved to or from the caller's buffer. */
static int run_cmd(int id, int lun, const UBYTE *cdb, int cdblen,
                   UBYTE *data, ULONG len, int out, ULONG *actual)
{
    UBYTE *dma = data, csr;
    int st = GV_PHASE, own = 0, i, have = 0, dma_on = 0, resumes = 0, hand_st = -1;
    ULONG drained = 0, got = 0, plen;

    /* a small answer that is no block read (the count may be odd, or the
     * target may send an odd part of it) is read by hand, into any buffer:
     * with a count of 0 the chip stops at the data phase, as Linux has it.
     * A network adapter (type 3) is always read so: its driver asks for up
     * to 32 KB and gets whatever packets there are, every second time an
     * odd count. With the DMA the last byte was lost and the packet with
     * it: an A500 got 1 in 10 of the odd-sized ones (1.0) */
    struct GVUnit *u = units[id + 10 * lun];
#ifdef TEST_NET                        /* test/exp/handread.c: every unit counts as one */
    int net = u != NULL;
#else
    int net = u && u->devtype == 3;
#endif
    int pio = !out && len && !syncreg[id] && (net || (len <= 4096 && (cdb[0] & 0x1f) != 0x08));

    *actual = 0;
    chip_take();
    if (len && !pio && (((ULONG)data & 1) || (ULONG)data + len > DMA_LIMIT)) {
        stats.bounced++;
        if (len <= BOUNCE_SIZE) dma = bounce;
        else if ((dma = AllocMem(len, MEMF_24BITDMA | MEMF_PUBLIC))) own = 1;
        else { chip_busy = 0; return GV_NOMEM; }
        if (out) bcopy_any(data, dma, len);
    }
    DBG({ dbg_s("scsi "); dbg_x(id, 1); dbg_c(' '); for (i = 0; i < cdblen; i++) dbg_x(cdb[i], 2);
          dbg_s(" len "); dbg_x(len, 8); dbg_s(out ? " out\r\n" : " in\r\n"); });
    if (len && !pio) {
        if (copyback) { plen = len; CachePreDMA(dma, &plen, out ? DMA_ReadFromRAM : 0); }
        dma_go(dma, out);
        dma_on = 1;
    }
    Disable();
    wd_w(WD_OWN_ID, (UBYTE)cdblen);                 /* the CDB size, for groups the chip doesn't know */
    /* all 12 CDB registers: the chip sends as many as the group says, and a
     * short CDB from a program is padded with zeros, not the last command's bytes */
    for (i = 0; i < 12; i++) wd_w(WD_CDB1 + i, i < cdblen ? cdb[i] : 0);
    wd_w(WD_TARGET_LUN, (UBYTE)lun);
    /* the direction: a real WD33C93A stops a select-and-transfer whose data
     * phase goes the other way (CSR $49 before a byte has moved, the
     * target left holding REQ); WinUAE doesn't check it */
    wd_w(WD_DEST_ID, (UBYTE)(len && !out ? id | DID_DPD : id));
    wd_w(WD_SYNC, syncreg[id] ? syncreg[id] : asynctp[id]);
    wd_w(WD_CONTROL, (len && !pio ? CTL_DMA | CTL_EDI : CTL_EDI) | (syncreg[id] ? CTL_HSP : 0));
    set_tc(pio ? 0 : len);
    Enable();
    have = pio;
    csr = sat(0x00) ? wait_int(budget(id, cdb[0])) : CSR_NONE;
    for (;;) {
        if (!have && csr != CSR_NONE) {
            got = len - wd_tc();
            if (got > len) got = 0;                     /* a count the chip can't have: nothing is copied */
            have = 1;
        }
        if (csr == CSR_DONE) { st = hand_st >= 0 ? hand_st : wd_r(WD_TARGET_LUN); break; }
        if (csr == CSR_TIMEOUT) { st = GV_NOTARGET; break; }
        if (csr == CSR_PARITY || csr == CSR_PARITY_ATN) {
            /* a parity error in: the chip has raised ATN, so the target goes
             * to MESSAGE OUT once it can - and waits there for a message */
            st = GV_PARITY; got = 0;
            stats.parity++;
            if (dma_on) { dma_stop(); dma_on = 0; }
            csr = wait_int(1);
        }
        if (msgout_phase(csr)) {
            /* the target in MESSAGE OUT (our ATN): ABORT lets it off the bus.
             * A chip reset alone left a BlueSCSI there until its watchdog
             * reset the bus, and the next commands failed meanwhile */
            if (dma_on) { dma_stop(); dma_on = 0; }
            abort_target();
            if (st != GV_PARITY) st = GV_PHASE;
        }
        if ((csr & 0x0f) == 0x0b && ++resumes < 8) {      /* status: $1B, $4B, $8B */
            if (dma_on) { dma_stop(); dma_on = 0; }
            hand_st = status_by_hand(budget(id, cdb[0]));
            csr = sat(hand_st >= 0 ? 0x50 : 0x46) ? wait_int(budget(id, cdb[0])) : CSR_NONE;
            continue;
        }
        if ((csr & 0x0f) == 0x09 && drained < 65536) {     /* data in: $19, $49, $89 */
            /* read by hand: a small answer into the caller's buffer; what a
             * target sends beyond the buffer (an allocation length longer
             * than scsi_Length), or to a caller that said write, is
             * dropped, so the target gets off the bus (the chip has no
             * bus reset); the write then fails (GV_PHASE, below) */
            ULONG room = pio ? len - got : 0;
            if (dma_on) { dma_stop(); dma_on = 0; }
            if (!room) drained += 512;
            wd_w(WD_CONTROL, CTL_EDI);
            set_tc(room ? room : 512);
            Disable();
            irq_new = 0;
            wd_w(WD_COMMAND, CMD_XFER_INFO);
            Enable();
            got += pio_in(data + got, room);
            csr = wait_int(budget(id, cdb[0]));
            continue;
        }
        /* a time-out or an answer we can't go on from: the chip lets go.
         * The DMA first: the chip was aborted and reset with it still on,
         * and the next command found the chip busy, reading $FF (an A530) */
        DBG({ dbg_s("  csr "); dbg_x(csr, 2); dbg_s("\r\n"); });
        if (dma_on) { dma_stop(); dma_on = 0; }
        stats.fails++;
        stats.fail_csr = csr | (ULONG)wd_r(WD_PHASE) << 8 | (ULONG)(resumes & 0xff) << 16 | (drained >> 10) << 24;
        for (i = 0; i < 8; i++) ((UBYTE *)&stats.fail_cdb0)[i] = i < cdblen ? cdb[i] : 0;   /* and fail_cdb1 */
        stats.fail_len = len;
        stats.fail_got = len - wd_tc();
        if (csr == CSR_NONE) { Disable(); wd_w(WD_COMMAND, CMD_WD_ABORT); Enable(); wait_int(1); }
        if (!wd_reset()) { spin(700000); wd_reset(); }         /* a chip that did not answer: again after ~1 s */
        break;
    }
    if (dma_on) dma_stop();
    if (out && drained && st >= 0) st = GV_PHASE;
    if (len && !pio) {
        /* the caches: a 68040/060's copyback cache needs the full calls; a
         * 68020/030's is write-through, so after a read one CacheClearU()
         * drops the stale lines - exec's CachePostDMA walks the buffer and
         * cost a 256 KB read a third of the CPU (WinUAE, A530) */
        if (copyback) { plen = len; CachePostDMA(dma, &plen, out ? DMA_ReadFromRAM : 0); }
        else if (!out && caches) CacheClearU();
        if (dma != data && !out) bcopy_any(dma, data, got);
        if (own) FreeMem(dma, len);
    }
    *actual = got;
    chip_busy = 0;
    DBG({ dbg_s("  -> "); dbg_x((ULONG)st, 8); dbg_s(" got "); dbg_x(got, 8); dbg_s("\r\n"); });
    return st;
}

/* ---- units -------------------------------------------------------------- */

/* ---- synchronous transfers ---------------------------------------------- */

/* the chip's data register ready: 1, or 0 after about 100 ms or an interrupt */
static int dbr(void)
{
    ULONG n = 70000;
    while (!(SASR & ASR_DBR))
        if (!--n || (SASR & ASR_INT)) return 0;
    return 1;
}

/* message bytes out (the target is in MESSAGE OUT): the chip's next status */
static UBYTE msg_out(const UBYTE *m, int n)
{
    int i;
    set_tc(n);
    wd_w(WD_COMMAND, CMD_XFER_INFO);
    for (i = 0; i < n; i++) {
        if (!dbr()) return CSR_NONE;
        wd_w(WD_DATA, m[i]);
    }
    return wait_int(1);
}

/* is the chip waiting in this bus phase (after a transfer or on a request)? */
static int in_phase(UBYTE csr, int ph)
{
    return (csr & 0x0f) == (0x08 | ph) && ((csr & 0xf0) == 0x10 || (csr & 0xf0) == 0x80);
}

/* SDTR with the unit's target (SCSI-2 synchronous data transfer request):
 * on = our fastest (2 chip cycles, about 4.8 MB/s, offset 12), off = asking
 * for asynchronous transfers again. Select with ATN, IDENTIFY + SDTR out,
 * the target's answer in, then the select-and-transfer goes on from the
 * command phase with a TEST UNIT READY. A target that goes straight to the
 * command phase, or answers MESSAGE REJECT, stays asynchronous; an answer
 * we cannot do is rejected. Only the 14 MHz chip (12-15 MHz divisor, a
 * cycle of 3 / 28.6 MHz = 105 ns, 26 in 4 ns units as NetBSD rounds it) is
 * known here: on a board with the slower clock it stays asynchronous. */
static void sync_set(struct GVUnit *un, int on)
{
    UBYTE msg[6], in[5], csr, sr = 0, per = 0, off = 0, res = 8;
    int id = un->id, i, n = 0;

    if (VERSION & VER_CLK10) on = 0;
    msg[0] = 0x80 | un->lun;                        /* IDENTIFY, no disconnects */
    msg[1] = 0x01; msg[2] = 3; msg[3] = 0x01;       /* extended, 3 bytes, SDTR */
    msg[4] = 2 * 26;                                /* period, 4 ns units */
    msg[5] = on ? 12 : 0;                           /* REQ/ACK offset; 0 = asynchronous */
    chip_take();
    Disable();
    irq_new = 0;
    SetSignal(0, intmask);
    wd_w(WD_SYNC, 0);
    wd_w(WD_CONTROL, CTL_EDI);                      /* programmed I/O */
    wd_w(WD_DEST_ID, (UBYTE)id);
    wd_w(WD_COMMAND, CMD_SEL_ATN);
    Enable();
    csr = wait_int(1);
    if (csr == CSR_SELECT) csr = wait_int(1);
    if (!in_phase(csr, 6)) goto fail;               /* no target, or no MESSAGE OUT */
    csr = msg_out(msg, 6);
    res = 9;
    /* the answer: one byte (MESSAGE REJECT) or an extended message, a byte
     * at a time; the chip stops with ACK asserted after each */
    while (in_phase(csr, 7)) {
        wd_w(WD_DEST_ID, (UBYTE)(id | DID_DPD));
        wd_w(WD_COMMAND, CMD_SBT | CMD_XFER_INFO);
        if (!dbr()) goto fail;
        in[n++] = wd_r(WD_DATA);
        if (wait_int(1) != CSR_MSGIN_ACK) goto fail;
        if (in[0] == 0x01 && n < 5) {               /* more of it to come */
            wd_w(WD_COMMAND, CMD_NEGATE_ACK);
            csr = wait_int(1);
            continue;
        }
        if (in[0] == 0x01 && in[1] == 3 && in[2] == 0x01) {
            /* the target's SDTR: the slowest of both periods, its offset */
            per = in[3];
            off = in[4];
            res = 1;
            for (i = 2; i < 9 && (UWORD)(i * 26) < per; i++) ;   /* cycles: no division, libgcc is a kilobyte */
            if (!off) per = 0;
            else if (i <= 8 && off <= 12) sr = (UBYTE)(((i & 7) << 4) | off);
            else {                                  /* we can't: MESSAGE REJECT */
                per = off = 0;
                res = 4;
                wd_w(WD_COMMAND, CMD_ASSERT_ATN);
                wd_w(WD_COMMAND, CMD_NEGATE_ACK);
                csr = wait_int(1);
                if (!in_phase(csr, 6)) goto fail;
                msg[0] = 0x07;
                csr = msg_out(msg, 1);
                break;
            }
        } else if (in[0] != 0x07) goto fail;        /* not an answer we know */
        else res = 3;
        wd_w(WD_COMMAND, CMD_NEGATE_ACK);
        csr = wait_int(1);
        break;
    }
    if (res == 9) res = 2;                          /* no message in: no answer */
    syncres[id] = res;
    res = 10;
    if (!in_phase(csr, 2)) goto fail;               /* on to the command */
    Disable();
    wd_w(WD_SYNC, sr);
    wd_w(WD_DEST_ID, (UBYTE)id);
    wd_w(WD_OWN_ID, 6);
    for (i = 0; i < 12; i++) wd_w(WD_CDB1 + i, 0); /* TEST UNIT READY */
    wd_w(WD_TARGET_LUN, un->lun);
    set_tc(0);
    irq_new = 0;
    wd_w(WD_PHASE, 0x30);
    wd_w(WD_COMMAND, CMD_SEL_ATN_XFER);
    Enable();
    res = 11;
    if (wait_int(2) != CSR_DONE) goto fail;         /* a CHECK CONDITION is all right */
    syncreg[id] = sr;
    syncper[id] = per;
    syncoff[id] = off;
    chip_busy = 0;
    return;
fail:
    Disable(); wd_w(WD_COMMAND, CMD_WD_ABORT); Enable();
    wait_int(1);
    wd_reset();
    syncreg[id] = syncper[id] = syncoff[id] = 0;
    syncres[id] = res;
    chip_busy = 0;
}

/* the target goes back to asynchronous for good (until gvsync ON): why, for GV_SYNC */
static void sync_drop(struct GVUnit *un, UBYTE why)
{
    syncwant[un->id] = 0;
    sync_set(un, 0);
    syncreg[un->id] = 0;                            /* even if it didn't hear us */
    syncres[un->id] = why;
}

/* a command to a unit: with its target's transfer agreement, made again
 * after the target was reset. When a synchronous transfer goes wrong (a
 * parity error in, or
 * the conversation broke) the target goes back to asynchronous and the
 * command is sent once more - not to a tape, where that would skip data */
static int unit_cmd(struct GVUnit *un, const UBYTE *cdb, int cdblen, UBYTE *data, ULONG len, int out,
                    ULONG *actual)
{
    int st, id = un->id, k;
    if (syncwant[id] == 3) sync_drop(un, 5);       /* the fast path saw a parity error */
    else if (syncwant[id] > 1) { syncwant[id] = 1; sync_set(un, 1); }
    st = run_cmd(id, un->lun, cdb, cdblen, data, len, out, actual);
    /* a unit we know that does not answer the selection: asked again for
     * about 5 s (20 x 250 ms) before the error goes up. A BlueSCSI is deaf
     * for a moment after its watchdog reset the bus or while its Wi-Fi
     * joins; PFS3 puts up "Error 172" for the first selection time-out.
     * Nothing was sent, so any device can be asked again. */
    for (k = 0; st == GV_NOTARGET && units[id + 10 * un->lun] == un && k < 20; k++)
        st = run_cmd(id, un->lun, cdb, cdblen, data, len, out, actual);
    if ((st == GV_PHASE || st == GV_PARITY) && syncreg[id]) {
        sync_drop(un, st == GV_PARITY ? 5 : 6);
        if (un->devtype != 1) st = run_cmd(id, un->lun, cdb, cdblen, data, len, out, actual);
    } else if (st == GV_PARITY && un->devtype != 1)
        st = run_cmd(id, un->lun, cdb, cdblen, data, len, out, actual);    /* once more: it may have been noise */
    return st == GV_PARITY ? GV_PHASE : st;
}

static int request_sense(struct GVUnit *un, UBYTE *buf, int len, ULONG *got)
{
    UBYTE cdb[6] = { 0x03, 0, 0, 0, (UBYTE)len, 0 };
    int st = unit_cmd(un, cdb, 6, buf, len, 0, got);
    /* UNIT ATTENTION, power on or reset: the target is asynchronous again */
    if (st == 0 && *got >= 13 && (buf[2] & 15) == 6 && buf[12] == 0x29 && syncreg[un->id]) {
        syncreg[un->id] = 0;
        if (syncwant[un->id]) syncwant[un->id] = 2;
    }
    /* ABORTED COMMAND, SCSI parity error: the target saw a bad byte from us */
    if (st == 0 && *got >= 13 && (buf[2] & 15) == 11 && buf[12] == 0x47 && syncreg[un->id])
        sync_drop(un, 5);
    return st;
}

/* about a second: the watchdog's next tick with the task, a count without
 * (the ROM's mount, as wait_int) */
static void pause1(void)
{
    if (task) { ULONG t = wd_secs; while (wd_secs == t) task_wait(); }
    else spin(700000);
}

/* the peripheral types with blocks: disk, WORM, CD-ROM, optical, RBC */
static int dev_is_disk(UBYTE t)
{
    return t == 0 || t == 4 || t == 5 || t == 7 || t == 0x0e;
}

/* INQUIRY + READ CAPACITY (a drive still spinning up is started and waited for).
 * 1 = there, 0 = no such LUN, -1 = no target answers at that id */
static int unit_probe(struct GVUnit *un)
{
    UBYTE cdb[10], cap[8], *inq = sense_buf;
    ULONG got;
    int i, st, waits = 0;

    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x12; cdb[4] = 32;
    st = unit_cmd(un, cdb, 6, inq, 32, 0, &got);
    if (st == GV_NOTARGET) return -1;
    if (st < 0 || got < 5 || (inq[0] & 0xe0)) return 0;
    un->devtype = inq[0] & 0x1f;
    un->removable = (inq[1] & 0x80) != 0;
    /* not a block device (a tape, a scanner, a DaynaPORT or SCSI/Link
     * network adapter, type 3): no MODE SENSE or READ CAPACITY. A DaynaPORT
     * answers those with a phase error and a READ CAPACITY that hangs about
     * 10 s, and leaves the bus slow for seconds after: 30-40 s of boot on
     * the real A500. The unit is there for HD_SCSICMD all the same. */
    if (!dev_is_disk(un->devtype)) return 1;
    /* write protection: bit 7 of byte 2 of the MODE SENSE(6) header (page
     * $3F, or page 0 for a drive that refuses "all pages"); a CD-ROM always */
    un->wp = un->devtype == 5;
    for (i = 0; i < 2; i++) {
        UBYTE hdr[4];
        memset(cdb, 0, sizeof(cdb));
        cdb[0] = 0x1a; cdb[2] = i ? 0x00 : 0x3f; cdb[4] = 4;
        st = unit_cmd(un, cdb, 6, hdr, 4, 0, &got);
        if (st == 0 && got >= 3) { if (hdr[2] & 0x80) un->wp = 1; break; }
        if (st == 2) request_sense(un, sense_buf, 18, &got);
    }
    for (i = 0; i < 3 + waits; i++) {
        memset(cdb, 0, sizeof(cdb));
        cdb[0] = 0x25;
        st = unit_cmd(un, cdb, 10, cap, 8, 0, &got);
        if (st == 0 && got == 8) {
            un->blocks = be32(cap) + 1;
            un->bsize = be32(cap + 4);
            if (!un->bsize) un->bsize = 512;
            return 1;
        }
        if (st != 2) continue;
        /* the sense data clears a unit attention. NOT READY with "logical
         * unit not ready" ($04) is a drive still spinning up, or one that
         * waits to be told: a START UNIT (immediate, so a drive that never
         * gets there can't hold us), then a look every second, about 10 s
         * in all. No medium ($3A) is not waited for. */
        if (request_sense(un, sense_buf, 18, &got) == 0 && got >= 13 &&
            (sense_buf[2] & 15) == 2 && sense_buf[12] == 0x04 && waits < 11) {
            if (!waits++) {
                memset(cdb, 0, sizeof(cdb));
                cdb[0] = 0x1b; cdb[1] = 1; cdb[4] = 1;
                unit_cmd(un, cdb, 6, NULL, 0, 0, &got);
            } else
                pause1();
        }
    }
    /* there, but no medium / not ready: the size stays unknown until a READ
     * CAPACITY works (rw asks again on every request) */
    un->blocks = 0;
    un->bsize = 0;
    return 1;
}

/* ---- requests ----------------------------------------------------------- */

static void reply(struct IOStdReq *io)
{
    if (!(io->io_Flags & IOF_QUICK))
        ReplyMsg(&io->io_Message);
}

static void fire_change(struct GVUnit *un);

/* the io_Error for a READ/WRITE that ended with CHECK CONDITION */
static BYTE sense_error(struct GVUnit *un)
{
    switch (sense_buf[2] & 0x0f) {
    case 0x02: return un->removable || sense_buf[12] == 0x3a ? TDERR_DiskChanged : TDERR_NotSpecified;
    case 0x03: return TDERR_BadSecSum;            /* MEDIUM ERROR */
    case 0x05: return sense_buf[12] == 0x21 ? TDERR_SeekError : TDERR_NotSpecified;
    case 0x06: return TDERR_DiskChanged;          /* UNIT ATTENTION */
    case 0x07: return TDERR_WriteProt;            /* DATA PROTECT */
    }
    return TDERR_NotSpecified;
}

static void rw(struct IOStdReq *io, int out, int is64)
{
    struct GVUnit *un = (struct GVUnit *)io->io_Unit;
    ULONG hi = is64 ? io->io_Actual : 0, lo = io->io_Offset, len = io->io_Length, done = 0;
    ULONG bs, lba, nblk, lim;
    UBYTE *data = io->io_Data;
    int retried = 0;

    io->io_Actual = 0;
    if (!un->bsize && unit_probe(un) <= 0) { io->io_Error = TDERR_DiskChanged; return; }
    if (!un->bsize) { io->io_Error = un->removable ? TDERR_DiskChanged : TDERR_NotSpecified; return; }
    bs = un->bsize;
    if (len % bs) { io->io_Error = IOERR_BADLENGTH; return; }
    /* byte offset -> block, 64-bit: a shift for powers of two, else a division */
    if (bs & (bs - 1)) {
        /* 64 / 32 bits by hand: libgcc's division is a kilobyte of ROM */
        ULONG r = 0;
        int k;
        if (hi >= bs) { io->io_Error = IOERR_BADADDRESS; return; }   /* the block would not fit 32 bits */
        r = hi;
        lba = 0;
        for (k = 31; k >= 0; k--) {
            int top = (r & 0x80000000UL) != 0;
            r = (r << 1) | ((lo >> k) & 1);
            lba <<= 1;
            if (top || r >= bs) { r -= bs; lba |= 1; }
        }
        if (r) { io->io_Error = IOERR_BADLENGTH; return; }
    } else {
        int sh = 0;
        ULONG b = bs;
        while (b > 1) { b >>= 1; sh++; }
        if (lo % bs) { io->io_Error = IOERR_BADLENGTH; return; }
        lba = (lo >> sh) | (sh ? hi << (32 - sh) : 0);
        if (sh < 32 && (hi >> sh)) { io->io_Error = IOERR_BADADDRESS; return; }
    }
    if (un->blocks && len && (lba >= un->blocks || len / bs > un->blocks - lba)) {
        io->io_Error = TDERR_SeekError;           /* past the end: refused before anything is sent */
        return;
    }
    /* a buffer the DMA can't reach goes through the bounce buffer, a piece at a time */
    lim = (((ULONG)data & 1) || (ULONG)data + len > DMA_LIMIT) ? BOUNCE_SIZE : CHUNK;
    while (done < len) {
        UBYTE cdb[10];
        ULONG want = len - done, got;
        int st;
        if (want > lim) want = lim;
        nblk = want / bs;
        if (nblk > 0xffff) nblk = 0xffff;
        if (!nblk) { io->io_Error = IOERR_BADLENGTH; break; }    /* a block bigger than the bounce buffer */
        want = nblk * bs;
        cdb[0] = out ? 0x2a : 0x28; cdb[1] = 0;
        cdb[2] = (UBYTE)(lba >> 24); cdb[3] = (UBYTE)(lba >> 16); cdb[4] = (UBYTE)(lba >> 8); cdb[5] = (UBYTE)lba;
        cdb[6] = 0; cdb[7] = (UBYTE)(nblk >> 8); cdb[8] = (UBYTE)nblk; cdb[9] = 0;
        st = unit_cmd(un, cdb, 10, data + done, want, out, &got);
        if (st != 0) {
            io->io_Error = TDERR_NotSpecified;
            if (st == 2) {
                memset(sense_buf, 0, sizeof(sense_buf));
                if (request_sense(un, sense_buf, 18, &got) == 0)
                    io->io_Error = sense_error(un);
                if ((sense_buf[2] & 0x0f) == 0x06) {
                    /* UNIT ATTENTION: a fixed disk gets the chunk once more; a
                     * removable medium may have been swapped */
                    if (un->removable) { fire_change(un); un->medium = 1; }
                    else if (!retried) { retried = 1; io->io_Error = 0; continue; }
                }
                /* a parity error the target saw: once more (asynchronous now) */
                if ((sense_buf[2] & 0x0f) == 11 && sense_buf[12] == 0x47 && !retried) {
                    retried = 1; io->io_Error = 0; continue;
                }
            }
            io->io_Actual = done;
            return;
        }
        done += got;
        lba += nblk;
        if (got < want) { io->io_Error = TDERR_NotSpecified; break; }
    }
    io->io_Actual = done;
}

/* HD_SCSICMD: a SCSICmd from a program (HDToolBox, CD-ROM file systems) */
static void scsicmd(struct IOStdReq *io)
{
    struct GVUnit *un = (struct GVUnit *)io->io_Unit;
    struct SCSICmd *sc = (struct SCSICmd *)io->io_Data;
    ULONG got = 0;
    int st;

    UWORD n;

    if (!sc || io->io_Length < sizeof(struct SCSICmd) || !sc->scsi_Command || !sc->scsi_CmdLength || sc->scsi_CmdLength > 16
        || sc->scsi_Length > 0xffffffUL) {                  /* the chip counts 24 bits */
        io->io_Error = IOERR_BADLENGTH;
        return;
    }
    /* the chip holds a CDB of 12 bytes at most: a longer one is cut to what
     * its group needs (6, 10, 12); a real 16-byte command can't be sent */
    n = sc->scsi_CmdLength;
    if (n > 12) {
        static const UBYTE grp[8] = { 6, 10, 10, 0, 16, 12, 0, 0 };
        n = grp[sc->scsi_Command[0] >> 5];
        if (!n || n > 12) { io->io_Error = IOERR_BADLENGTH; return; }
    }
    st = unit_cmd(un, sc->scsi_Command, n, (UBYTE *)sc->scsi_Data,
                  sc->scsi_Length, !(sc->scsi_Flags & SCSIF_READ), &got);
    sc->scsi_Actual = got;
    sc->scsi_CmdActual = st == GV_NOTARGET ? 0 : n;
    sc->scsi_SenseActual = 0;
    io->io_Actual = sizeof(struct SCSICmd);
    if (st < 0) {
        sc->scsi_Status = 0;
        io->io_Error = st == GV_NOTARGET ? HFERR_SelTimeout : st == GV_NOMEM ? HFERR_DMA : HFERR_Phase;
        return;
    }
    sc->scsi_Status = (UBYTE)st;
    if (st != 0) {
        io->io_Error = HFERR_BadStatus;
        if (st == 2 && (sc->scsi_Flags & SCSIF_AUTOSENSE) && sc->scsi_SenseData && sc->scsi_SenseLength) {
            ULONG sg = 0;
            int n = sc->scsi_SenseLength > 255 ? 255 : sc->scsi_SenseLength;
            if (request_sense(un, sc->scsi_SenseData, n, &sg) == 0)
                sc->scsi_SenseActual = (UWORD)sg;
        }
    }
}

static void geometry(struct IOStdReq *io)
{
    struct GVUnit *un = (struct GVUnit *)io->io_Unit;
    struct DriveGeometry *dg = (struct DriveGeometry *)io->io_Data;
    if (io->io_Length < sizeof(struct DriveGeometry)) { io->io_Error = IOERR_BADLENGTH; return; }
    if (!un->bsize || !un->blocks) unit_probe(un);
    memset(dg, 0, sizeof(*dg));
    dg->dg_SectorSize = un->bsize ? un->bsize : 512;
    dg->dg_TotalSectors = un->blocks;
    dg->dg_Heads = 1;
    dg->dg_TrackSectors = 32;
    dg->dg_CylSectors = 32;
    dg->dg_Cylinders = un->blocks / 32;
    dg->dg_BufMemType = MEMF_PUBLIC;
    dg->dg_DeviceType = un->devtype;
    dg->dg_Flags = un->removable ? DGF_REMOVABLE : 0;
    io->io_Actual = sizeof(struct DriveGeometry);
}

static const UWORD supported[] = {
    CMD_RESET, CMD_READ, CMD_WRITE, CMD_UPDATE, CMD_CLEAR, CMD_STOP, CMD_START, CMD_FLUSH,
    TD_MOTOR, TD_SEEK, TD_FORMAT, TD_REMOVE, TD_CHANGENUM, TD_CHANGESTATE, TD_PROTSTATUS,
    TD_GETDRIVETYPE, TD_GETNUMTRACKS, TD_ADDCHANGEINT, TD_REMCHANGEINT, TD_GETGEOMETRY,
    TD_EJECT, TD_READ64, TD_WRITE64, TD_SEEK64, TD_FORMAT64, HD_SCSICMD,
    NSCMD_DEVICEQUERY, NSCMD_TD_READ64, NSCMD_TD_WRITE64, NSCMD_TD_SEEK64, NSCMD_TD_FORMAT64, 0
};

/* commands that need the bus (or must keep their place in the queue): the task's */
static int needs_task(UWORD cmd)
{
    switch (cmd) {
    case CMD_READ: case CMD_WRITE: case TD_FORMAT: case TD_READ64: case TD_WRITE64: case TD_FORMAT64:
    case NSCMD_TD_READ64: case NSCMD_TD_WRITE64: case NSCMD_TD_FORMAT64: case HD_SCSICMD:
    case TD_GETGEOMETRY: case TD_CHANGESTATE: case TD_EJECT: case TD_MOTOR: case CMD_UPDATE:
    case CMD_RESET: case CMD_FLUSH: case GV_PROBE: case GV_SYNC:
        return 1;
    }
    return 0;
}

static int medium_in(struct GVUnit *un);
static void probe(struct IOStdReq *io);

static void perform(struct IOStdReq *io)
{
    struct GVUnit *un = (struct GVUnit *)io->io_Unit;
    io->io_Error = 0;
    switch (io->io_Command) {
    case CMD_READ:          rw(io, 0, 0); break;
    case CMD_WRITE:
    case TD_FORMAT:         rw(io, 1, 0); break;
    case TD_READ64:
    case NSCMD_TD_READ64:   rw(io, 0, 1); break;
    case TD_WRITE64:
    case TD_FORMAT64:
    case NSCMD_TD_WRITE64:
    case NSCMD_TD_FORMAT64: rw(io, 1, 1); break;
    case HD_SCSICMD:        scsicmd(io); break;
    case TD_GETGEOMETRY:    geometry(io); break;
    case GV_PROBE:          probe(io); break;
    case GV_SYNC:
        if (io->io_Length < 2) { syncwant[un->id] = (UBYTE)io->io_Length; sync_set(un, io->io_Length); }
        else if (io->io_Length > 2)
            asynctp[un->id] = io->io_Length == 4 ? ASYNC_TP :
                              io->io_Length >= 0x12 && io->io_Length <= 0x17 ? (UBYTE)(io->io_Length << 4) & 0x70 : 0;
        io->io_Actual = syncreg[un->id] | (ULONG)syncper[un->id] << 8 | (ULONG)syncoff[un->id] << 16 |
                        (ULONG)asynctp[un->id] << 16 | 1UL << 27 |
                        (ULONG)(syncwant[un->id] != 0) << 24 | (ULONG)(asynctp[un->id] != 0) << 25 | 1UL << 26 |
                        (ULONG)syncres[un->id] << 28;
        break;
    case TD_CHANGESTATE:
        io->io_Actual = medium_in(un) ? 0 : 1;  /* 0 = a disk is in */
        break;
    case TD_EJECT: {
        UBYTE cdb[6] = { 0x1b, 0, 0, 0, (UBYTE)(io->io_Length ? 2 : 3), 0 };   /* START STOP UNIT */
        ULONG got;
        if (unit_cmd(un, cdb, 6, NULL, 0, 0, &got) != 0) io->io_Error = TDERR_NotSpecified;
        break;
    }
    case TD_MOTOR:
        io->io_Actual = 1;
        break;
    case CMD_UPDATE: {
        /* the drive's write cache: SYNCHRONIZE CACHE; a drive without it
         * answers ILLEGAL REQUEST (nothing to flush), the sense is cleared */
        UBYTE cdb[10] = { 0x35, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
        ULONG got;
        if (!(un->removable && un->medium == 2) && unit_cmd(un, cdb, 10, NULL, 0, 0, &got) == 2)
            request_sense(un, sense_buf, 18, &got);
        io->io_Actual = 0;
        break;
    }
    case NSCMD_DEVICEQUERY: {
        struct NSDeviceQueryResult *q = (struct NSDeviceQueryResult *)io->io_Data;
        if (!q || io->io_Length < 16) { io->io_Error = IOERR_BADLENGTH; break; }
        q->nsdqr_DevQueryFormat = 0;
        q->nsdqr_SizeAvailable = 16;
        q->nsdqr_DeviceType = NSDEVTYPE_TRACKDISK;
        q->nsdqr_DeviceSubType = 0;
        q->nsdqr_SupportedCommands = (UWORD *)supported;
        io->io_Actual = 16;
        break;
    }
    case CMD_RESET:
        /* the chip starts over, and the unit reads its capacity again (the
         * WD33C93 has no SCSI bus reset of its own) */
        chip_take();
        wd_reset();
        chip_busy = 0;
        un->bsize = 0;
        io->io_Actual = 0;
        break;
    case CMD_CLEAR: case CMD_STOP: case CMD_START: case CMD_FLUSH:
    case TD_SEEK: case TD_SEEK64: case NSCMD_TD_SEEK64: case TD_REMOVE:
        io->io_Actual = 0;
        break;
    case TD_ADDCHANGEINT:
        /* the request stays with us until TD_REMCHANGEINT or AbortIO */
        Forbid();
        AddTail(&un->chgints, &io->io_Message.mn_Node);
        Permit();
        return;
    case TD_REMCHANGEINT: {
        struct Node *n, *next;
        Forbid();
        for (n = un->chgints.lh_Head; (next = n->ln_Succ); n = next) {
            struct IOStdReq *add = (struct IOStdReq *)n;
            if (add->io_Data == io->io_Data) {
                Remove(n);
                if (add != io) { add->io_Error = 0; ReplyMsg(&add->io_Message); }
                break;
            }
        }
        Permit();
        io->io_Actual = 0;
        break;
    }
    case TD_CHANGENUM:      io->io_Actual = un->changes; break;
    case TD_PROTSTATUS:     io->io_Actual = un->wp; break;
    case TD_GETDRIVETYPE:   io->io_Actual = DRIVE3_5; break;
    case TD_GETNUMTRACKS:   io->io_Actual = un->blocks / 32; break;
    default:                io->io_Error = IOERR_NOCMD; break;
    }
    reply(io);
}

/* ---- removable media ---------------------------------------------------- */

/* TEST UNIT READY: 1 = a medium is in. A UNIT ATTENTION counts as a change too. */
static int medium_in(struct GVUnit *un)
{
    UBYTE cdb[6] = { 0, 0, 0, 0, 0, 0 };
    ULONG got;
    int st = unit_cmd(un, cdb, 6, NULL, 0, 0, &got), in, ua = 0, k;
    /* a drive may queue several UNIT ATTENTIONs for one event; each REQUEST
     * SENSE clears one */
    for (k = 0; st == 2 && k < 4; k++) {
        request_sense(un, sense_buf, 18, &got);
        if ((sense_buf[2] & 0x0f) != 0x06) break;
        ua = 1;
        st = unit_cmd(un, cdb, 6, NULL, 0, 0, &got);
    }
    in = st == 0;
    if ((UBYTE)(in ? 1 : 2) != un->medium || (ua && !un->quiet)) {
        if (un->medium || ua) fire_change(un);
        un->medium = in ? 1 : 2;
    }
    return in;
}

static void fire_change(struct GVUnit *un)
{
    struct Node *n;
    un->changes++;
    un->bsize = 0;                              /* READ CAPACITY again: a new disc */
    un->quiet = 2;
    Forbid();
    for (n = un->chgints.lh_Head; n->ln_Succ; n = n->ln_Succ)
        Cause((struct Interrupt *)((struct IOStdReq *)n)->io_Data);
    Permit();
}

#define POLL_SECS 2
static void poll_units(void)
{
    int i;
    ticks++;
    for (i = 0; i < MAX_UNITS; i++) {
        struct GVUnit *un = units[i];
        if (un && un->quiet) un->quiet--;
        if (un && un->removable && un->chgints.lh_Head->ln_Succ)
            medium_in(un);
    }
}

/* GV_PROBE: a unit's first open. An id that did not answer is not selected
 * again for a few seconds: HDToolBox opens every id with every LUN, twice. */
static void probe(struct IOStdReq *io)
{
    ULONG unitnum = io->io_Offset;
    int id = unitnum % 10, r;
    struct GVUnit *un;

    io->io_Data = NULL;
    if (absent_at[id] && ticks + 1 - absent_at[id] < 2) return;
    absent_at[id] = 0;
    if (!(un = AllocMem(sizeof(*un), MEMF_PUBLIC | MEMF_CLEAR))) return;
    un->id = (UBYTE)id;
    un->lun = (UBYTE)(unitnum / 10);
    un->u.unit_MsgPort.mp_Node.ln_Type = NT_MSGPORT;
    un->u.unit_MsgPort.mp_Flags = PA_IGNORE;
    NEWLIST(&un->chgints);
    r = unit_probe(un);
    if (r <= 0) {
        if (r < 0) absent_at[id] = ticks + 1;
        FreeMem(un, sizeof(*un));
        return;
    }
    if (dev_is_disk(un->devtype)) asynctp[id] = ASYNC_TP;   /* here, not in unit_probe: a later probe keeps gvsync SLOW */
    units[unitnum] = un;
    io->io_Data = un;
}

/* ---- the driver task ---------------------------------------------------- */

static struct Task *opener_task;
static UBYTE task_ok;

static void task_main(void)
{
    struct MsgPort *port, *tport = NULL, *mport;
    struct timerequest *tr = NULL;
    struct IOStdReq *io;
    ULONG tmask = 0;
    BYTE sig = AllocSignal(-1), isig = AllocSignal(-1), topen = -1;

    port = sig >= 0 && isig >= 0 ? (struct MsgPort *)AllocMem(sizeof(struct MsgPort), MEMF_PUBLIC | MEMF_CLEAR) : NULL;
    mport = port ? CreateMsgPort() : NULL;
    tmo = mport ? (struct timerequest *)CreateIORequest(mport, sizeof(*tmo)) : NULL;
    if (tmo && !bounce) bounce = AllocMem(BOUNCE_ALLOC, MEMF_24BITDMA | MEMF_PUBLIC);    /* kept for good */
    if (tmo && bounce) topen = OpenDevice((STRPTR)"timer.device", UNIT_VBLANK, (struct IORequest *)tmo, 0);
    if (topen == 0) {
        port->mp_Node.ln_Type = NT_MSGPORT;
        port->mp_Flags = PA_SIGNAL;
        port->mp_SigBit = sig;
        port->mp_SigTask = FindTask(NULL);
        NEWLIST(&port->mp_MsgList);
        intmask = 1UL << isig;
        tmomask = 1UL << mport->mp_SigBit;
        task = FindTask(NULL);
        if (board_up()) {
            tmo->tr_node.io_Command = TR_ADDREQUEST;    /* the watchdog */
            tmo->tr_time.tv_secs = 1;
            tmo->tr_time.tv_micro = 0;
            SendIO((struct IORequest *)tmo);
            /* the poll timer (no timer: no change notification, the rest works) */
            tport = CreateMsgPort();
            tr = tport ? (struct timerequest *)CreateIORequest(tport, sizeof(*tr)) : NULL;
            if (tr && OpenDevice((STRPTR)"timer.device", UNIT_VBLANK, (struct IORequest *)tr, 0) == 0) {
                tmask = 1UL << tport->mp_SigBit;
                tr->tr_node.io_Command = TR_ADDREQUEST;
                tr->tr_time.tv_secs = POLL_SECS;
                tr->tr_time.tv_micro = 0;
                SendIO((struct IORequest *)tr);
            } else
                tr = NULL;
            cmdport = port;
            task_ok = 1;
        }
    }
    Signal(opener_task, SIGF_SINGLE);
    if (!task_ok) {
        /* no board (or no memory): everything goes again and the task ends */
        task = NULL;
        if (topen == 0) CloseDevice((struct IORequest *)tmo);
        if (tmo) DeleteIORequest((struct IORequest *)tmo);
        if (mport) DeleteMsgPort(mport);
        if (port) FreeMem(port, sizeof(struct MsgPort));
        tmo = NULL;
        return;
    }
    for (;;) {
        ULONG got = Wait((1UL << sig) | tmask | tmomask);
        if (got & tmomask) watchdog();
        if (tr && (got & tmask) && GetMsg(tport)) {
            task_busy = 1;
            poll_units();
            tr->tr_node.io_Command = TR_ADDREQUEST;
            tr->tr_time.tv_secs = POLL_SECS;
            tr->tr_time.tv_micro = 0;
            SendIO((struct IORequest *)tr);
        }
        while ((io = (struct IOStdReq *)GetMsg(port))) {
            /* no fast-path request from here to the end of this one: between
             * a CHECK CONDITION and its REQUEST SENSE the chip is free, and a
             * read slipped in there by another task cleared the sense data */
            task_busy = 1;
            if (io->io_Command == 0xffff) {     /* our own "stop" */
                if (tr) {
                    AbortIO((struct IORequest *)tr);
                    WaitIO((struct IORequest *)tr);
                    CloseDevice((struct IORequest *)tr);
                    DeleteIORequest((struct IORequest *)tr);
                }
                if (tport) DeleteMsgPort(tport);
                board_down();
                AbortIO((struct IORequest *)tmo);
                WaitIO((struct IORequest *)tmo);
                CloseDevice((struct IORequest *)tmo);
                DeleteIORequest((struct IORequest *)tmo);
                DeleteMsgPort(mport);
                Forbid();
                cmdport = NULL;
                task = NULL;
                task_ok = 0;
                task_busy = 0;
                FreeMem(port, sizeof(struct MsgPort));
                ReplyMsg(&io->io_Message);
                RemTask(NULL);
            }
            /* a request queued here completes after the fast path's one in
             * flight (it was started earlier; its ISR signals us) */
            while (fast_io) task_wait();
            perform(io);
        }
        task_busy = 0;
    }
}

static int start_task(void)
{
    static struct Task *tc;         /* kept once the task has run: a few KB, no leak per restart */
    UBYTE *stack;
    if (cmdport) return 1;
    if (noboard) return 0;
    if (!tc) tc = AllocMem(sizeof(*tc) + 4096, MEMF_PUBLIC);
    if (!tc) return 0;
    memset(tc, 0, sizeof(*tc));
    stack = (UBYTE *)(tc + 1);
    tc->tc_Node.ln_Type = NT_TASK;
    tc->tc_Node.ln_Name = (char *)gv_devname;
    tc->tc_Node.ln_Pri = 2;
    tc->tc_SPLower = stack;
    tc->tc_SPUpper = stack + 4096;
    tc->tc_SPReg = tc->tc_SPUpper;
    NEWLIST(&tc->tc_MemEntry);
    opener_task = FindTask(NULL);
    SetSignal(0, SIGF_SINGLE);
    if (!AddTask(tc, (APTR)task_main, NULL)) return 0;
    Wait(SIGF_SINGLE);
    return cmdport != NULL;
}

/* send a request to the task and wait for it (from an opener's context) */
static void to_task(struct IOStdReq *io)
{
    struct MsgPort *rp = CreateMsgPort();
    if (!rp) { io->io_Error = IOERR_OPENFAIL; return; }
    io->io_Message.mn_ReplyPort = rp;
    io->io_Message.mn_Length = sizeof(*io);
    io->io_Flags = 0;
    PutMsg(cmdport, &io->io_Message);
    WaitPort(rp);
    GetMsg(rp);
    DeleteMsgPort(rp);
}

static void stop_task(void)
{
    struct IOStdReq quit;
    if (!cmdport) return;
    memset(&quit, 0, sizeof(quit));
    quit.io_Command = 0xffff;
    to_task(&quit);
}

static int gv_ours(struct Unit *u)
{
    int i;
    if (!u) return 0;
    for (i = 0; i < MAX_UNITS; i++)
        if (units[i] && u == &units[i]->u) return 1;
    return 0;
}

/* ---- device vectors ----------------------------------------------------- */

void gv_open(REG(a1, struct IOStdReq *io), REG(d0, ULONG unitnum), REG(d1, ULONG flags),
             REG(a6, struct Device *dev))
{
    struct GVUnit *un;
    int id = unitnum % 10, lun = unitnum / 10;

    dev->dd_Library.lib_OpenCnt++;          /* no expunge while we may Wait() */
    ObtainSemaphore(&openlock);
    io->io_Error = IOERR_OPENFAIL;
    /* the task, when it can start; without one (the ROM's mount, strap
     * opening the boot partition before timer.device is up, ...) the
     * driver works in the caller's context, polling, as at boot. The next
     * open tries the task again. */
    if (!romboot) start_task();
    if (!cmdport && !board_ready && !board_init(NULL)) goto out;
    io->io_Error = TDERR_BadUnitNum;
    if (id > 6 || lun > 7) goto out;
    if (!(un = units[unitnum])) {
        struct IOStdReq p;
        memset(&p, 0, sizeof(p));
        p.io_Command = GV_PROBE;
        p.io_Offset = unitnum;
        if (cmdport) to_task(&p); else probe(&p);
        if (!(un = p.io_Data)) goto out;
    }
    un->u.unit_OpenCnt++;
    io->io_Unit = &un->u;
    io->io_Error = 0;
    dev->dd_Library.lib_OpenCnt++;
    dev->dd_Library.lib_Flags &= ~LIBF_DELEXP;
out:
    ReleaseSemaphore(&openlock);
    dev->dd_Library.lib_OpenCnt--;
}

static BPTR do_expunge(struct Device *dev)
{
    BPTR seg;
    int i;
    if (dev->dd_Library.lib_OpenCnt) { dev->dd_Library.lib_Flags |= LIBF_DELEXP; return 0; }
    stop_task();
    if (cmdport) { dev->dd_Library.lib_Flags |= LIBF_DELEXP; return 0; }   /* the task could not be told (no memory): it and its interrupt server live on */
    for (i = 0; i < MAX_UNITS; i++)
        if (units[i]) { FreeMem(units[i], sizeof(struct GVUnit)); units[i] = NULL; }
    seg = seglist;
    Remove(&dev->dd_Library.lib_Node);
    FreeMem((UBYTE *)dev - dev->dd_Library.lib_NegSize,
            dev->dd_Library.lib_NegSize + dev->dd_Library.lib_PosSize);
    return seg;
}

BPTR gv_close(REG(a1, struct IOStdReq *io), REG(a6, struct Device *dev))
{
    struct GVUnit *un = gv_ours(io->io_Unit) ? (struct GVUnit *)io->io_Unit : NULL;
    io->io_Device = (struct Device *)-1;
    io->io_Unit = (struct Unit *)-1;
    if (un) un->u.unit_OpenCnt--;
    if (!--dev->dd_Library.lib_OpenCnt && (dev->dd_Library.lib_Flags & LIBF_DELEXP))
        return do_expunge(dev);
    return 0;
}

BPTR gv_expunge(REG(a6, struct Device *dev))
{
    return do_expunge(dev);
}

ULONG gv_null(void) { return 0; }

/* The fast path's start: a read or write of whole blocks, one command's
 * worth, into a buffer the DMA reaches, on a fixed disk we know, while the
 * chip is idle - programmed here in the caller's context; the ISR finishes
 * it. 0 = not for the fast path (the task takes it). A 68040/060 is left
 * out: its copyback cache wants CachePostDMA over the buffer, too long for
 * an interrupt. */
static int fast_start(struct IOStdReq *io)
{
    struct GVUnit *un = (struct GVUnit *)io->io_Unit;
    struct SCSICmd *sc = NULL;
    ULONG hi = 0, lo = io->io_Offset, len = io->io_Length, lba, nblk, bs, b;
    UBYTE *data = io->io_Data, cdb[10];
    int out, sh = 0, i;

    if (copyback || !cmdport) return 0;
    switch (io->io_Command) {
    case CMD_READ:                                  out = 0; break;
    case TD_READ64:  case NSCMD_TD_READ64:  hi = io->io_Actual; out = 0; break;
    case CMD_WRITE:                                 out = 1; break;
    case TD_WRITE64: case NSCMD_TD_WRITE64: hi = io->io_Actual; out = 1; break;
    case HD_SCSICMD:
        /* direct SCSI (PFS3's PDS mode, say): a READ(10) or WRITE(10) from
         * the program, with its own data; the target checks the range */
        sc = (struct SCSICmd *)io->io_Data;
        if (len < sizeof(*sc) || !sc || sc->scsi_CmdLength != 10 || !sc->scsi_Command ||
            (sc->scsi_Command[0] != 0x28 && sc->scsi_Command[0] != 0x2a) || sc->scsi_Length > 0xffffff)
            return 0;
        out = !(sc->scsi_Flags & SCSIF_READ);
        if ((sc->scsi_Command[0] == 0x2a) != out) return 0;
        data = (UBYTE *)sc->scsi_Data;
        len = sc->scsi_Length;
        if (!len || ((ULONG)data & 1) || (ULONG)data + len > DMA_LIMIT) return 0;
        memcpy(cdb, sc->scsi_Command, 10);
        goto go;
    default: return 0;
    }
    if (un->removable || !(bs = un->bsize) || !un->blocks || (bs & (bs - 1)))
        return 0;
    if (!len || len % bs || len > CHUNK || ((ULONG)data & 1) || (ULONG)data + len > DMA_LIMIT || lo % bs)
        return 0;
    for (b = bs; b > 1; b >>= 1) sh++;
    if (hi >> sh) return 0;
    lba = (lo >> sh) | (hi << (32 - sh));
    nblk = len / bs;
    if (nblk > 0xffff || lba >= un->blocks || nblk > un->blocks - lba) return 0;
    cdb[0] = out ? 0x2a : 0x28; cdb[1] = 0;
    cdb[2] = (UBYTE)(lba >> 24); cdb[3] = (UBYTE)(lba >> 16); cdb[4] = (UBYTE)(lba >> 8); cdb[5] = (UBYTE)lba;
    cdb[6] = 0; cdb[7] = (UBYTE)(nblk >> 8); cdb[8] = (UBYTE)nblk; cdb[9] = 0;
go:
    /* only when nothing is queued or running: requests complete in the
     * order they were given (a flush or an update stays behind the
     * reads and writes before it) */
    Disable();
    if (fast_io || chip_busy || task_busy || need_reset || cmdport->mp_MsgList.lh_Head->ln_Succ ||
        (SASR & (ASR_BSY | ASR_CIP))) { Enable(); return 0; }
    fast_io = io;
    fast_sc = sc;
    fast_len = len;
    fast_out = (UBYTE)out;
    fast_t0 = wd_secs;
    dma_go(data, out);
    wd_w(WD_OWN_ID, 10);
    for (i = 0; i < 12; i++) wd_w(WD_CDB1 + i, i < 10 ? cdb[i] : 0);
    wd_w(WD_TARGET_LUN, un->lun);
    wd_w(WD_DEST_ID, out ? un->id : un->id | DID_DPD);
    wd_w(WD_SYNC, syncreg[un->id] ? syncreg[un->id] : asynctp[un->id]);
    wd_w(WD_CONTROL, CTL_DMA | CTL_EDI | (syncreg[un->id] ? CTL_HSP : 0));
    set_tc(len);
    stats.cmds++;
    wd_w(WD_PHASE, 0);
    wd_w(WD_COMMAND, CMD_SEL_ATN_XFER);
    Enable();
    return 1;
}

void gv_beginio(REG(a1, struct IOStdReq *io), REG(a6, struct Device *dev))
{
    io->io_Message.mn_Node.ln_Type = NT_MESSAGE;
    io->io_Error = 0;
    if (io->io_Command == GV_STATS) {
        if (io->io_Data && io->io_Length >= sizeof(stats)) {
            memcpy(io->io_Data, &stats, sizeof(stats));
            io->io_Actual = sizeof(stats);
        }
        memset(&stats, 0, sizeof(stats));
        reply(io);
        return;
    }
    if (io->io_Command == GV_PROBE || !gv_ours(io->io_Unit)) {
        io->io_Error = io->io_Command == GV_PROBE ? IOERR_NOCMD : TDERR_BadUnitNum;
        reply(io);
        return;
    }
    if (io->io_Command == TD_ADDCHANGEINT)
        io->io_Flags &= ~IOF_QUICK;         /* it stays with us until TD_REMCHANGEINT */
    if (needs_task(io->io_Command) && cmdport) {
        io->io_Flags &= ~IOF_QUICK;
        if (fast_start(io)) return;
        PutMsg(cmdport, &io->io_Message);
        return;
    }
    perform(io);                            /* quick: answered here */
}

LONG gv_abortio(REG(a1, struct IOStdReq *io), REG(a6, struct Device *dev))
{
    /* a TD_ADDCHANGEINT request is the only one that waits; the rest finish */
    if (io->io_Command == TD_ADDCHANGEINT && gv_ours(io->io_Unit)) {
        struct GVUnit *un = (struct GVUnit *)io->io_Unit;
        struct Node *n;
        int pending = 0;
        Forbid();
        for (n = un->chgints.lh_Head; n->ln_Succ; n = n->ln_Succ)
            if (n == &io->io_Message.mn_Node) { Remove(n); pending = 1; break; }
        Permit();
        if (pending) {
            io->io_Error = IOERR_ABORTED;
            ReplyMsg(&io->io_Message);
        }
    }
    return 0;
}

/* The ROM's boot-time mount, called by rom/diag.S through the device
 * structure right after Init: every drive's RDB partitions go on the boot
 * list, with polled I/O and no task (exec may not Wait() yet). A file
 * system the RDB carries (PFS3, say) is loaded from its LSEG blocks and
 * put in FileSystem.resource, which we create if we are first. */
#define RM_PRINTF(...)
#define RM_FS_LOADED() stats.romfs++
static ULONG rom_rdbflags;          /* rdb_Flags of the drive the ROM's mount is at */
#define RM_RDB_FLAGS(f) (rom_rdbflags = (f))
#define CD_DOSTYPE 0x43443031UL     /* 'CD01': CDFileSystem's entry in FileSystem.resource */
#define RM_ALSO_FS CD_DOSTYPE
#include "rdbmountcore.h"

struct GVDevice { struct Device dd; void (*rommount)(struct ConfigDev *cd); };

static int starts(const UBYTE *p, const char *s)
{
    while (*s) if (*p++ != (UBYTE)*s++) return 0;
    return 1;
}

#include "../romcdfs/cdfs.c"

/* The ROM's mount, a CD-ROM drive: a boot node (CD0, CD1, ...) when the
 * disc in it is a bootable Amiga one - the System ID of its ISO 9660
 * primary volume descriptor is "CDTV" or "AMIGA BOOT", as on CDTV, CD32 and
 * AmigaOS 3.2 discs. Its file system is the one Kickstart has for 'CD01',
 * or the CDFileSystem an RDB of a drive on this board carries, or else the
 * small one in here (romcdfs/cdfs.c). Any
 * other disc is left to the system's own CD0. The node is as OS 3.2's
 * DOSDrivers/CD0, with boot priority -1: a hard disk partition (0 as a
 * rule) boots first, the CD when there is none, or when it is picked in
 * Kickstart's boot menu. */
static void rom_cd(struct ExpansionBase *ExpansionBase, struct GVUnit *un, int n)
{
    struct FileSysEntry *fse = rm_fs_find(SysBase, CD_DOSTYPE);
    struct DeviceNode *dn;
    UBYTE cdb[10], *s = bounce;
    char name[4];
    ULONG got, lba, pkt[4 + 17];

    if (un->bsize != 2048) return;                      /* no disc */
    for (lba = 16; ; lba++) {                           /* the volume descriptors: the primary one */
        memset(cdb, 0, sizeof(cdb));
        cdb[0] = 0x28; cdb[5] = (UBYTE)lba; cdb[8] = 1;
        if (lba == 32 || unit_cmd(un, cdb, 10, s, 2048, 0, &got) != 0 || got != 2048 ||
            !starts(s + 1, "CD001") || s[0] == 255)
            return;
        if (s[0] == 1) break;
    }
    if (!starts(s + 8, "CDTV") && !starts(s + 8, "AMIGA BOOT")) return;
    name[0] = 'C'; name[1] = 'D'; name[2] = (char)('0' + n); name[3] = 0;
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = (ULONG)name;
    pkt[1] = (ULONG)gv_devname;
    pkt[2] = un->id + 10 * un->lun;
    pkt[4 + DE_TABLESIZE] = DE_DOSTYPE;
    pkt[4 + DE_SIZEBLOCK] = 2048 / 4;
    pkt[4 + DE_NUMHEADS] = 1;
    pkt[4 + DE_SECSPERBLK] = 1;
    pkt[4 + DE_BLKSPERTRACK] = 1;
    pkt[4 + DE_NUMBUFFERS] = 5;
    pkt[4 + DE_MAXTRANSFER] = 0x100000;
    pkt[4 + DE_MASK] = 0x7ffffffe;
    pkt[4 + DE_BOOTPRI] = (ULONG)-1;
    pkt[4 + DE_DOSTYPE] = CD_DOSTYPE;
    if (!(dn = (struct DeviceNode *)MakeDosNode(pkt))) return;
    dn->dn_StackSize = 2000;
    if (fse)
        rm_fs_patch(dn, fse);
    else {
        /* ours: a segment that is one jump into the driver, for every drive */
        static BPTR seg;
        if (!seg) seg = cdfs_seglist();
        dn->dn_SegList = seg;
        dn->dn_GlobalVec = -1;
        dn->dn_StackSize = 8192;
    }
    if (AddBootNode(-1, ADNF_STARTPROC, dn, NULL)) stats.rommounted++;
}

/* Kickstart 3.2's boot menu restarts the machine when "Boot" is clicked and
 * takes the picked boot device up after that restart (seen in an emulator,
 * and on an A500: 1.0.1's CD0 was gone by then, the right button no longer
 * being held, and the hard disk booted). So a CD0 made for the menu leaves
 * a note for the next start: a resident tag that does nothing, kept by exec
 * over the reset like any KickTag. The next start finds it, makes CD0 once
 * more and takes the note away again, so a later start is as usual. */
struct CdNote {
    struct MemList ml;                  /* one entry: this block */
    struct Resident rt;
    ULONG tags[2];
    char name[12];
};
static const char cdnote_name[] = "gvpscsi.cd0";

static void cdnote_leave(void)
{
    /* MEMF_KICK: memory exec has again right after a reset; from the top,
     * as low chip memory is used by exec itself before it gets to the tags
     * (a note at $1020 hung the restart) */
    struct CdNote *n = AllocMem(sizeof(*n), MEMF_KICK | MEMF_REVERSE | MEMF_CLEAR);
    int k;
    if (!n) return;
    for (k = 0; k < (int)sizeof(cdnote_name); k++) n->name[k] = cdnote_name[k];
    n->ml.ml_NumEntries = 1;
    n->ml.ml_ME[0].me_Addr = n;
    n->ml.ml_ME[0].me_Length = sizeof(*n);
    n->rt.rt_MatchWord = RTC_MATCHWORD;
    n->rt.rt_MatchTag = &n->rt;
    n->rt.rt_EndSkip = &n->rt + 1;
    n->rt.rt_Name = n->name;
    n->rt.rt_IdString = n->name;
    n->tags[0] = (ULONG)&n->rt;
    Forbid();
    n->ml.ml_Node.ln_Succ = SysBase->KickMemPtr;
    if (SysBase->KickTagPtr) n->tags[1] = (ULONG)SysBase->KickTagPtr | 0x80000000UL;
    SysBase->KickMemPtr = n;
    SysBase->KickTagPtr = n->tags;
    SysBase->KickCheckSum = (APTR)SumKickData();
    Permit();
}

/* The note is taken off exec's lists when it is the first one there. On
 * the start after the menu it is not yet: the menu's own tag is on top of
 * it until "bootmenu" has run, so this is tried again after that (cd_late) */
static struct CdNote *notep;

static void cdnote_unlink(void)
{
    struct CdNote *n = notep;
    Forbid();
    if (n && SysBase->KickMemPtr == (APTR)n && SysBase->KickTagPtr == (APTR)n->tags) {
        SysBase->KickMemPtr = n->ml.ml_Node.ln_Succ;
        SysBase->KickTagPtr = (APTR)(n->tags[1] & 0x7fffffffUL);
        SysBase->KickCheckSum = (APTR)SumKickData();
        notep = NULL;
        /* the block stays allocated for this start: exec's list of residents
         * still points into it */
    }
    Permit();
}

/* 1 = the start before this one left the note */
static int cdnote_take(void)
{
    struct Resident *rt = FindResident((STRPTR)cdnote_name);
    if (!rt) return 0;
    notep = (struct CdNote *)((UBYTE *)rt - sizeof(struct MemList));
    cdnote_unlink();
    return 1;
}

static struct ConfigDev *rom_cdv;       /* the board the ROM mounted from */
static UBYTE rom_cdmask;                /* ids of CD-ROM drives not looked at for a CD0 yet */

/* 3.2's AddBootNode leaves the node with ln_Type 0, ADNF_STARTPROC in
 * bn_Flags and the partition's name in ln_Name, and strap passes it over;
 * GVP's 4.15 (and strap's own floppy nodes) carry NT_BOOTNODE, no flags and
 * the board's ConfigDev. Ours get the same */
static void rom_fixnodes(struct ExpansionBase *ExpansionBase)
{
    struct BootNode *bn;
    Forbid();
    for (bn = (struct BootNode *)ExpansionBase->MountList.lh_Head; bn->bn_Node.ln_Succ;
         bn = (struct BootNode *)bn->bn_Node.ln_Succ) {
        struct DeviceNode *dn = (struct DeviceNode *)bn->bn_DeviceNode;
        struct FileSysStartupMsg *f = dn && (ULONG)dn->dn_Startup > 0x1000 ? (struct FileSysStartupMsg *)BADDR(dn->dn_Startup) : NULL;
        const UBYTE *nm = f ? (const UBYTE *)BADDR(f->fssm_Device) : NULL;
        int k, same = nm && (nm[0] == 14 || nm[0] == 15);     /* MakeDosNode's copy counts the NUL */
        for (k = 0; same && k < 14; k++) if (nm[1 + k] != gv_devname[k]) same = 0;
        if (!same) continue;
        bn->bn_Node.ln_Type = NT_BOOTNODE;
        bn->bn_Node.ln_Name = (char *)rom_cdv;
        bn->bn_Flags = 0;
    }
    Permit();
}

/* CD0.. for the CD-ROM drives with a bootable disc; with "leave" also the
 * note for the start after the boot menu's */
static void rom_cds(struct ExpansionBase *ExpansionBase, int leave)
{
    ULONG had = stats.rommounted;
    int id, n = 0;
    for (id = 0; id <= 6; id++)
        if (rom_cdmask & (1 << id)) rom_cd(ExpansionBase, units[id], n++);
    rom_cdmask = 0;
    if (leave && stats.rommounted != had) cdnote_leave();
}

/* The right button is looked at once, when this ROM is called: early, and
 * easy to miss (an A500 showed the menu without CD0 that way, twice). So
 * Kickstart's "bootmenu" gets company in exec's list of modules still to
 * be started: this, right before it and right after it. Before: both
 * buttons held now mean the menu is about to open, and CD0 is made for it
 * if it was not. After (the menu was not wanted, or its restart is done):
 * the note is taken off. */
static struct {
    struct Resident rt;
    ULONG arr[4];
} late;
static UBYTE late_n;

static void cd_late(void)
{
    struct ExpansionBase *ExpansionBase;
    if (late_n++) { cdnote_unlink(); return; }
    if (!rom_cdmask) return;
    *(volatile UWORD *)0xDFF034UL = 0xff00;
    spin(250);
#ifndef CDLATE_TEST                     /* test build: as if both buttons were held, on a start without a note */
    if ((*(volatile UBYTE *)0xBFE001UL & 0x40) || (*(volatile UWORD *)0xDFF016UL & 0x0400)) return;
#else
    if (notep) return;
#endif
    if (!(ExpansionBase = (struct ExpansionBase *)OpenLibrary((STRPTR)"expansion.library", 36))) return;
    romboot = 1;
    rom_cds(ExpansionBase, 1);
    rom_fixnodes(ExpansionBase);
    romboot = 0;
    memset(absent_at, 0, sizeof(absent_at));
    CloseLibrary((struct Library *)ExpansionBase);
}

static void late_hook(void)
{
    struct Resident *bm = FindResident((STRPTR)"bootmenu");
    ULONG *p = (ULONG *)SysBase->ResModules, v;
    if (!bm) return;
    late.rt.rt_MatchWord = RTC_MATCHWORD;
    late.rt.rt_MatchTag = &late.rt;
    late.rt.rt_EndSkip = &late + 1;
    late.rt.rt_Flags = RTF_COLDSTART;
    late.rt.rt_Pri = -50;
    late.rt.rt_Name = (char *)cdnote_name + 8;
    late.rt.rt_Init = (APTR)cd_late;
    while ((v = *p)) {
        if (v & 0x80000000UL) { p = (ULONG *)(v & 0x7fffffffUL); continue; }
        if (v == (ULONG)bm) {
            late.arr[0] = late.arr[2] = (ULONG)&late.rt;
            late.arr[1] = v;
            late.arr[3] = (ULONG)(p + 1) | 0x80000000UL;
            *p = (ULONG)late.arr | 0x80000000UL;
            return;
        }
        p++;
    }
}

static void gv_rommount(struct ConfigDev *cd)
{
    struct ExpansionBase *ExpansionBase;
    int id, last = 0, rmb, note;
    /* called for every Series II board with this ROM (rom/diag.S): the first
     * one whose chip answers is mounted, the rest find that done */
    if (board_ready) return;
    /* the left mouse button alone held at power-on (CIA-A PRA bit 6, low):
     * not this time. Nothing is mounted and the board is left alone; the
     * device is there, so the drives can still be mounted by hand
     * afterwards. With the right button too (POTGO's pins driven high,
     * then POTINP bit 10 low) it is Kickstart's boot menu that is wanted,
     * and that needs the drives. */
    *(volatile UWORD *)0xDFF034UL = 0xff00;
    spin(250);
    rmb = !(*(volatile UWORD *)0xDFF016UL & 0x0400);
    if (!(*(volatile UBYTE *)0xBFE001UL & 0x40) && !rmb) { stats.romstep = 9; return; }
    note = cdnote_take();
#ifdef CDNOTE_TEST                      /* test build: the first start is one with the button held */
    rmb = !note;
#endif
    romboot = 1;
    rom_cdv = cd;
    stats.romstep = 1;
    if (!bounce) bounce = AllocMem(BOUNCE_ALLOC, MEMF_24BITDMA | MEMF_PUBLIC);
    if (bounce) stats.romstep = 2;
    if (bounce && board_init(cd)) stats.romstep = 3;
    if (stats.romstep == 3 &&
        (ExpansionBase = (struct ExpansionBase *)OpenLibrary((STRPTR)"expansion.library", 36))) {
        stats.romstep = 4;
        for (id = 0; id <= 6; id++) {
            struct IOStdReq p;
            struct GVUnit *un;
            LONG r;
            /* "last disk" in an RDB (RDBFF_LAST, RDBFF_LASTTID): no disk
             * after it is mounted. The ids are still asked, for CD-ROM
             * drives (250 ms of selection time-out for each empty one) */
            memset(&p, 0, sizeof(p));
            p.io_Offset = id;
            probe(&p);                                  /* the unit stays, for the opens to come */
            if (!(un = p.io_Data)) continue;
            if (un->devtype == 5) { rom_cdmask |= 1 << id; continue; }
            if (last || !dev_is_disk(un->devtype)) continue;    /* no RDB to look for on a network adapter */
            rom_rdbflags = 0;
            r = rm_mount_unit(SysBase, NULL, ExpansionBase, gv_devname, id, FALSE, NULL);
            if (r > 0) stats.rommounted += r;
            if (rom_rdbflags & 5) last = 1;
        }
        /* the CD-ROM drives, once every RDB's file systems are loaded: when
         * no partition was found (a blank machine: the install case), or
         * for the boot menu, and then once more on the start after it
         * (cdnote_leave). With partitions and no button the system on
         * the disk mounts its own CD0, and ours would be in its way
         * (Mount: "Device 'CD0:' is already mounted") */
        if (rmb || note || !stats.rommounted) rom_cds(ExpansionBase, rmb);
        stats.romstep = 5;
        rom_fixnodes(ExpansionBase);
        if (rom_cdmask || notep) late_hook();
        CloseLibrary((struct Library *)ExpansionBase);
    }
    romboot = 0;
    memset(absent_at, 0, sizeof(absent_at));
}

static const APTR vectors[] = {
    (APTR)gv_open, (APTR)gv_close, (APTR)gv_expunge, (APTR)gv_null,
    (APTR)gv_beginio, (APTR)gv_abortio, (APTR)-1
};

/* called from start.S with the segment list */
struct Device *gv_init(REG(d0, BPTR seg))
{
    struct Device *dev;
    SysBase = *(struct ExecBase **)4;
    if (SysBase->LibNode.lib_Version < 37) return NULL;     /* CachePreDMA, MEMF_24BITDMA */
    copyback = (SysBase->AttnFlags & AFF_68040) != 0;       /* also set on a 68060 */
    caches = (SysBase->AttnFlags & AFF_68020) != 0;
    dev = (struct Device *)MakeLibrary((APTR)vectors, NULL, NULL, sizeof(struct GVDevice), 0);
    if (!dev) return NULL;
    ((struct GVDevice *)dev)->rommount = gv_rommount;
    seglist = seg;
    InitSemaphore(&openlock);
    dev->dd_Library.lib_Node.ln_Type = NT_DEVICE;
    dev->dd_Library.lib_Node.ln_Name = (char *)gv_devname;
    dev->dd_Library.lib_Flags = LIBF_SUMUSED | LIBF_CHANGED;
    dev->dd_Library.lib_Version = 1;
    dev->dd_Library.lib_Revision = 0;
    dev->dd_Library.lib_IdString = (APTR)gv_idstring;
    gvdev = dev;
    AddDevice(dev);
    return dev;
}
