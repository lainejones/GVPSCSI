/* cdfs.h - a small read-only ISO 9660 file system, inside the driver: the
 * ROM's CD boot uses it when there is no CD file system to be had (none in
 * Kickstart, none in an RDB). Part of GVPSCSI, included by gvp.c.
 * GPL-3.0-only, see LICENSE.
 *
 * Enough to boot from a CD and to read it: plain ISO 9660 names (the ";1"
 * and a trailing "." dropped, compared without case), directories, files
 * and their dates. No Rock Ridge, no Joliet, no audio, nothing written, and
 * the disc is the one that was in the drive at boot: a changed disc is not
 * noticed.
 *
 * It is a DOS handler process (cdfs_main, started by DOS through a seglist
 * that jumps here) and reads through gvpscsi.device like any file system:
 * whole sectors straight into the caller's buffer, everything else through
 * one cached sector.
 */
#include <dos/dos.h>
#include <dos/filehandler.h>

#define CD_SHIFT 11                 /* 2048-byte sectors */
#define CD_SEC   2048UL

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
struct CFile { struct CObj o; ULONG pos; };

struct CD {
    struct MsgPort *port;           /* the handler's: packets */
    struct IOStdReq io;
    UBYTE *buf;                     /* one sector */
    ULONG bufsec;                   /* which, or ~0 */
    struct DosList *vol;            /* NULL: no disc we can read */
    struct CObj root;
    ULONG blocks, used;             /* the disc's size; locks and open files */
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
    if (f) { f->o = *o; c->used++; }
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
 * on the DOS list */
static void cd_mount(struct CD *c)
{
    struct DosLibrary *DOSBase = (struct DosLibrary *)OpenLibrary((STRPTR)"dos.library", 36);
    UBYTE *s, *r;
    char nm[34];
    ULONG sec;
    int n;
    if (!DOSBase) return;
    for (sec = 16; ; sec++) {
        if (sec == 32 || !(s = cd_sec(c, sec)) || !starts(s + 1, "CD001") || s[0] == 255) return;
        if (s[0] == 1) break;
    }
    r = s + 156;                                        /* the root directory's record */
    c->root.lba = c->root.plba = cd_ext(r);
    c->root.size = c->root.psize = le32(r + 10);
    c->root.dir = 1;
    c->blocks = le32(s + 80);
    for (n = 32; n && (s[39 + n] == ' ' || !s[39 + n]); n--) ;
    memcpy(nm, s + 40, n);
    if (!n) { nm[0] = 'C'; nm[1] = 'D'; n = 2; }
    nm[n] = 0;
    if (!(c->vol = MakeDosEntry((STRPTR)nm, DLT_VOLUME))) return;
    c->vol->dol_Task = c->port;
    c->vol->dol_misc.dol_volume.dol_DiskType = ID_DOS_DISK;
    cd_date(r + 18, &c->vol->dol_misc.dol_volume.dol_VolumeDate);
    AddDosEntry(c->vol);
}

void cdfs_main(void)
{
    struct Process *me = (struct Process *)FindTask(NULL);
    struct CD cd, *c = &cd;
    struct Message *msg;
    struct DosPacket *pkt;
    struct MsgPort *ioport = NULL;
    int started = 0;

    memset(c, 0, sizeof(*c));
    c->port = &me->pr_MsgPort;
    c->bufsec = ~0UL;
    gvdev->dd_Library.lib_OpenCnt++;                    /* this code runs for good: no expunge */
    for (;;) {
        WaitPort(c->port);
        while ((msg = GetMsg(c->port))) {
            struct MsgPort *back;
            struct CObj o;
            struct CLock *l;
            struct CFile *f;
            LONG res1 = DOSFALSE, res2 = 0, a1, a2, a3;

            pkt = (struct DosPacket *)msg->mn_Node.ln_Name;
            a1 = pkt->dp_Arg1; a2 = pkt->dp_Arg2; a3 = pkt->dp_Arg3;
            if (!started) {
                /* the startup packet: Arg2 = the FileSysStartupMsg, Arg3 = the DeviceNode */
                struct DeviceNode *dn = (struct DeviceNode *)BADDR(a3);
                struct FileSysStartupMsg *fs = (struct FileSysStartupMsg *)BADDR(a2);
                started = 1;
                if ((ioport = CreateMsgPort()) && (c->buf = AllocMem(CD_SEC, MEMF_24BITDMA | MEMF_PUBLIC))) {
                    c->io.io_Message.mn_ReplyPort = ioport;
                    c->io.io_Message.mn_Length = sizeof(c->io);
                    if (!OpenDevice((STRPTR)gv_devname, fs->fssm_Unit, (struct IORequest *)&c->io, 0))
                        cd_mount(c);
                }
                dn->dn_Task = c->port;
                res1 = DOSTRUE;
                goto reply;
            }
            if (pkt->dp_Type == ACTION_IS_FILESYSTEM) { res1 = DOSTRUE; goto reply; }
            if (!c->vol) { res2 = ERROR_NO_DISK; goto reply; }

            /* most packets start from a lock (Arg1, or Arg2 for the opens) */
            l = (struct CLock *)BADDR(pkt->dp_Type == ACTION_FINDINPUT || pkt->dp_Type == ACTION_FINDUPDATE ||
                                      pkt->dp_Type == ACTION_FH_FROM_LOCK ? a2 : a1);
            f = (struct CFile *)a1;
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
                if (o.lba == (m ? m->o.lba : c->root.lba) && o.rsec == (m ? m->o.rsec : 0) &&
                    o.roff == (m ? m->o.roff : 0))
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
                id->id_NumBlocks = id->id_NumBlocksUsed = c->blocks;
                id->id_BytesPerBlock = CD_SEC;
                id->id_DiskType = ID_DOS_DISK;
                id->id_VolumeNode = MKBADDR(c->vol);
                id->id_InUse = c->used ? DOSTRUE : DOSFALSE;
                res1 = DOSTRUE;
                break;
            }
            case ACTION_CURRENT_VOLUME:
                res1 = MKBADDR(c->vol);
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
