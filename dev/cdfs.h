/* cdfs.h - a small read-only ISO 9660 file system, inside the driver: the
 * ROM's CD boot uses it when there is no CD file system to be had (none in
 * Kickstart, none in an RDB). Part of GVPSCSI, included by gvp.c.
 * GPL-3.0-only, see LICENSE.
 *
 * Written after reading cdfs.c of fboldog's mtec-mastercard
 * (https://github.com/fboldog/mtec-mastercard), and close to it in design
 * and data structures. That one is based on ODFileSystem
 * (https://github.com/reinauer/ODFileSystem, Copyright (c) 2026 Stefan
 * Reinauer, BSD-2-Clause, see LICENSE.ODFileSystem).
 *
 * Enough to boot from a CD and to read it: plain ISO 9660 names (the ";1"
 * and a trailing "." dropped, compared without case), directories, files
 * and their dates. No Rock Ridge, no Joliet, no audio, nothing written.
 *
 * Discs can be changed: every two seconds the drive is asked (TD_CHANGESTATE,
 * TD_CHANGENUM). A disc taken out leaves the DOS list, or stays there as a
 * volume that is not mounted while it has locks or open files; those get
 * ERROR_DEVICE_NOT_MOUNTED until the same disc (name and date) is back in.
 * Workbench is told with an input event.
 *
 * It is a DOS handler process (cdfs_main, started by DOS through a seglist
 * that jumps here) and reads through gvpscsi.device like any file system:
 * whole sectors straight into the caller's buffer, everything else through
 * one cached sector.
 */
#include <dos/dos.h>
#include <dos/filehandler.h>
#include <devices/input.h>
#include <devices/inputevent.h>

#define CD_SHIFT 11                 /* 2048-byte sectors */
#define CD_SEC   2048UL
#define CD_LIST  (LDF_VOLUMES | LDF_WRITE)

/* a file or directory: its extent, its directory's, and where in that
 * directory its record is */
struct CObj {
    ULONG lba, size;
    ULONG plba, psize;
    ULONG rsec;
    UWORD roff;
    UWORD dir;
};

struct CLock { struct FileLock fl; struct CObj o; };
struct CFile { struct CObj o; ULONG pos; BPTR vol; };

struct CD {
    struct MsgPort *port;           /* the handler's: packets, and the timer's replies */
    struct MsgPort *ioport;
    struct DosLibrary *dos;
    struct IOStdReq io;
    struct timerequest tr;          /* a look at the drive every two seconds */
    UBYTE *buf;                     /* one sector */
    ULONG bufsec;                   /* which, or ~0 */
    struct DosList *vol;            /* NULL: no disc we can read */
    struct DosList *old;            /* the disc before, while it has locks or files */
    struct CObj root;
    ULONG blocks, used, oldused;    /* the disc's size; locks and open files, on vol and on old */
    ULONG changes, tried;           /* TD_CHANGENUM at the mount, and at the last try to */
    ULONG recpos;                   /* cd_rec: where the record it returned is */
};

static ULONG le32(const UBYTE *p) { return p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24); }

static LONG cd_read(struct CD *c, APTR buf, ULONG sec, ULONG n)
{
    c->io.io_Command = CMD_READ;
    c->io.io_Data = buf;
    c->io.io_Length = n << CD_SHIFT;
    c->io.io_Offset = sec << CD_SHIFT;
    return DoIO((struct IORequest *)&c->io);
}

static UBYTE *cd_sec(struct CD *c, ULONG sec)
{
    if (c->bufsec != sec) {
        c->bufsec = ~0UL;
        if (cd_read(c, c->buf, sec, 1)) return NULL;
        c->bufsec = sec;
    }
    return c->buf;
}

/* the next entry of directory d from *pos on ("." and ".." left out), *pos
 * moved past it, c->recpos at it; NULL at the end */
