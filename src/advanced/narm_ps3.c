#include "narm_ps3.h"
#include "ps3_region_probe.h"
#include "../core/lz_parse.h"
#include "../core/lz_space.h"
#include "../recovery/platform/ps3/lzr_fs.h"
#include <lv2/systime.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>

#define DIR_MASK 0170000
#define DIR_MODE 0040000
#define FILE_MODE 0100000
#define FS_MISSING UINT32_C(0x80010006)
#define ARM_CAPACITY (UINT64_C(1) << 30)
#ifdef LZ_UNIFIED_HOST
#define MT(st) ((st).st_mtime_)
#else
#define MT(st) ((st).st_mtime)
#endif
static const char *const files[] = {"map.narm", "blocks.pack", "result.candidate"};
static const char *const paths[NA_PS3_PRESETS] = {
    "PS3_DISC.SFB", "PS3_GAME/PARAM.SFO", "PS3_GAME/USRDIR/data/movie/lang/eg/shop_01.pam",
    "PS3_GAME/USRDIR/data/movie/lang/jp/shop_04.pam",
    "PS3_GAME/USRDIR/data/movie/lang/jp/shop_05.pam",
    "PS3_GAME/USRDIR/data/movie/lang/jp/shop_06.pam",
    "PS3_GAME/USRDIR/data/movie/lang/kr/shop_03.pam",
    "PS3_GAME/USRDIR/data/movie/lang/kr/ending.pam",
    "PS3_GAME/USRDIR/EBOOT.BIN"
};
const char *na_ps3_preset(unsigned k) { return k < NA_PS3_PRESETS ? paths[k] : NULL; }
static int regular(const sysFSStat *st) { return (st->st_mode & DIR_MASK) == FILE_MODE; }
static int stop_cb(void *v)
{ struct na_ps3 *c = v; return c->stop && c->stop(c->user); }
static void notify_cb(void *v)
{ struct na_ps3 *c = v; if (c->notify) c->notify(c->user); }

void na_ps3_init(struct na_ps3 *c, unsigned preset, unsigned slot, int (*stop)(void *),
                 void (*notify)(void *), void *user)
{
    memset(c,0,sizeof(*c));
    c->fd[0] = c->fd[1] = c->fd[2] = c->source_fd = -1;
    c->stop = stop; c->notify = notify; c->user = user; c->preset = preset;
    if (preset < NA_PS3_PRESETS && slot < NA_PS3_SLOTS) {
        snprintf(c->source,sizeof(c->source),"/dev_bdvd/%s",paths[preset]);
        snprintf(c->job,sizeof(c->job),NA_PS3_ROOT "/slot-%02u",slot + 1);
    }
}