static UBYTE *cd_rec(struct CD *c, const struct CObj *d, ULONG *pos)
{
    for (;;) {
        ULONG p = *pos;
        UBYTE *r;
        if (p >= d->size || !(r = cd_sec(c, d->lba + (p >> CD_SHIFT)))) return NULL;
        r += p & (CD_SEC - 1);
        if (!r[0]) { *pos = (p | (CD_SEC - 1)) + 1; continue; }     /* the rest of the sector is empty */
        *pos = p + r[0];
        if (r[32] == 1 && r[33] <= 1) continue;
        c->recpos = p;
        return r;
    }
}

static ULONG cd_ext(const UBYTE *r) { return le32(r + 2) + r[1]; }   /* past an extended attribute record */

static void cd_obj(struct CObj *o, const struct CObj *d, const UBYTE *r, ULONG p)
{
    struct CObj n;
    n.lba = cd_ext(r);
    n.size = le32(r + 10);
    n.plba = d->lba;
    n.psize = d->size;
    n.rsec = d->lba + (p >> CD_SHIFT);
    n.roff = (UWORD)(p & (CD_SEC - 1));
    n.dir = (r[25] & 2) != 0;
    *o = n;
}

/* a record's name as AmigaDOS shows it; its length (106 at most) */
static int cd_name(const UBYTE *r, UBYTE *out)
{
    int n = r[32], i;
    if (n > 106) n = 106;
    for (i = 0; i < n && r[33 + i] != ';'; i++) out[i] = r[33 + i];
    if (i && out[i - 1] == '.') i--;
    return i;
}

static UBYTE cd_up(UBYTE ch) { return ch >= 'a' && ch <= 'z' ? ch - 32 : ch; }

/* o, a directory, becomes its entry of that name */
static LONG cd_find(struct CD *c, struct CObj *o, const UBYTE *name, int len)
{
    UBYTE nm[108], *r;
    ULONG pos = 0;
    int i;
    if (!o->dir) return ERROR_OBJECT_WRONG_TYPE;
    while ((r = cd_rec(c, o, &pos))) {
        if (cd_name(r, nm) != len) continue;
        for (i = 0; i < len && cd_up(nm[i]) == cd_up(name[i]); i++) ;
        if (i == len) { cd_obj(o, o, r, c->recpos); return 0; }
    }
    return ERROR_OBJECT_NOT_FOUND;
}

/* o becomes the directory it is in; ERROR_OBJECT_NOT_FOUND for the root.
 * A directory's ".." names its parent's extent only: the parent's own
 * record is looked up in the directory above that one. */
static LONG cd_parent(struct CD *c, struct CObj *o)
{
    struct CObj d;
    UBYTE *r;
    ULONG pos = 0, want = o->plba;
    if (o->dir && o->lba == c->root.lba) return ERROR_OBJECT_NOT_FOUND;
    if (want == c->root.lba) { *o = c->root; return 0; }
    if (!(r = cd_sec(c, want))) return ERROR_OBJECT_NOT_FOUND;
    r += r[0];                                          /* its ".." */
    d.lba = cd_ext(r);
    d.size = le32(r + 10);
    while ((r = cd_rec(c, &d, &pos)))
        if ((r[25] & 2) && cd_ext(r) == want) { cd_obj(o, &d, r, c->recpos); return 0; }
    return ERROR_OBJECT_NOT_FOUND;
}

/* o (where the path starts) becomes what the path names. A "volume:" or
 * "assign:" in front is skipped: the lock DOS gave is where it starts. */
static LONG cd_walk(struct CD *c, struct CObj *o, const UBYTE *bstr)
{
    int n = bstr[0], i, a;
    const UBYTE *p = bstr + 1;
    LONG e;
    for (i = 0; i < n; i++)
        if (p[i] == ':') { p += i + 1; n -= i + 1; break; }
    while (n > 0) {
        for (a = 0; a < n && p[a] != '/'; a++) ;
        if ((e = a ? cd_find(c, o, p, a) : cd_parent(c, o))) return e;
        p += a; n -= a;
        if (n) { p++; n--; }
    }
    return 0;
}

/* an ISO date (years since 1900, month, day, hour, minute, second) */
static void cd_date(const UBYTE *d, struct DateStamp *ds)
{
    static const UWORD cum[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    UWORD y = d[0] + 1900;
    ULONG days;
    if (y < 1978 || !d[1] || d[1] > 12) return;
    days = (ULONG)(UWORD)(y - 1978) * 365 + ((y - 1977) >> 2) + cum[d[1] - 1] + d[2] - 1;
    if (d[1] > 2 && !(y & 3)) days++;
    ds->ds_Days = days;
    ds->ds_Minute = d[3] * 60 + d[4];
    ds->ds_Tick = d[5] * 50;
}

static void cd_fib(struct CD *c, const struct CObj *o, struct FileInfoBlock *f)
{
    UBYTE *r;
    memset(f, 0, sizeof(*f));
    f->fib_DirEntryType = f->fib_EntryType = o->dir ? ST_USERDIR : ST_FILE;
    f->fib_Protection = FIBF_WRITE | FIBF_DELETE;
    if (!o->dir) {
        f->fib_Size = o->size;
        f->fib_NumBlocks = (o->size + CD_SEC - 1) >> CD_SHIFT;
    }
    if (o->dir && o->lba == c->root.lba) {
        const UBYTE *nm = (const UBYTE *)BADDR(c->vol->dol_Name);
        f->fib_DirEntryType = f->fib_EntryType = ST_ROOT;
        memcpy(f->fib_FileName, nm, nm[0] + 1);
        f->fib_Date = c->vol->dol_misc.dol_volume.dol_VolumeDate;
    } else if ((r = cd_sec(c, o->rsec))) {
        r += o->roff;
        f->fib_FileName[0] = (UBYTE)cd_name(r, (UBYTE *)f->fib_FileName + 1);
        cd_date(r + 18, &f->fib_Date);
    }
}

static BPTR cd_lock(struct CD *c, const struct CObj *o, LONG mode)
{
    struct CLock *l = AllocMem(sizeof(*l), MEMF_PUBLIC | MEMF_CLEAR);
    if (!l) return 0;
    l->fl.fl_Key = o->lba;
    l->fl.fl_Access = mode;
    l->fl.fl_Task = c->port;
    l->fl.fl_Volume = MKBADDR(c->vol);
    l->o = *o;
    c->used++;
    return MKBADDR(l);
}

static struct CFile *cd_open(struct CD *c, const struct CObj *o)
{
    struct CFile *f = AllocMem(sizeof(*f), MEMF_PUBLIC | MEMF_CLEAR);
    if (f) { f->o = *o; f->vol = MKBADDR(c->vol); c->used++; }
    return f;
}

static LONG cd_readf(struct CD *c, struct CFile *f, UBYTE *buf, LONG len)
{
    LONG done = 0;
    if ((ULONG)len > f->o.size - f->pos) len = f->o.size - f->pos;
    while (len > 0) {
        ULONG sec = f->o.lba + (f->pos >> CD_SHIFT), off = f->pos & (CD_SEC - 1), n;
        if (!off && len >= CD_SEC) {
            n = len & ~(CD_SEC - 1);
            if (cd_read(c, buf, sec, n >> CD_SHIFT)) return -1;
        } else {
            UBYTE *s = cd_sec(c, sec);
            if (!s) return -1;
            n = CD_SEC - off;
            if (n > len) n = len;
            CopyMem(s + off, buf, n);
        }
        buf += n; f->pos += n; len -= n; done += n;
    }
    return done;
}

/* the disc: its primary volume descriptor, the root directory, a volume
 * on the DOS list - the one it had, if it is the disc before come back
 * (its locks are good again). The caller holds the DOS list. */
static void cd_mount(struct CD *c)
{
    struct DosLibrary *DOSBase = c->dos;
    struct DosList *v = c->old;
    struct DateStamp ds;
    UBYTE *s, *r;
    char nm[34];
    ULONG sec;
    int n, i;
    for (sec = 16; ; sec++) {
        if (sec == 32 || !(s = cd_sec(c, sec)) || !starts(s + 1, "CD001") || s[0] == 255) return;
        if (s[0] == 1) break;
    }
    r = s + 156;                                        /* the root directory's record */
    memset(&c->root, 0, sizeof(c->root));
    c->root.lba = c->root.plba = cd_ext(r);
    c->root.size = c->root.psize = le32(r + 10);
    c->root.dir = 1;
    c->blocks = le32(s + 80);
    memset(&ds, 0, sizeof(ds));
    cd_date(r + 18, &ds);
    for (n = 32; n && (s[39 + n] == ' ' || !s[39 + n]); n--) ;
    memcpy(nm, s + 40, n);
    if (!n) { nm[0] = 'C'; nm[1] = 'D'; n = 2; }
    nm[n] = 0;
    if (v) {
        const UBYTE *on = (const UBYTE *)BADDR(v->dol_Name);
        const struct DateStamp *od = &v->dol_misc.dol_volume.dol_VolumeDate;
        for (i = 0; i < n && on[1 + i] == (UBYTE)nm[i]; i++) ;
        if (on[0] != n || i != n || od->ds_Days != ds.ds_Days || od->ds_Minute != ds.ds_Minute ||
            od->ds_Tick != ds.ds_Tick)
            v = NULL;
    }
    if (v) {
        c->old = NULL;
        c->used = c->oldused;
        c->oldused = 0;
    } else {
        if (!(v = MakeDosEntry((STRPTR)nm, DLT_VOLUME))) return;
        v->dol_misc.dol_volume.dol_DiskType = ID_DOS_DISK;
        v->dol_misc.dol_volume.dol_VolumeDate = ds;
        AddDosEntry(v);
    }
    v->dol_Task = c->port;
    c->vol = v;
}

/* Workbench and the others: a disc went or came */
static void cd_event(struct CD *c, UBYTE class)
{
    struct IOStdReq ir;
    struct InputEvent ie;
    memset(&ir, 0, sizeof(ir));
    memset(&ie, 0, sizeof(ie));
    ir.io_Message.mn_ReplyPort = c->ioport;
    ir.io_Message.mn_Length = sizeof(ir);
    if (OpenDevice((STRPTR)"input.device", 0, (struct IORequest *)&ir, 0)) return;
    ie.ie_Class = class;
    ir.io_Command = IND_WRITEEVENT;
    ir.io_Data = &ie;
    ir.io_Length = sizeof(ie);
    DoIO((struct IORequest *)&ir);
    CloseDevice((struct IORequest *)&ir);
}

/* a look at the drive: the disc gone, or another one in? The DOS list is
 * waited for at the start only; later a busy list means "next time" (who
 * holds it may be waiting for us). */
static void cd_poll(struct CD *c, int wait)
{
    struct DosLibrary *DOSBase = c->dos;
    ULONG num;
    int in, gone, come, ev = 0;

    c->io.io_Command = TD_CHANGESTATE;
    in = !DoIO((struct IORequest *)&c->io) && !c->io.io_Actual;
    c->io.io_Command = TD_CHANGENUM;
    DoIO((struct IORequest *)&c->io);
    num = c->io.io_Actual;
    gone = c->vol && (!in || num != c->changes);
    come = in && num != c->tried && (gone || !c->vol);
    if (!gone && !come && !(c->old && !c->oldused)) return;
    if (wait) LockDosList(CD_LIST);
    else if ((ULONG)AttemptLockDosList(CD_LIST) <= 1) return;
    if (gone) {
        struct DosList *v = c->vol;
        c->vol = NULL;
        c->bufsec = ~0UL;
        if (c->used) {                                  /* it stays, not mounted, until its locks are gone */
            v->dol_Task = NULL;
            c->old = v;
            c->oldused = c->used;
            c->used = 0;
        } else {
            RemDosEntry(v);
            FreeDosEntry(v);
        }
        ev = IECLASS_DISKREMOVED;
    }
    if (come) {
        c->tried = c->changes = num;
        cd_mount(c);
        if (c->vol) ev = IECLASS_DISKINSERTED;
    }
    if (c->old && !c->oldused) {
        RemDosEntry(c->old);
        FreeDosEntry(c->old);
        c->old = NULL;
    }
    UnLockDosList(CD_LIST);
    if (ev && !wait) cd_event(c, (UBYTE)ev);
}

static void cd_timer(struct CD *c)
{
    c->tr.tr_node.io_Command = TR_ADDREQUEST;
    c->tr.tr_time.tv_secs = 2;
    c->tr.tr_time.tv_micro = 0;
    SendIO((struct IORequest *)&c->tr);
}

/* what a packet starts from: 1 = a lock in Arg1, 2 = a lock in Arg2,
 * 3 = one of our files in Arg1, 0 = neither */
static int cd_kind(LONG type)
{
    switch (type) {
    case ACTION_LOCATE_OBJECT: case ACTION_FREE_LOCK: case ACTION_COPY_DIR: case ACTION_PARENT:
    case ACTION_EXAMINE_OBJECT: case ACTION_EXAMINE_NEXT: case ACTION_SAME_LOCK: case ACTION_INFO:
        return 1;
    case ACTION_FINDINPUT: case ACTION_FINDUPDATE: case ACTION_FH_FROM_LOCK:
        return 2;
    case ACTION_READ: case ACTION_SEEK: case ACTION_END: case ACTION_EXAMINE_FH: case ACTION_PARENT_FH:
    case ACTION_COPY_DIR_FH:
        return 3;
    }
    return 0;
}

void cdfs_main(void)
{
    struct Process *me = (struct Process *)FindTask(NULL);
    struct CD cd, *c = &cd;
    struct Message *msg;
    struct DosPacket *pkt;
    int started = 0;

    memset(c, 0, sizeof(*c));
    c->port = &me->pr_MsgPort;
    c->bufsec = c->tried = ~0UL;
    gvdev->dd_Library.lib_OpenCnt++;                    /* this code runs for good: no expunge */
    for (;;) {
        WaitPort(c->port);
        while ((msg = GetMsg(c->port))) {
            struct MsgPort *back;
            struct CObj o;
            struct CLock *l;
            struct CFile *f;
            LONG res1 = DOSFALSE, res2 = 0, a1, a2, a3;
            BPTR volb, its;
            int k;

            if (msg == &c->tr.tr_node.io_Message) {     /* two seconds are over */
                cd_poll(c, 0);
                cd_timer(c);
                continue;
            }
            pkt = (struct DosPacket *)msg->mn_Node.ln_Name;
            a1 = pkt->dp_Arg1; a2 = pkt->dp_Arg2; a3 = pkt->dp_Arg3;
            if (!started) {
                /* the startup packet: Arg2 = the FileSysStartupMsg, Arg3 = the DeviceNode */
                struct DeviceNode *dn = (struct DeviceNode *)BADDR(a3);
                struct FileSysStartupMsg *fs = (struct FileSysStartupMsg *)BADDR(a2);
                started = 1;
                if ((c->dos = (struct DosLibrary *)OpenLibrary((STRPTR)"dos.library", 36)) &&
                    (c->ioport = CreateMsgPort()) && (c->buf = AllocMem(CD_SEC, MEMF_24BITDMA | MEMF_PUBLIC))) {
                    c->io.io_Message.mn_ReplyPort = c->ioport;
                    c->io.io_Message.mn_Length = sizeof(c->io);
                    if (!OpenDevice((STRPTR)gv_devname, fs->fssm_Unit, (struct IORequest *)&c->io, 0)) {
                        cd_poll(c, 1);
                        c->tr.tr_node.io_Message.mn_ReplyPort = c->port;
                        c->tr.tr_node.io_Message.mn_Length = sizeof(c->tr);
                        if (!OpenDevice((STRPTR)"timer.device", UNIT_VBLANK, (struct IORequest *)&c->tr, 0))
                            cd_timer(c);
                    }
                }
                dn->dn_Task = c->port;
                res1 = DOSTRUE;
                goto reply;
            }
            if (pkt->dp_Type == ACTION_IS_FILESYSTEM) { res1 = DOSTRUE; goto reply; }

            /* what the packet starts from: a lock or a file, of the disc
             * that is in or of one that was */
            volb = MKBADDR(c->vol);
            k = cd_kind(pkt->dp_Type);
            l = (struct CLock *)BADDR(k == 1 ? a1 : k == 2 ? a2 : 0);
            f = k == 3 ? (struct CFile *)a1 : NULL;
            its = l ? l->fl.fl_Volume : f ? f->vol : volb;
            if (its != volb) {
                if (pkt->dp_Type == ACTION_FREE_LOCK || pkt->dp_Type == ACTION_END) {
                    if (l) FreeMem(l, sizeof(*l)); else FreeMem(f, sizeof(*f));
                    if (c->oldused) c->oldused--;
                    res1 = DOSTRUE;
                } else
                    res2 = ERROR_DEVICE_NOT_MOUNTED;
                goto reply;
            }
            if (!c->vol && pkt->dp_Type != ACTION_DISK_INFO) { res2 = ERROR_NO_DISK; goto reply; }

            switch (pkt->dp_Type) {
            case ACTION_LOCATE_OBJECT:
                o = l ? l->o : c->root;
                if ((res2 = cd_walk(c, &o, (const UBYTE *)BADDR(a2)))) break;
                goto newlock;
            case ACTION_COPY_DIR:
                o = l ? l->o : c->root;
                a3 = SHARED_LOCK;
                goto newlock;
            case ACTION_PARENT:
                o = l ? l->o : c->root;
                a3 = SHARED_LOCK;
                if (cd_parent(c, &o)) break;            /* the root: no lock and no error */
                goto newlock;
            case ACTION_COPY_DIR_FH:
            case ACTION_PARENT_FH:
                o = f->o;
                a3 = SHARED_LOCK;
                if (pkt->dp_Type == ACTION_PARENT_FH) cd_parent(c, &o);
            newlock:
                if (!(res1 = cd_lock(c, &o, a3))) res2 = ERROR_NO_FREE_STORE;
                break;
            case ACTION_FREE_LOCK:
                if (l) { FreeMem(l, sizeof(*l)); c->used--; }
                res1 = DOSTRUE;
                break;
            case ACTION_SAME_LOCK: {
                struct CLock *m = (struct CLock *)BADDR(a2);
                o = l ? l->o : c->root;
                if ((!m || m->fl.fl_Volume == volb) && o.lba == (m ? m->o.lba : c->root.lba) &&
                    o.rsec == (m ? m->o.rsec : 0) && o.roff == (m ? m->o.roff : 0))
                    res1 = DOSTRUE;
                break;
            }
            case ACTION_EXAMINE_OBJECT:
                o = l ? l->o : c->root;
                cd_fib(c, &o, (struct FileInfoBlock *)BADDR(a2));
                res1 = DOSTRUE;
                break;
            case ACTION_EXAMINE_FH:
                cd_fib(c, &f->o, (struct FileInfoBlock *)BADDR(a2));
                res1 = DOSTRUE;
                break;
            case ACTION_EXAMINE_NEXT: {
                /* fib_DiskKey: how far into the directory the last one was */
                struct FileInfoBlock *fib = (struct FileInfoBlock *)BADDR(a2);
                ULONG pos = fib->fib_DiskKey;
                UBYTE *r;
                struct CObj d = l ? l->o : c->root;
                if (!d.dir || !(r = cd_rec(c, &d, &pos))) { res2 = ERROR_NO_MORE_ENTRIES; break; }
                cd_obj(&o, &d, r, c->recpos);
                cd_fib(c, &o, fib);
                fib->fib_DiskKey = pos;
                res1 = DOSTRUE;
                break;
            }
            case ACTION_FINDINPUT:
            case ACTION_FINDUPDATE:
                o = l ? l->o : c->root;
                if ((res2 = cd_walk(c, &o, (const UBYTE *)BADDR(a3)))) break;
                goto open;
            case ACTION_FH_FROM_LOCK:
                if (!l) { res2 = ERROR_OBJECT_WRONG_TYPE; break; }
                o = l->o;
            open:
                if (o.dir) { res2 = ERROR_OBJECT_WRONG_TYPE; break; }
                if (!(f = cd_open(c, &o))) { res2 = ERROR_NO_FREE_STORE; break; }
                ((struct FileHandle *)BADDR(a1))->fh_Arg1 = (LONG)f;
                if (pkt->dp_Type == ACTION_FH_FROM_LOCK) { FreeMem(l, sizeof(*l)); c->used--; }
                res1 = DOSTRUE;
                break;
            case ACTION_READ:
                if ((res1 = cd_readf(c, f, (UBYTE *)a2, a3)) < 0) res2 = ERROR_SEEK_ERROR;
                break;
            case ACTION_SEEK: {
                LONG to = a2 + (a3 == OFFSET_CURRENT ? (LONG)f->pos : a3 == OFFSET_END ? (LONG)f->o.size : 0);
                res1 = -1;
                if (to < 0 || (ULONG)to > f->o.size) { res2 = ERROR_SEEK_ERROR; break; }
                res1 = f->pos;
                f->pos = to;
                break;
            }
            case ACTION_END:
                FreeMem(f, sizeof(*f));
                c->used--;
                res1 = DOSTRUE;
                break;
            case ACTION_INFO:
                a1 = a2;
            case ACTION_DISK_INFO: {
                struct InfoData *id = (struct InfoData *)BADDR(a1);
                memset(id, 0, sizeof(*id));
                id->id_DiskState = ID_WRITE_PROTECTED;
                id->id_BytesPerBlock = CD_SEC;
                id->id_DiskType = ID_NO_DISK_PRESENT;
                if (c->vol) {
                    id->id_NumBlocks = id->id_NumBlocksUsed = c->blocks;
                    id->id_DiskType = ID_DOS_DISK;
                    id->id_VolumeNode = volb;
                    id->id_InUse = c->used ? DOSTRUE : DOSFALSE;
                }
                res1 = DOSTRUE;
                break;
            }
            case ACTION_CURRENT_VOLUME:
                res1 = volb;
                break;
            case ACTION_FLUSH:
            case ACTION_INHIBIT:
                res1 = DOSTRUE;
                break;
            case ACTION_FINDOUTPUT: case ACTION_WRITE: case ACTION_DELETE_OBJECT: case ACTION_RENAME_OBJECT:
            case ACTION_CREATE_DIR: case ACTION_SET_PROTECT: case ACTION_SET_COMMENT: case ACTION_SET_DATE:
            case ACTION_RENAME_DISK:
                res2 = ERROR_DISK_WRITE_PROTECTED;
                break;
            default:
                res2 = ERROR_ACTION_NOT_KNOWN;
            }
        reply:
            back = pkt->dp_Port;
            pkt->dp_Port = c->port;
            pkt->dp_Res1 = res1;
            pkt->dp_Res2 = res2;
            PutMsg(back, pkt->dp_Link);
        }
    }
}