int na_ps3_identity(void *v, struct na_identity *id)
{
    const char *param = "/dev_bdvd/PS3_GAME/PARAM.SFO";
    struct na_ps3 *c = v;
    sysFSStat s, src, held;
    struct ar_probe_report p;
    lz_sfo info;
    if (!c->source[0] || sysLv2FsStat(param,&s) || !regular(&s) ||
        !s.st_size || s.st_size > sizeof(c->sfo_buf) ||
        ar_ps3_region_probe(param,0,(uint32_t)s.st_size,0,c->sfo_buf,sizeof(c->sfo_buf),&p) ||
        p.file_size != s.st_size) return -1;
    lz_parse_sfo(c->sfo_buf,(size_t)s.st_size,&info);
    if (!info.valid || strlen(info.title_id) != 9 || strlen(info.version) != 5 || info.version[2] != '.' ||
        strcmp(info.category,"DG") ||
        (c->preset >= 2 && c->preset <= 7 && (strcmp(info.title_id,"BCAS20062") || strcmp(info.version,"01.00"))))
        return -1;
    if (sysLv2FsStat(c->source,&src) || !regular(&src) || !src.st_size || src.st_size > ARM_CAPACITY) return -1;
    if (c->source_fd >= 0 && (sysLv2FsFStat(c->source_fd,&held) || !regular(&held) ||
                             held.st_size != src.st_size || MT(held) != MT(src))) return -1;
    memset(id,0,sizeof(*id));
    strcpy(id->title,info.title_id); strcpy(id->revision,info.version);
    strcpy(id->path,c->source + 10); id->size = src.st_size; id->stamp = (uint64_t)MT(src);
    id->representation = NA_REP_LOGICAL;
    memcpy(id->fingerprint,p.sha256,32);
    return 0;
}
static struct na_read src_read(void *v, uint64_t off, void *buf, uint32_t z, int reopen)
{
    struct na_ps3 *c = v; struct ar_probe_report p; sysFSStat st;
    struct na_read r = {0}; int rc;
    r.status = NA_REOPEN_ERROR;
    if (reopen && c->source_fd >= 0) {
        rc = sysLv2FsClose(c->source_fd); c->source_fd = -1;
        if (rc) { r.raw = (uint32_t)rc; return r; }
    }
    if (c->source_fd < 0 && (rc = sysLv2FsOpen(c->source,SYS_O_RDONLY,&c->source_fd,0,NULL,0))) {
        c->source_fd = -1; r.raw = (uint32_t)rc; return r;
    }
    rc = sysLv2FsFStat(c->source_fd,&st);
    if (rc || !regular(&st)) { r.raw = (uint32_t)rc; return r; }
    ar_ps3_probe_fd(c->source_fd,st.st_size,off,z,0,buf,z,stop_cb,c,&p);
    r.landed = p.seek_position; r.landed_known = p.seek_position_valid;
    r.raw = p.rc; r.got = p.reported > UINT32_MAX ? UINT32_MAX : (uint32_t)p.reported;
    if (p.step == AR_DONE) r.status = NA_READ_OK;
    else if (p.step == AR_CANCEL) r.status = NA_SOURCE_CANCEL;
    else if (p.step == AR_SEEK) r.status = p.rc ? NA_SEEK_ERROR : NA_WRONG_SEEK;
    else if (p.step == AR_READ && !p.rc && !p.reported) r.status = NA_EOF;
    else if (p.step == AR_READ && !p.rc && p.digest_present && p.reported < z) r.status = NA_READ_SHORT;
    else r.status = NA_SOURCE_ERROR;
    return r;
}
static int path_of(const struct na_ps3 *c, enum na_file k, char out[96])
{
    int n;
    if ((unsigned)k >= 3 || !c->job[0]) return -1;
    n = snprintf(out,96,"%s/%s",c->job,files[k]);
    return n > 0 && n < 96 ? 0 : -1;
}
static int space(void *v, uint64_t *bytes)
{
    uint64_t a = 0, b = 0; uint32_t rc;
    (void)v;
    rc = lzr_fs_raw_free_pair("/dev_hdd0",&a,&b);
    if (!rc) rc = lz_space_pair(a,b);
    if (rc) return (int)rc;
    *bytes = b; return 0;
}
static int size_of(void *v, enum na_file k, uint64_t *n)
{
    struct na_ps3 *c = v; sysFSStat st;
    char path[96]; uint32_t rc;
    *n = 0;
    if (path_of(c,k,path)) return -2;
    if (c->fd[k] >= 0) rc = (uint32_t)sysLv2FsFStat(c->fd[k],&st);
    else rc = (uint32_t)sysLv2FsStat(path,&st);
    if (rc) return rc == FS_MISSING && c->fd[k] < 0 ? NA_ABSENT : (int)rc;
    if (!regular(&st)) return -2;
    *n = st.st_size; return 0;
}
static int open_file(struct na_ps3 *c, enum na_file k, int flags)
{
    char path[96]; sysFSStat st; int rc;
    if (path_of(c,k,path)) return -2;
    rc = sysLv2FsOpen(path,flags,&c->fd[k],0600,NULL,0);
    if (rc) { c->fd[k] = -1; return rc; }
    rc = sysLv2FsFStat(c->fd[k],&st);
    if (rc || !regular(&st)) {
        sysLv2FsClose(c->fd[k]); c->fd[k] = -1; return rc ? rc : -2;
    }
    return 0;
}
static int seek_to(int fd, uint64_t at)
{
    u64 landed = 0;
    int rc = sysLv2FsLSeek64(fd,at,0,&landed);
    return rc ? rc : landed != at ? -2 : 0;
}
static int read_at(void *v, enum na_file k, uint64_t at, void *buf, size_t n, size_t *got)
{
    struct na_ps3 *c = v; u64 x = 0; int rc;
    *got = 0;
    if (c->fd[k] < 0 && (rc = open_file(c,k,SYS_O_RDONLY))) return rc;
    rc = seek_to(c->fd[k],at);
    if (!rc) rc = sysLv2FsRead(c->fd[k],buf,n,&x);
    if (!rc && x <= n) *got = (size_t)x;
    return rc ? rc : x > n ? -2 : 0;
}
static int write_at(void *v, enum na_file k, uint64_t at, const void *buf, size_t n, size_t *got)
{
    struct na_ps3 *c = v; u64 x = 0; uint64_t eof = 0; int rc;
    *got = 0;
    if ((rc = size_of(c,k,&eof)) || at != eof) return rc ? rc : -2;
    if (c->fd[k] < 0 && (rc = open_file(c,k,SYS_O_RDWR))) return rc;
    rc = seek_to(c->fd[k],at);
    if (!rc) rc = sysLv2FsWrite(c->fd[k],buf,n,&x);
    if (!rc && x <= n) *got = (size_t)x;
    return rc ? rc : x > n ? -2 : 0;
}
static int sync_file(void *v, enum na_file k)
{
    struct na_ps3 *c = v;
    int rc;
    if (c->fd[k] < 0 && (rc = open_file(c,k,SYS_O_RDWR))) return rc;
    return sysLv2FsFsync(c->fd[k]);
}
static int cut_map(void *v, uint64_t n)
{
    struct na_ps3 *c = v; uint64_t original = 0;
    int rc = size_of(c,NA_MAP,&original);
    if (rc || n > original || original - n >= NA_REC || n < NA_HDR) return rc ? rc : -2;
    return sysLv2FsFtruncate(c->fd[NA_MAP],n);
}
static int create_out(void *v)
{ return open_file(v,NA_OUT,SYS_O_RDWR | SYS_O_CREAT | SYS_O_EXCL); }
static int reopen_out(void *v)
{
    struct na_ps3 *c = v;
    if (c->fd[NA_OUT] >= 0) {
        int rc = sysLv2FsClose(c->fd[NA_OUT]);
        c->fd[NA_OUT] = -1;
        if (rc) return rc;
    }
    /* No truncation; a later invocation may resume the verified prefix. */
    return open_file(c,NA_OUT,SYS_O_RDWR);
}
static int owned_root(int create)
{
    static const char marker[] = "LAZARUS NARM PRIVATE ROOT/1\n";
    const char *path = NA_PS3_ROOT "/OWNER.NARM";
    sysFSStat st;
    char existing[sizeof(marker)-1];
    int fd, rc;
    u64 got = 0;
    if (create && !sysLv2FsMkdir(NA_PS3_ROOT,0700)) {
        rc=sysLv2FsOpen(path,SYS_O_WRONLY | SYS_O_CREAT | SYS_O_EXCL,&fd,0600,NULL,0);
        if (rc) return rc;
        rc=sysLv2FsWrite(fd,marker,sizeof(marker)-1,&got);
        if (!rc && got!=sizeof(marker)-1) rc=-2;
        if (!rc) rc=sysLv2FsFsync(fd);
        if (sysLv2FsClose(fd) && !rc) rc=-2;
        return rc;
    }
    if (sysLv2FsStat(NA_PS3_ROOT,&st) || (st.st_mode & DIR_MASK)!=DIR_MODE) return -2;
    rc=sysLv2FsOpen(path,SYS_O_RDONLY,&fd,0,NULL,0);
    if (rc) return rc;
    rc=sysLv2FsFStat(fd,&st);
    if (!rc && (!regular(&st) || st.st_size!=sizeof(existing))) rc=-2;
    if (!rc) rc=sysLv2FsRead(fd,existing,sizeof(existing),&got);
    if (!rc && (got!=sizeof(existing) || memcmp(existing,marker,sizeof(existing)))) rc=-2;
    if (sysLv2FsClose(fd) && !rc) rc=-2;
    return rc;
}
int na_ps3_files(struct na_ps3 *c, int create, uint64_t payload, uint64_t reserve)
{
    sysFSStat st;
    uint64_t free = 0;
    int rc, flags = SYS_O_RDWR;
    if (!c->job[0] || !payload || payload > ARM_CAPACITY) return -2;
    if (create) {
        if ((rc = space(c,&free))) return rc;
        /* One payload + metadata allowance; export needs a fresh second check. */
        if (free < reserve || free - reserve < payload + (payload + 16383)/16384 * 1024)
            return (int)UINT32_C(0x80010023);
        if ((rc = owned_root(1))) return rc;
        if ((rc = sysLv2FsMkdir(c->job,0700))) return rc; /* slot is never reused */
        flags |= SYS_O_CREAT | SYS_O_EXCL;
    } else if (owned_root(0) || sysLv2FsStat(c->job,&st) || (st.st_mode & DIR_MASK) != DIR_MODE) return -2;
    if ((rc = open_file(c,NA_MAP,flags))) return rc;
    return open_file(c,NA_PACK,flags);
}
void na_ps3_ops(struct na_ps3 *c, struct na_ops *p)
{
    struct na_ops ops = {c,na_ps3_identity,src_read,size_of,read_at,write_at,sync_file,
                         cut_map,create_out,reopen_out,space,stop_cb,notify_cb,NULL};
    *p = ops;
}
void na_ps3_close(struct na_ps3 *c)
{
    unsigned i;
    for (i = 0; i < 3; ++i) if (c->fd[i] >= 0) { sysLv2FsClose(c->fd[i]); c->fd[i] = -1; }
    if (c->source_fd >= 0) { sysLv2FsClose(c->source_fd); c->source_fd = -1; }
}
int na_ps3_report(struct na_ps3 *c, const char *body, size_t n, char *path, size_t cap)
{
    uint64_t free;
    int k, rc = 0, fd;
    sysFSStat st;
    if (!c->job[0] || !n || n > 2048 || owned_root(0) || sysLv2FsStat(c->job,&st) ||
        (st.st_mode & DIR_MASK) != DIR_MODE || space(c,&free) || free < n + (1u << 20)) return -1;
    k = snprintf(path,cap,"%s/report-%llu.txt",c->job,(unsigned long long)sysGetSystemTime());
    if (k < 0 || (size_t)k >= cap || sysLv2FsOpen(path,SYS_O_WRONLY | SYS_O_CREAT | SYS_O_EXCL,
                                            &fd,0600,NULL,0)) return -1;
    while (n) {
        u64 done = 0;
        if (sysLv2FsWrite(fd,body,n,&done) || !done || done > n) { rc = -1; break; }
        n -= (size_t)done; body += done;
    }
    if (sysLv2FsFsync(fd)) rc = -1;
    if (sysLv2FsClose(fd)) rc = -1;
    return rc;
}
