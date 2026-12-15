/* Lazarus unified recovery orchestrator (LZU/1).
 *
 * Job: <dest>/LAZARUS/<TITLE>-<REV>/
 *   JOB.LZU        identity (exclusive create; compared on resume)
 *   INVENTORY.LZU  disc tree in walk order (exclusive create; compared on resume)
 *   maps/NNNNN.narm  one NARM/2 direct journal per file
 *   JB/<TITLE>-LAZARUS/...  staged JB folder: verified bytes at natural offsets
 *   MANIFEST.LZU, REPORT-*.txt, PUBLISHED.LZU (after an explicit publish)
 * Sweep: every file is read once in 64 KiB blocks (NARM pass 1). Only files with
 * unresolved regions are escalated to adaptive passes (32 KiB, 16 KiB, bounded retries).
 * Nothing here writes to the optical source or outside <dest>/LAZARUS and <dest>/GAMES. */
#include "lzu.h"
#include "lzu_iso.h"
#include "lzu_bd.h"
#include "../core/lz_aes.h"
#include <stddef.h>
#include "../advanced/ps3_region_probe.h"
#include "../core/lz_parse.h"
#include "../core/lz_sha256.h"
#include "../core/lz_md5.h"
#include "../core/lz_space.h"
#include "../recovery/platform/ps3/lzr_fs.h"
#include <lv2/systime.h>
#include <sys/systime.h>
#include <sys/file.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define DIR_MASK 0170000
#define DIR_MODE 0040000
#define FILE_MODE 0100000
#define FS_MISSING UINT32_C(0x80010006)
#define RESERVE (UINT64_C(64) << 20)
#define FAT32_MAX UINT64_C(0xFFFFFFFF)
#define MAX_DEPTH 16
#ifdef LZ_UNIFIED_HOST
#define MT(st) ((uint64_t)(st).st_mtime_)
#else
#define MT(st) ((uint64_t)(st).st_mtime)
#endif

struct entry {
    char path[LZU_PATH];
    uint64_t size, stamp, verified;
    uint8_t dir, state, structure, sealed;
    uint8_t checked; /* staged bytes re-read and matched against the journal in THIS session */
    uint8_t sha[32], md5[16];
    /* last journal snapshot, for incremental totals */
    uint64_t unread, failed, conflict, uncertain, reads_ok, read_errors, retries, recovered,
             attempts, source_us, sync_us, verify_us;
};
struct fctx {
    char src[LZU_PATH + 16], map[320], out[448];
    int fd[3], source_fd, offline, sfo_ok;
    int64_t sfo_at;
    uint8_t sfo[32];
    const struct entry *e;
};

static struct entry E[LZU_MAX_ENTRIES];
static uint32_t nE;
static char title[16], revision[16], dest[16], job[96], jb[192];
static char game_name[49];   /* sanitized PARAM.SFO TITLE, for the published ISO/GAMES name only */
static uint8_t sfo_sha[32];
static const struct lzu_host *H;
static struct lzu_status *S;
static struct na_job J;
static struct fctx *live;
static int offline_mode, job_ok; /* job_ok: identity confirmed, E[] describes this job */
static int64_t last_sink, run_t0; /* run_t0: start of lzu_run, for the live elapsed time */
static uint8_t scratch[NA_IO_MAX] __attribute__((aligned(128)));
static uint8_t check[NA_IO_MAX] __attribute__((aligned(128)));
static uint8_t sfo_buf[16384] __attribute__((aligned(128)));
static const uint8_t zeros[NA_IO_MAX];
/* owner backup state (see backup_check) */
#define ISO_MAX (LZU_MAX_ENTRIES * 2u)
struct bres { uint8_t sha[32], md5[16]; uint8_t state, referenced; }; /* state 1 hashed, 2 unreadable */
static struct lzi_image IMG = {.fd = -1, .fd_part = -1};
static struct lzi_file *IF;
static struct lzi_file **IX;
static struct bres *BR;
static uint32_t nIF;
static int ref_tested;
static const char *rep_name(enum lzu_rep);
static const char *const dests[LZU_DESTS] = {"/dev_hdd0", "/dev_usb000", "/dev_usb001"};

const char *lzu_dest_name(unsigned d) { return d < LZU_DESTS ? dests[d] : "?"; }
const char *lzu_phase_name(enum lzu_phase p)
{
    static const char *const n[] = {"Idle","Reading disc identity","Building inventory","Checking space",
        "Acquiring (fast sweep)","Adaptive recovery","Verifying","Publishing","Writing report",
        "Checking what the console returns","Checking owner backup","Waiting for disc re-insertion",
        "Finding your disc key","Reading and decrypting disc","Done","Preserving raw sectors",
        "Reading the preserved image back"};
    return (unsigned)p <= LZU_P_RAW_VERIFY ? n[p] : "?";
}
const char *lzu_outcome_name(enum lzu_outcome o)
{
    static const char *const n[] = {"-","COMPLETE","PARTIAL","CANCELLED","BLOCKED"};
    return (unsigned)o <= LZU_O_BLOCKED ? n[o] : "?";
}

/* ---------- small helpers ---------- */
static int regular(const sysFSStat *st) { return (st->st_mode & DIR_MASK) == FILE_MODE; }
static int is_dir(const char *p) { sysFSStat st; return !sysLv2FsStat(p,&st) && (st.st_mode & DIR_MASK) == DIR_MODE; }
static int ensure_dir(const char *p) { return is_dir(p) ? 0 : sysLv2FsMkdir(p,0700) ? -1 : 0; }
static int stopped(void) { return H && H->stop && H->stop(H->user); }
static int64_t now(void) { return sysGetSystemTime(); }
static void hex(const uint8_t *b, unsigned n, char *out)
{ static const char d[] = "0123456789abcdef"; unsigned i;
  for (i = 0; i < n; ++i) { out[2*i] = d[b[i] >> 4]; out[2*i+1] = d[b[i] & 15]; } out[2*n] = 0; }
static uint32_t g32(const uint8_t *p) { return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3]; }
static uint64_t g64(const uint8_t *p) { return (uint64_t)g32(p) << 32 | g32(p+4); }
/* Text from files, folders or images the owner supplied: control bytes become '?' so a
 * report line or the screen cannot be split, recoloured or rewritten by it. */
static void clean_text(char *s) { for (; *s; ++s) if ((unsigned char)*s < 0x20 || *s == 0x7f) *s = '?'; }
static const char *rs(const char *s)
{
    static char ring[4][272]; static unsigned k;
    char *o = ring[k++ & 3];
    snprintf(o,sizeof(ring[0]),"%s",s ? s : ""); clean_text(o);
    return o;
}
static void note(const char *fmt, ...)
{ va_list a; va_start(a,fmt); vsnprintf(S->note,sizeof(S->note),fmt,a); va_end(a); }
static void sink(int force)
{
    int64_t t = now();
    if (!H || !H->sink) return;
    if (!force && last_sink && t >= last_sink && t - last_sink < 250000) return;
    last_sink = t;
    if (run_t0 && t >= run_t0) S->elapsed_us = (uint64_t)(t - run_t0);
    H->sink(H->user,S);
}
static int read_sfo(uint8_t sha[32], lz_sfo *info)
{
    const char *param = "/dev_bdvd/PS3_GAME/PARAM.SFO";
    sysFSStat s; struct ar_probe_report p;
    if (sysLv2FsStat(param,&s) || !regular(&s) || !s.st_size || s.st_size > sizeof(sfo_buf) ||
        ar_ps3_region_probe(param,0,(uint32_t)s.st_size,0,sfo_buf,sizeof(sfo_buf),&p) ||
        p.file_size != s.st_size) return -1;
    if (info) lz_parse_sfo(sfo_buf,(size_t)s.st_size,info);
    memcpy(sha,p.sha256,32);
    return 0;
}

/* ---------- buffered text writer ---------- */
struct wr { int fd, bad, cmp; size_t n; char buf[4096]; };
static void wr_flush(struct wr *w)
{
    static char got[4096];
    size_t off = 0;
    while (!w->bad && off < w->n) {
        u64 x = 0;
        if (w->cmp) { /* compare mode: the bytes must equal the existing file's next bytes */
            if (sysLv2FsRead(w->fd,got,w->n - off,&x) || !x || memcmp(got,w->buf + off,(size_t)x)) w->bad = 1;
        } else if (sysLv2FsWrite(w->fd,w->buf + off,w->n - off,&x) || !x) w->bad = 1;
        off += (size_t)x;
    }
    w->n = 0;
}
static void wr_printf(struct wr *w, const char *fmt, ...)
{
    va_list a; int k;
    if (w->n > sizeof(w->buf) - 512) wr_flush(w);
    va_start(a,fmt); k = vsnprintf(w->buf + w->n,sizeof(w->buf) - w->n,fmt,a); va_end(a);
    if (k < 0 || (size_t)k >= sizeof(w->buf) - w->n) { w->bad = 1; return; }
    w->n += (size_t)k;
}
static int wr_open(struct wr *w, const char *path)
{ memset(w,0,sizeof(*w)); return sysLv2FsOpen(path,SYS_O_WRONLY | SYS_O_CREAT | SYS_O_EXCL,&w->fd,0600,NULL,0) ? -1 : 0; }
static int wr_close(struct wr *w)
{
    wr_flush(w);
    if (sysLv2FsFsync(w->fd)) w->bad = 1;
    if (sysLv2FsClose(w->fd)) w->bad = 1;
    return w->bad ? -1 : 0;
}
/* Write-new then replace: the old copy stays until the new one is durable. */
static int replace_text(const char *path, void (*emit)(struct wr *))
{
    char tmp[160]; struct wr w; sysFSStat st;
    if (snprintf(tmp,sizeof(tmp),"%s.new",path) >= (int)sizeof(tmp)) return -1;
    if (!sysLv2FsStat(tmp,&st)) sysLv2FsUnlink(tmp);
    if (wr_open(&w,tmp)) return -1;
    emit(&w);
    if (wr_close(&w)) { sysLv2FsUnlink(tmp); return -1; }
    if (!sysLv2FsStat(path,&st) && sysLv2FsUnlink(path)) return -1;
    return sysLv2FsRename(tmp,path) ? -1 : 0;
}

/* ---------- inventory ---------- */
static int walk(void)
{
    int dirs[MAX_DEPTH]; size_t lens[MAX_DEPTH]; char rel[LZU_PATH], path[LZU_PATH + 16];
    int depth = 1, rc = 0;
    nE = 0; rel[0] = 0; lens[0] = 0;
    if (sysLv2FsOpenDir("/dev_bdvd",&dirs[0])) return -1;
    while (depth && !rc) {
        sysFSDirent ent; u64 n = 0; size_t name, base; sysFSStat st;
        memset(&ent,0,sizeof(ent));
        if (sysLv2FsReadDir(dirs[depth-1],&ent,&n)) { rc = -1; break; }
        if (!n) { sysLv2FsCloseDir(dirs[--depth]); continue; }
        name = ent.d_namlen;
        if (!name || name >= sizeof(ent.d_name)) { rc = -1; break; }
        if (!strcmp(ent.d_name,".") || !strcmp(ent.d_name,"..")) continue;
        if (ent.d_type != DT_DIR && ent.d_type != DT_REG) { rc = -1; break; }
        base = lens[depth-1];
        if (base + 1 + name >= sizeof(rel) || nE >= LZU_MAX_ENTRIES) { rc = -2; break; }
        rel[base] = 0;
        if (base) strcat(rel,"/");
        strcat(rel,ent.d_name);
        snprintf(path,sizeof(path),"/dev_bdvd/%s",rel);
        if (sysLv2FsStat(path,&st)) { rc = -1; break; }
        memset(&E[nE],0,sizeof(E[nE]));
        strcpy(E[nE].path,rel);
        E[nE].dir = ent.d_type == DT_DIR;
        if ((E[nE].dir && (st.st_mode & DIR_MASK) != DIR_MODE) || (!E[nE].dir && !regular(&st))) { rc = -1; break; }
        E[nE].size = E[nE].dir ? 0 : st.st_size; E[nE].stamp = E[nE].dir ? 0 : MT(st);
        ++nE;
        if (ent.d_type == DT_DIR) {
            if (depth == MAX_DEPTH || sysLv2FsOpenDir(path,&dirs[depth])) { rc = -1; break; }
            lens[depth++] = strlen(rel);
        }
    }
    while (depth) sysLv2FsCloseDir(dirs[--depth]);
    return rc;
}
static void emit_job(struct wr *w)
{
    char h[65]; hex(sfo_sha,32,h);
    wr_printf(w,"LAZARUS UNIFIED JOB/1\ntitle=%s\nrevision=%s\nsfo_sha256=%s\nrepresentation=mounted_logical_file_bytes\n"
              "journal=LZNARM2 direct staged JB folder\nentries=%u\n",title,revision,h,(unsigned)nE);
}
static void emit_inventory(struct wr *w)
{
    uint32_t i;
    wr_printf(w,"LZU-INVENTORY/1 %s %s %u\n",title,revision,(unsigned)nE);
    for (i = 0; i < nE; ++i) {
        if (E[i].dir) wr_printf(w,"D %s\n",E[i].path);
        else wr_printf(w,"F %llu %llu %s\n",(unsigned long long)E[i].size,(unsigned long long)E[i].stamp,E[i].path);
    }
}
/* Compares what emit() would write with an existing file, without loading it whole. */
static int same_text(const char *path, void (*emit)(struct wr *))
{
    static struct wr w; char tail; u64 x = 0;
    memset(&w,0,sizeof(w)); w.cmp = 1;
    if (sysLv2FsOpen(path,SYS_O_RDONLY,&w.fd,0,NULL,0)) return 0;
    emit(&w); wr_flush(&w);
    if (!w.bad && (sysLv2FsRead(w.fd,&tail,1,&x) || x)) w.bad = 1;
    sysLv2FsClose(w.fd);
    return !w.bad;
}

/* ---------- per-file NARM adapter ---------- */
static int f_header_identity(struct fctx *c, struct na_identity *id)
{
    uint8_t b[352]; u64 x = 0, pos = 0;
    if (c->fd[NA_MAP] < 0 && sysLv2FsOpen(c->map,SYS_O_RDONLY,&c->fd[NA_MAP],0,NULL,0)) { c->fd[NA_MAP] = -1; return -1; }
    if (sysLv2FsLSeek64(c->fd[NA_MAP],0,0,&pos) || sysLv2FsRead(c->fd[NA_MAP],b,sizeof(b),&x) || x != sizeof(b)) return -1;
    memset(id,0,sizeof(*id));
    id->size = g64(b+8); id->stamp = g64(b+16); id->representation = g32(b+32);
    memcpy(id->title,b+80,16); memcpy(id->revision,b+96,16); memcpy(id->path,b+112,NA_PATH);
    memcpy(id->fingerprint,b+304,32);
    id->title[15] = id->revision[15] = id->path[NA_PATH-1] = 0;
    return strcmp(id->path,c->e->path) ? -1 : 0;
}
static int f_identity(void *v, struct na_identity *id)
{
    struct fctx *c = v; sysFSStat src, held; int64_t t = now();
    if (c->offline) return f_header_identity(c,id);
    if (!c->sfo_ok || t < c->sfo_at || t - c->sfo_at > 1000000) {
        lz_sfo info; uint8_t s[32];
        if (read_sfo(s,&info) || !info.valid || strcmp(info.title_id,title) || strcmp(info.version,revision) ||
            memcmp(s,sfo_sha,32)) return -1;
        memcpy(c->sfo,s,32); c->sfo_at = t; c->sfo_ok = 1;
    }
    if (sysLv2FsStat(c->src,&src) || !regular(&src) || src.st_size != c->e->size || MT(src) != c->e->stamp) return -1;
    if (c->source_fd >= 0 && (sysLv2FsFStat(c->source_fd,&held) || held.st_size != src.st_size)) return -1;
    memset(id,0,sizeof(*id));
    strcpy(id->title,title); strcpy(id->revision,revision);
    snprintf(id->path,NA_PATH,"%s",c->e->path);
    id->size = src.st_size; id->stamp = MT(src); id->representation = NA_REP_LOGICAL;
    memcpy(id->fingerprint,c->sfo,32);
    return 0;
}
static int f_stop(void *v) { (void)v; return stopped(); }
static struct na_read f_source(void *v, uint64_t off, void *buf, uint32_t z, int reopen)
{
    struct fctx *c = v; struct ar_probe_report p; sysFSStat st;
    struct na_read r; int rc;
    memset(&r,0,sizeof(r)); r.status = NA_REOPEN_ERROR;
    if (c->offline) return r;
    if (reopen && c->source_fd >= 0) {
        rc = sysLv2FsClose(c->source_fd); c->source_fd = -1;
        if (rc) { r.raw = (uint32_t)rc; return r; }
    }
    if (c->source_fd < 0 && (rc = sysLv2FsOpen(c->src,SYS_O_RDONLY,&c->source_fd,0,NULL,0))) {
        c->source_fd = -1; r.raw = (uint32_t)rc; return r;
    }
    rc = sysLv2FsFStat(c->source_fd,&st);
    if (rc || !regular(&st)) { r.raw = (uint32_t)rc; return r; }
    ar_ps3_probe_fd(c->source_fd,st.st_size,off,z,0,buf,z,f_stop,c,&p);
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
static const char *f_path(const struct fctx *c, enum na_file k)
{ return k == NA_MAP ? c->map : k == NA_PACK ? c->out : NULL; }
static int f_open(struct fctx *c, enum na_file k, int flags)
{
    sysFSStat st; int rc; const char *p = f_path(c,k);
    if (!p) return -2;
    if (c->offline || S->action != LZU_A_RECOVER) flags = SYS_O_RDONLY;
    rc = sysLv2FsOpen(p,flags,&c->fd[k],0600,NULL,0);
    if (rc) { c->fd[k] = -1; return rc; }
    rc = sysLv2FsFStat(c->fd[k],&st);
    if (rc || !regular(&st)) { sysLv2FsClose(c->fd[k]); c->fd[k] = -1; return rc ? rc : -2; }
    return 0;
}
static int f_size(void *v, enum na_file k, uint64_t *n)
{
    struct fctx *c = v; sysFSStat st; uint32_t rc; const char *p = f_path(c,k);
    *n = 0;
    if (!p) return NA_ABSENT;
    rc = c->fd[k] >= 0 ? (uint32_t)sysLv2FsFStat(c->fd[k],&st) : (uint32_t)sysLv2FsStat(p,&st);
    if (rc) return rc == FS_MISSING && c->fd[k] < 0 ? NA_ABSENT : (int)rc;
    if (!regular(&st)) return -2;
    *n = st.st_size; return 0;
}
static int seek_to(int fd, uint64_t at)
{ u64 landed = 0; int rc = sysLv2FsLSeek64(fd,at,0,&landed); return rc ? rc : landed != at ? -2 : 0; }
static int f_read(void *v, enum na_file k, uint64_t at, void *buf, size_t n, size_t *got)
{
    struct fctx *c = v; u64 x = 0; int rc;
    *got = 0;
    /* read-write so later appends can reuse the handle; offline forces read-only */
    if (c->fd[k] < 0 && (rc = f_open(c,k,SYS_O_RDWR))) return rc;
    rc = seek_to(c->fd[k],at);
    if (!rc) rc = sysLv2FsRead(c->fd[k],buf,n,&x);
    if (!rc && x <= n) *got = (size_t)x;
    return rc ? rc : x > n ? -2 : 0;
}
static int raw_write(int fd, uint64_t at, const void *buf, size_t n, size_t *got)
{
    u64 x = 0; int rc = seek_to(fd,at);
    if (!rc) rc = sysLv2FsWrite(fd,buf,n,&x);
    *got = !rc && x <= n ? (size_t)x : 0;
    return rc ? rc : x > n ? -2 : 0;
}
static int f_write(void *v, enum na_file k, uint64_t at, const void *buf, size_t n, size_t *got)
{
    struct fctx *c = v; uint64_t eof = 0; int rc;
    *got = 0;
    if (c->offline || S->action != LZU_A_RECOVER) return -2;
    if ((rc = f_size(c,k,&eof))) return rc;
    if (k == NA_MAP && at != eof) return -2;
    if (c->fd[k] < 0 && (rc = f_open(c,k,SYS_O_RDWR))) return rc;
    /* Staged file: a later block may land past EOF after an unresolved region. The gap
     * is a placeholder the journal never references; it is never published while unresolved. */
    while (eof < at) {
        size_t w = 0, part = at - eof < sizeof(zeros) ? (size_t)(at - eof) : sizeof(zeros);
        if ((rc = raw_write(c->fd[k],eof,zeros,part,&w)) || !w) return rc ? rc : -2;
        eof += w;
    }
    return raw_write(c->fd[k],at,buf,n,got);
}
static int f_sync(void *v, enum na_file k)
{
    struct fctx *c = v; int rc;
    if (c->fd[k] < 0 && (rc = f_open(c,k,SYS_O_RDWR))) return rc;
    return sysLv2FsFsync(c->fd[k]);
}
static int f_trim(void *v, uint64_t n)
{
    struct fctx *c = v; uint64_t original = 0;
    int rc = f_size(c,NA_MAP,&original);
    if (c->offline || S->action != LZU_A_RECOVER) return -2;
    if (rc || n > original || original - n > (uint64_t)NA_BATCH * NA_REC + NA_REC || n < NA_HDR) return rc ? rc : -2;
    if (c->fd[NA_MAP] < 0 && (rc = f_open(c,NA_MAP,SYS_O_RDWR))) return rc;
    return sysLv2FsFtruncate(c->fd[NA_MAP],n);
}
static int f_unused(void *v) { (void)v; return -2; }
static int f_space(void *v, uint64_t *bytes)
{
    uint64_t a = 0, b = 0; uint32_t rc; (void)v;
    rc = lzr_fs_raw_free_pair(dest,&a,&b);
    if (!rc) rc = lz_space_pair(a,b);
    if (rc) return (int)rc;
    *bytes = b; return 0;
}
static uint64_t f_clock(void *v) { (void)v; return (uint64_t)now(); }

/* ---------- totals ---------- */
static void account(struct entry *e, int sign)
{
    uint64_t *t[] = {&S->unread,&S->failed,&S->conflict,&S->uncertain,&S->reads_ok,&S->read_errors,
                     &S->retries,&S->retry_recovered,&S->attempts,&S->source_us,&S->sync_us,&S->verify_us,&S->verified};
    uint64_t v[] = {e->unread,e->failed,e->conflict,e->uncertain,e->reads_ok,e->read_errors,e->retries,
                    e->recovered,e->attempts,e->source_us,e->sync_us,e->verify_us,e->verified};
    unsigned i;
    for (i = 0; i < sizeof(v)/sizeof(*v); ++i) *t[i] = sign > 0 ? *t[i] + v[i] : *t[i] - v[i];
    if (e->dir) return;
    if (e->state == LZU_F_COMPLETE) S->complete += sign; else if (e->state == LZU_F_PARTIAL) S->partial += sign;
    else if (e->state == LZU_F_ERROR) S->errors += sign; else S->pending += sign;
    if (e->structure == LZU_S_MATCH) S->struct_ok += sign;
    else if (e->structure == LZU_S_MISMATCH || e->structure == LZU_S_UNREADABLE) S->struct_warn += sign;
}
static void absorb(struct entry *e, const struct na_job *j)
{
    struct na_progress p;
    na_snapshot(j,&p,0);
    e->verified = p.verified; e->unread = p.unread; e->failed = p.failed; e->conflict = p.conflict;
    e->uncertain = p.uncertain; e->reads_ok = p.reads_ok; e->read_errors = p.read_errors;
    e->retries = p.retries; e->recovered = p.retry_recovered; e->attempts = p.attempts;
    e->source_us = p.source_us; e->sync_us = p.sync_us; e->verify_us = p.verify_us;
    e->sealed = (uint8_t)j->sealed;
    if (j->sealed) { memcpy(e->sha,j->final_sha,32); memcpy(e->md5,j->final_md5,16); }
}
static void f_notify(void *v)
{
    (void)v;
    if (!live) return;
    if (now() - last_sink < 250000 && last_sink) return;
    na_snapshot(&J,&S->file,1);
    sink(0);
}

/* ---------- structural header check ---------- */
#define BOOT_PATH "PS3_GAME/USRDIR/EBOOT.BIN"
static const char *expected_magic(const char *path)
{
    const char *base = strrchr(path,'/'), *dot;
    base = base ? base + 1 : path;
    dot = strrchr(base,'.');
    if (!strcmp(base,"EBOOT.BIN")) return "SCE\0";
    if (!strcmp(base,"PS3_DISC.SFB")) return ".SFB";
    if (!dot) return NULL;
    if (!strcasecmp(dot,".self") || !strcasecmp(dot,".sprx")) return "SCE\0";
    if (!strcasecmp(dot,".pam")) return "PAMF";
    if (!strcasecmp(dot,".sfo")) return "\0PSF";
    if (!strcasecmp(dot,".png")) return "\x89PNG";
    if (!strcasecmp(dot,".sgh") || !strcasecmp(dot,".sgd")) return "SGXD";
    if (!strcasecmp(dot,".at3")) return "RIFF";
    return NULL;
}
static uint8_t structure_of(const char *file, const char *rel, uint64_t size)
{
    const char *m = expected_magic(rel); uint8_t b[4]; int fd; u64 x = 0;
    if (!m) return LZU_S_NA;
    if (size < 4 || sysLv2FsOpen(file,SYS_O_RDONLY,&fd,0,NULL,0)) return LZU_S_UNREADABLE;
    if (sysLv2FsRead(fd,b,4,&x) || x != 4) x = 0;
    sysLv2FsClose(fd);
    return x != 4 ? LZU_S_UNREADABLE : memcmp(b,m,4) ? LZU_S_MISMATCH : LZU_S_MATCH;
}

/* ---------- job layout ---------- */
/* Filesystem-safe cut of the disc's own PARAM.SFO TITLE, for the *published* name only: never
 * used for the internal job/staging path, which stays keyed by title id + revision (stable,
 * ASCII, independent of what this function does). Drops path separators and control bytes,
 * collapses whitespace, leaves other bytes (incl. multi-byte UTF-8) alone, bounded length. */
static void sanitize_name(const char *in, char *out, size_t cap)
{
    size_t o = 0; int sp = 1;
    for (; in && *in && o + 1 < cap; ++in) {
        unsigned char c = (unsigned char)*in;
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' ||
            c == '<' || c == '>' || c == '|' || c < 0x20 || c == 0x7f) continue;
        if (c == ' ') { if (sp) continue; sp = 1; } else sp = 0;
        out[o++] = (char)c;
    }
    while (o && out[o-1] == ' ') --o;
    out[o] = 0;
}
/* The one name a recovered disc is published under, everywhere outside the job folder:
 * "<game title> [<TITLE_ID>]", or just the TITLE_ID if the title is empty/unreadable/all-stripped. */
static void display_name(char *out, size_t cap)
{
    if (game_name[0]) snprintf(out,cap,"%.44s [%.15s]",game_name,title);
    else snprintf(out,cap,"%.15s",title);
}
/* Same naming-format-change safety as iso_paths(): a title already published to GAMES under the
 * old "<TITLE_ID>-LAZARUS" name keeps it for life; only a title not yet published there gets the
 * new, friendlier name. */
static void games_name(char *out, size_t cap)
{
    char legacy[64], probe[160]; sysFSStat st;
    snprintf(legacy,sizeof(legacy),"%s-LAZARUS",title);
    snprintf(probe,sizeof(probe),"%s/GAMES/%s",dest,legacy);
    if (!sysLv2FsStat(probe,&st)) { snprintf(out,cap,"%s",legacy); return; }
    display_name(out,cap);
}
static int publish_intent;
static void job_paths(void)
{
    char rev[16]; size_t i, k = 0; sysFSStat st; char pub[160];
    for (i = 0; revision[i] && k < sizeof(rev) - 1; ++i) if (revision[i] != '.') rev[k++] = revision[i];
    rev[k] = 0;
    snprintf(job,sizeof(job),"%s/" LZU_ROOT_DIR "/%s-%s",dest,title,rev);
    snprintf(jb,sizeof(jb),"%s/JB/%s-LAZARUS",job,title);
    snprintf(pub,sizeof(pub),"%s/PUBLISHED.LZU",job);
    S->published = publish_intent = 0;
    if (!sysLv2FsStat(pub,&st) && regular(&st) && st.st_size < sizeof(jb)) {
        int fd; u64 x = 0; char t[sizeof(jb)];
        if (!sysLv2FsOpen(pub,SYS_O_RDONLY,&fd,0,NULL,0)) {
            if (!sysLv2FsRead(fd,t,st.st_size,&x) && x == st.st_size) {
                char name[64], target[128], legacy[128];
                t[x] = 0; if (x && t[x-1] == '\n') t[x-1] = 0;
                games_name(name,sizeof(name));
                snprintf(target,sizeof(target),"%s/GAMES/%s",dest,name);
                snprintf(legacy,sizeof(legacy),"%s/GAMES/%s-LAZARUS",dest,title);
                /* A publish intent recorded under the pre-rename-format naming (power cut between
                 * writing PUBLISHED.LZU and the rename) is still honored after a naming-format
                 * change: either the current name or the old "<TITLE_ID>-LAZARUS" one matches. */
                if ((x == strlen(target)+1 && !strcmp(t,target)) ||
                    (x == strlen(legacy)+1 && !strcmp(t,legacy))) {
                    if (is_dir(t) && !is_dir(jb)) {
                        strcpy(jb,t); S->published = 1;
                        snprintf(S->games_path,sizeof(S->games_path),"%s",t);
                    } else if (is_dir(jb)) publish_intent = 1;
                }
            }
            sysLv2FsClose(fd);
        }
    }
}
static void fctx_init(struct fctx *c, const struct entry *e, uint32_t i, int offline)
{
    memset(c,0,sizeof(*c));
    c->fd[0] = c->fd[1] = c->fd[2] = c->source_fd = -1;
    c->e = e; c->offline = offline;
    snprintf(c->src,sizeof(c->src),"/dev_bdvd/%s",e->path);
    snprintf(c->map,sizeof(c->map),"%s/maps/%05u.narm",job,(unsigned)i);
    snprintf(c->out,sizeof(c->out),"%s/%s",jb,e->path);
}
static void fctx_close(struct fctx *c)
{
    unsigned k;
    for (k = 0; k < 3; ++k) if (c->fd[k] >= 0) { sysLv2FsClose(c->fd[k]); c->fd[k] = -1; }
    if (c->source_fd >= 0) { sysLv2FsClose(c->source_fd); c->source_fd = -1; }
}

/* Opens (or creates) the file's journal and optionally works on it. */
enum work { W_LOAD, W_SWEEP, W_ADAPT, W_VERIFY };
static enum na_status work(uint32_t i, enum work w)
{
    static struct fctx c;
    struct entry *e = &E[i];
    struct na_ops ops = {&c,f_identity,f_source,f_size,f_read,f_write,f_sync,f_trim,f_unused,f_unused,
                         f_space,f_stop,f_notify,f_clock};
    struct na_policy pol = {65536,1,16384,7,7,200000,0,RESERVE,NA_MODE_DIRECT,4u << 20};
    uint64_t msize = 0, osize = 0, token = (uint64_t)now() ^ ((uint64_t)i << 20);
    int create, rm, ro;
    enum na_status st;
    if (e->dir) return NA_OK;
    account(e,-1);
    if (w == W_VERIFY) e->checked = 0;
    fctx_init(&c,e,i,offline_mode || w == W_VERIFY);
    S->index = i; snprintf(S->current,sizeof(S->current),"%s",e->path);
    if (!e->size) { /* empty file: nothing to read; the staged file must exist and be empty */
        sysFSStat st0; int fd;
        if (w != W_LOAD && w != W_VERIFY && sysLv2FsStat(c.out,&st0) &&
            !sysLv2FsOpen(c.out,SYS_O_WRONLY | SYS_O_CREAT | SYS_O_EXCL,&fd,0600,NULL,0)) {
            sysLv2FsFsync(fd); sysLv2FsClose(fd);
        }
        if (!sysLv2FsStat(c.out,&st0) && regular(&st0) && !st0.st_size) {
            lz_sha256 h; lz_md5 m;
            lz_sha256_init(&h); lz_sha256_final(&h,e->sha); lz_md5_init(&m); lz_md5_final(&m,e->md5);
            e->state = LZU_F_COMPLETE; e->sealed = 1; e->structure = LZU_S_NA; e->checked = 1;
        } else e->state = w == W_VERIFY ? LZU_F_ERROR : LZU_F_PENDING;
        account(e,1); return e->state == LZU_F_COMPLETE ? NA_OK : NA_PARTIAL;
    }
    rm = f_size(&c,NA_MAP,&msize); ro = f_size(&c,NA_PACK,&osize);
    if (rm != NA_ABSENT && rm) { e->state = LZU_F_ERROR; account(e,1); return NA_STORAGE; }
    create = rm == NA_ABSENT || (!msize && (ro == NA_ABSENT || !osize));
    if (create && (w == W_LOAD || w == W_VERIFY)) {
        e->state = LZU_F_PENDING; e->unread = e->size; account(e,1); return NA_PARTIAL;
    }
    if (create) {
        if (ro != NA_ABSENT && osize) { e->state = LZU_F_ERROR; account(e,1);
            note("Unexpected staged file without journal: %.100s",e->path); return NA_OUTPUT; }
        if ((rm == NA_ABSENT && f_open(&c,NA_MAP,SYS_O_RDWR | SYS_O_CREAT | SYS_O_EXCL)) ||
            (ro == NA_ABSENT && f_open(&c,NA_PACK,SYS_O_RDWR | SYS_O_CREAT | SYS_O_EXCL))) {
            fctx_close(&c); e->state = LZU_F_ERROR; account(e,1); return NA_STORAGE;
        }
    }
    pol.pack_limit = e->size * 2 + NA_IO_MAX;
    live = &c;
    st = na_open(&J,&ops,&pol,token,token,create,scratch,check,sizeof(scratch));
    if (st == NA_OK) {
        int sealed_before = J.sealed;
        J.want_md5 = 1;
        if (w == W_VERIFY) st = J.sealed ? na_verify_output(&J) : NA_PARTIAL;
        else if (w != W_LOAD && !J.sealed) {
            J.pass_cap = w == W_SWEEP ? 1 : 0;
            /* one new bounded retry round per user-started recovery, only once exhausted */
            if (w == W_ADAPT && !J.exporting && na_exhausted(&J)) st = na_round(&J);
            if (st == NA_OK && !J.exporting) st = na_recover(&J,200000);
            if (st == NA_OK) st = na_export(&J);
        }
        absorb(e,&J);
        /* sealed now by an export in this call (full readback), or re-verified just now */
        if ((w == W_VERIFY && st == NA_OK) || (!sealed_before && J.sealed && st == NA_OK)) e->checked = 1;
        if (w == W_LOAD && J.sealed) st = NA_OK;
        if (w == W_VERIFY && st != NA_OK) e->state = LZU_F_ERROR;
        else e->state = J.sealed ? LZU_F_COMPLETE : (J.verified || J.attempts) ? LZU_F_PARTIAL : LZU_F_PENDING;
        if (e->sealed) e->structure = structure_of(c.out,e->path,e->size);
        S->last = st;
    } else {
        /* offline, an unsealed journal cannot be opened read-only: unknown, not failed */
        e->state = offline_mode ? LZU_F_PARTIAL : LZU_F_ERROR; S->last = st;
    }
#ifdef LZ_LAZARUS_HOST
    if (st != NA_OK && st != NA_PARTIAL && st != NA_LIMIT)
        fprintf(stderr,"LZU work=%d file=%s status=%s raw=0x%08X error=%s\n",(int)w,e->path,
                na_status_name(st),(unsigned)J.raw_io,na_status_name(J.error));
#endif
    live = NULL;
    na_close(&J);
    fctx_close(&c);
    account(e,1);
    sink(1);
    return st;
}

/* ---------- reports ---------- */
static void emit_manifest(struct wr *w)
{
    static const char *const st[] = {"PENDING","COMPLETE","PARTIAL","ERROR"};
    static const char *const sc[] = {"-","MAGIC_OK","MAGIC_MISMATCH","UNREADABLE"};
    uint32_t i; char a[65], b[33];
    wr_printf(w,"LZU-MANIFEST/1 %s %s files=%u complete=%u sha256+md5 of staged bytes\n",
              title,revision,(unsigned)S->files,(unsigned)S->complete);
    for (i = 0; i < nE; ++i) {
        const struct entry *e = &E[i];
        if (e->dir) { wr_printf(w,"D %s\n",e->path); continue; }
        if (e->sealed) { hex(e->sha,32,a); hex(e->md5,16,b); } else { strcpy(a,"-"); strcpy(b,"-"); }
        wr_printf(w,"F %s %s %llu %llu %s %s %s\n",st[e->state & 3],sc[e->structure & 3],
                  (unsigned long long)e->size,(unsigned long long)e->verified,a,b,e->path);
    }
}
static void emit_report(struct wr *w)
{
    unsigned i, shown = 0;
    static const char *const sc[] = {"-","MAGIC_OK","MAGIC_MISMATCH","UNREADABLE"};
    wr_printf(w,"LAZARUS UNIFIED REPORT/1\naction=%s outcome=%s last_status=%s\n",
              S->action == LZU_A_RECOVER ? "RECOVER" : S->action == LZU_A_VERIFY ? "VERIFY" :
              S->action == LZU_A_PUBLISH ? "PUBLISH" : S->action == LZU_A_RAW_TO_ISO ? "RAW_TO_ISO" : "INSPECT",
              lzu_outcome_name(S->outcome),na_status_name(S->last));
    wr_printf(w,"media=%s revision=%s source=mounted_logical_file_bytes destination=%s\njob=%s\njb_folder=%s published=%s\n",
              title,revision,dest,job,jb,S->published ? "YES" : "NO");
    wr_printf(w,"files=%u dirs=%u complete=%u partial=%u pending=%u errors=%u\n",S->files,S->dirs,S->complete,
              S->partial,S->pending,S->errors);
    wr_printf(w,"bytes total=%llu verified=%llu unread=%llu failed=%llu uncertain=%llu conflicting=%llu\n",
              (unsigned long long)S->total,(unsigned long long)S->verified,(unsigned long long)S->unread,
              (unsigned long long)S->failed,(unsigned long long)S->uncertain,(unsigned long long)S->conflict);
    wr_printf(w,"reads attempts=%llu ok=%llu errors=%llu retries=%llu recovered_after_retry=%llu adaptive_used=%s\n",
              (unsigned long long)S->attempts,(unsigned long long)S->reads_ok,(unsigned long long)S->read_errors,
              (unsigned long long)S->retries,(unsigned long long)S->retry_recovered,S->adaptive ? "YES" : "NO");
    wr_printf(w,"time_us session_elapsed=%llu journal_cumulative_source_read=%llu journal_cumulative_sync=%llu "
              "journal_cumulative_readback=%llu",(unsigned long long)S->elapsed_us,
              (unsigned long long)S->source_us,(unsigned long long)S->sync_us,(unsigned long long)S->verify_us);
    for (i = LZU_P_MEDIA; i < LZU_P_DONE; ++i)
        if (S->phase_us[i]) wr_printf(w," phase_%u=%llu",i,(unsigned long long)S->phase_us[i]);
    wr_printf(w," (phase_N = this session; journal_cumulative = all sessions of this job)");
    wr_printf(w,"\nsession_verified=%llu space need=%llu free=%llu\n",(unsigned long long)S->session_verified,
              (unsigned long long)S->need,(unsigned long long)S->free);
    wr_printf(w,"integrity=%s reference=NOT_TESTED structure=%s playability=UNTESTED\n",
              S->action == LZU_A_INSPECT ? "NOT_APPLICABLE" : S->verified_all ? "VERIFIED_READBACK_THIS_SESSION" : "NOT_FULLY_VERIFIED",
              S->struct_warn ? "STRUCTURAL_WARNING" : S->struct_ok ? "MAGIC_OK" : "NOT_CHECKED");
    wr_printf(w,"structure_checked ok=%u warn=%u\n",S->struct_ok,S->struct_warn);
    if (S->ask_confirmed) wr_printf(w,"owner_confirmed_unplayable_copy=YES\n");
    if (S->ejected == 1) wr_printf(w,"eject=DONE\n");
    else if (S->ejected == 2) wr_printf(w,"eject=FAILED rc=0x%08x\n",(unsigned)S->eject_rc);
    else wr_printf(w,"eject=NOT_TRIED\n");
    wr_printf(w,"representation=%s game_data_headers_ok=%u/%u top_level_headers_ok=%u/%u eboot_sce=%s reinsertions=%u\n",
              rep_name(S->rep),S->rep_data_ok,S->rep_data_checked,S->rep_top_ok,S->rep_top_checked,
              S->eboot_sce < 0 ? "NOT_CHECKED" : S->eboot_sce ? "YES" : "NO",S->reinserts);
    if (S->key != LZU_K_NOT_TRIED) {
        /* D-036: the key itself is never written; only which owner file supplied it */
        wr_printf(w,"disc_key=%s key_files=%u keys_tested=%u detection=%s raw_match=%s logical_match=%s key_file=%s label=%s\n",
                  lzu_key_name(S->key),S->key_files,S->keys_tested,S->key_detect[0] ? S->key_detect : "-",
                  S->key_raw_match ? "YES" : "NO",S->key_logical_match ? "YES" : "NO",
                  S->key == LZU_K_MATCHED ? rs(S->key_file) : "-",S->key == LZU_K_MATCHED ? rs(S->key_label) : "-");
    }
    if (S->dec != LZU_D_NONE) {
        static const char *const rb[] = {"NOT_RUN","MATCHES_WRITE_JOURNAL","DIFFERS","INCOMPLETE"};
        /* readback = what was written can be read back; content checks = compared with the disc itself;
         * independent reference = a source other than this acquisition (only the earlier backup, partially) */
        wr_printf(w,"decrypted_image=%s path=%s readback=%s content_checks=%s independent_reference=%s\n",
                  lzu_dec_name(S->dec),S->dec_path[0] ? rs(S->dec_path) : "-",rb[S->dec_readback & 3],
                  S->dec_checked ? lzu_backup_name(S->backup) : "NOT_RUN",
                  S->cmp_state == 1 ? "EARLIER_BACKUP_EQUAL_WHERE_PRESENT" : "NOT_TESTED");
        wr_printf(w,"decrypted_image_bytes=%llu/%llu resumed_from=%llu this_session=%llu read_errors=%llu retries=%llu",
                  (unsigned long long)S->dec_done,
                  (unsigned long long)S->dec_total,(unsigned long long)S->dec_resume_from,(unsigned long long)S->dec_session,
                  (unsigned long long)S->dec_read_errors,(unsigned long long)S->dec_retries);
        if (S->dec == LZU_D_READ_ERROR) wr_printf(w," unreadable_lba=%llu",(unsigned long long)S->dec_bad_lba);
        wr_printf(w,"\n");
    }
    if (S->key == LZU_K_MATCHED && S->ob_state != LZU_B_NONE) {
        static const char *const cs[] = {"NOT_COMPARED","EQUAL","DIFFERENT","INCOMPLETE"};
        wr_printf(w,"earlier_owner_backup=%s path=%s parts=%u/%u files_present=%u/%u compare=%s bytes=%llu different_sectors=%llu",
                  lzu_backup_name(S->ob_state),rs(S->ob_path),S->ob_parts,S->ob_parts_expected,S->ob_present,S->ob_files,
                  cs[S->cmp_state & 3],(unsigned long long)S->cmp_bytes,(unsigned long long)S->cmp_diff_sectors);
        if (S->cmp_diff_sectors) wr_printf(w," first_different_lba=%llu",(unsigned long long)S->cmp_first_diff);
        wr_printf(w,"\n");
    }
    if (S->backup != LZU_B_NONE || S->rep == LZU_R_UNDECRYPTED) {
        uint32_t k, listed = 0; char a[65], b[33];
        wr_printf(w,"%s=%s path=%s parts=%u/%u bytes=%llu/%llu sfo_identical=%s\n",
                  S->dec_checked ? "decrypted_image_check" : "owner_backup",lzu_backup_name(S->backup),
                  S->backup_path[0] ? rs(S->backup_path) : "-",S->b_parts,S->b_parts_expected,(unsigned long long)S->b_avail,
                  (unsigned long long)S->b_volume,S->b_sfo_identical ? "YES" : "NO");
        wr_printf(w,"owner_backup_files present=%u/%u missing_bytes=%llu layout_differences=%u read_errors=%u\n",
                  S->b_present,S->b_files,(unsigned long long)S->b_missing_bytes,S->b_layout_diff,S->b_read_errors);
        wr_printf(w,"owner_backup_vs_disc unencrypted_files_equal=%u different=%u iso_only_update=%s encrypted_area=NOT_COMPARABLE_WITH_THIS_DISC\n",
                  S->b_plain_equal,S->b_plain_diff,S->b_iso_only_update ? "YES" : "NO");
        wr_printf(w,"owner_backup_headers ok=%u warn=%u hashed=%u reference=%s matched=%u different=%u\n",S->b_hdr_ok,
                  S->b_hdr_warn,S->b_hashed,ref_tested ? (S->b_ref_diff ? "MISMATCH" : S->b_ref_match == S->b_files ?
                  "MATCHED" : "PARTIAL") : "NOT_TESTED",S->b_ref_match,S->b_ref_diff);
        for (k = 0; IF && k < nIF; ++k) {
            if (IF[k].dir) continue;
            if (BR && BR[k].state == 1) { hex(BR[k].sha,32,a); hex(BR[k].md5,16,b);
                wr_printf(w,"B %s %s %llu %s\n",a,b,(unsigned long long)IF[k].size,rs(IF[k].path)); }
            else if (!lzi_file_present(&IMG,&IF[k]) && listed < 200) {
                wr_printf(w,"missing_in_backup %llu %s\n",(unsigned long long)IF[k].size,rs(IF[k].path)); ++listed; }
        }
    }
    for (i = 0; i < nE && shown < 24; ++i)
        if (!E[i].dir && (E[i].structure == LZU_S_MISMATCH || E[i].structure == LZU_S_UNREADABLE)) {
            wr_printf(w,"structure %s %s\n",sc[E[i].structure],E[i].path); ++shown; }
    for (i = 0, shown = 0; job_ok && S->action != LZU_A_INSPECT && i < nE && shown < 24; ++i)
        if (!E[i].dir && E[i].state != LZU_F_COMPLETE) {
            wr_printf(w,"unresolved %s state=%s verified=%llu/%llu failed=%llu conflict=%llu\n",E[i].path,
                      E[i].state == LZU_F_ERROR ? "STAGED_MISMATCH_OR_UNREADABLE" : "INCOMPLETE",
                      (unsigned long long)E[i].verified,(unsigned long long)E[i].size,
                      (unsigned long long)E[i].failed,(unsigned long long)E[i].conflict); ++shown; }
    if (S->note[0]) wr_printf(w,"note=%s\n",rs(S->note));
    wr_printf(w,"END\n");
}
static void emit_raw_report(struct wr *w);
static void write_reports(void)
{
    char path[160], root[64]; struct wr w;
    int64_t t0 = now();
    const char *dir = job;
    S->phase = LZU_P_REPORT;
    snprintf(root,sizeof(root),"%s/" LZU_ROOT_DIR,dest);
    if (!job[0] || !is_dir(job) || S->action == LZU_A_INSPECT) dir = ensure_dir(root) ? NULL : root;
    if (dir) {
        snprintf(path,sizeof(path),"%s/MANIFEST.LZU",job);
        if (nE && job_ok && dir == job && S->action != LZU_A_INSPECT) replace_text(path,emit_manifest);
        snprintf(path,sizeof(path),"%s/%s-%s-%lld.txt",dir,S->action == LZU_A_INSPECT ? "INSPECT" : "REPORT",
                 title[0] ? title : "NODISC",(long long)now());
        if (!wr_open(&w,path)) { if (S->action == LZU_A_PRESERVE_RAW) emit_raw_report(&w); else emit_report(&w); if (!wr_close(&w)) snprintf(S->report,sizeof(S->report),"%s",path); }
    }
    S->phase_us[LZU_P_REPORT] += (uint64_t)(now() - t0);
}

/* ---------- actions ---------- */
static int identify(void)
{
    lz_sfo info;
    S->phase = LZU_P_MEDIA; sink(1);
    if (read_sfo(sfo_sha,&info) || !info.valid || strlen(info.title_id) != 9 || strlen(info.version) != 5) return -1;
    strcpy(title,info.title_id); strcpy(revision,info.version);
    strcpy(S->title,title); strcpy(S->revision,revision);
    sanitize_name(info.title,game_name,sizeof(game_name));
    return 0;
}
static int load_inventory_file(void)
{
    /* Offline: parse INVENTORY.LZU written by a previous run. */
    char path[160], *buf, *p, *end; sysFSStat st; int fd; u64 x = 0, got = 0; unsigned count = 0;
    snprintf(path,sizeof(path),"%s/INVENTORY.LZU",job);
    if (sysLv2FsStat(path,&st) || !regular(&st) || st.st_size > (UINT64_C(4) << 20)) return -1;
    if (!(buf = malloc((size_t)st.st_size + 1))) return -1;
    if (sysLv2FsOpen(path,SYS_O_RDONLY,&fd,0,NULL,0)) { free(buf); return -1; }
    while (got < st.st_size && !sysLv2FsRead(fd,buf + got,st.st_size - got,&x) && x) got += x;
    sysLv2FsClose(fd);
    if (got != st.st_size) { free(buf); return -1; }
    buf[got] = 0; nE = 0;
    p = strchr(buf,'\n');
    if (strncmp(buf,"LZU-INVENTORY/1 ",16) || !p || sscanf(buf + 16,"%*s %*s %u",&count) != 1) { free(buf); return -1; }
    for (++p; *p && nE < LZU_MAX_ENTRIES; p = end + 1) {
        unsigned long long a = 0, b = 0; int n = 0;
        end = strchr(p,'\n'); if (!end) break; *end = 0;
        memset(&E[nE],0,sizeof(E[nE]));
        if (p[0] == 'D' && p[1] == ' ') { E[nE].dir = 1; snprintf(E[nE].path,LZU_PATH,"%s",p + 2); }
        else if (p[0] == 'F' && sscanf(p,"F %llu %llu %n",&a,&b,&n) == 2 && n) {
            E[nE].size = a; E[nE].stamp = b; snprintf(E[nE].path,LZU_PATH,"%s",p + n);
        } else break;
        ++nE;
    }
    free(buf);
    return nE == count ? 0 : -1;
}
static int find_offline_job(void)
{
    /* Without a readable disc, the first job folder under <dest>/LAZARUS is used. */
    char root[64], path[160]; int fd; sysFSDirent ent; u64 n = 0;
    snprintf(root,sizeof(root),"%s/" LZU_ROOT_DIR,dest);
    if (sysLv2FsOpenDir(root,&fd)) return -1;
    while (!sysLv2FsReadDir(fd,&ent,&n) && n) {
        char t[16] = "", r[16] = "", line[96]; int jf; u64 x = 0; char buf[512];
        if (ent.d_type != DT_DIR || ent.d_name[0] == '.') continue;
        if (snprintf(path,sizeof(path),"%s/%s/JOB.LZU",root,ent.d_name) >= (int)sizeof(path)) continue;
        if (sysLv2FsOpen(path,SYS_O_RDONLY,&jf,0,NULL,0)) continue;
        memset(buf,0,sizeof(buf));
        sysLv2FsRead(jf,buf,sizeof(buf) - 1,&x); sysLv2FsClose(jf);
        { char *a = strstr(buf,"title="), *b = strstr(buf,"revision=");
          if (a && b && sscanf(a,"title=%15s",t) == 1 && sscanf(b,"revision=%15s",r) == 1) {
              strcpy(title,t); strcpy(revision,r); strcpy(S->title,t); strcpy(S->revision,r);
              (void)line; sysLv2FsCloseDir(fd); return 0; } }
    }
    sysLv2FsCloseDir(fd);
    return -1;
}
static void totals_reset(void)
{
    uint32_t i;
    S->files = S->dirs = 0; S->total = 0;
    for (i = 0; i < nE; ++i) { if (E[i].dir) ++S->dirs; else { ++S->files; S->total += E[i].size; } }
    S->complete = S->partial = S->errors = S->struct_ok = S->struct_warn = 0; S->pending = S->files;
    S->verified = S->unread = S->failed = S->conflict = S->uncertain = 0;
    S->reads_ok = S->read_errors = S->retries = S->retry_recovered = S->attempts = 0;
    S->source_us = S->sync_us = S->verify_us = 0;
}
/* Counts entries under the staged JB folder; with every inventory path present and of the
 * right type, an equal count means nothing was added. */
static int count_tree(const char *root, uint32_t *count)
{
    int dirs[MAX_DEPTH]; static char paths[MAX_DEPTH][448]; int depth = 1;
    *count = 0;
    if (snprintf(paths[0],sizeof(paths[0]),"%s",root) >= (int)sizeof(paths[0]) ||
        sysLv2FsOpenDir(root,&dirs[0])) return -1;
    while (depth) {
        sysFSDirent ent; u64 n = 0;
        memset(&ent,0,sizeof(ent));
        if (sysLv2FsReadDir(dirs[depth-1],&ent,&n)) break;
        if (!n) { sysLv2FsCloseDir(dirs[--depth]); continue; }
        if (!strcmp(ent.d_name,".") || !strcmp(ent.d_name,"..")) continue;
        if (++*count > LZU_MAX_ENTRIES) break;
        if (ent.d_type == DT_DIR) {
            static char next[448];
            if (depth == MAX_DEPTH ||
                snprintf(next,sizeof(next),"%s/%s",paths[depth-1],ent.d_name) >= (int)sizeof(next)) break;
            memcpy(paths[depth],next,sizeof(next));
            if (sysLv2FsOpenDir(paths[depth],&dirs[depth])) break;
            ++depth;
        }
    }
    if (depth) { while (depth) sysLv2FsCloseDir(dirs[--depth]); return -1; }
    return 0;
}
static enum lzu_outcome blocked(const char *why)
{ if (why) note("%s",why); return LZU_O_BLOCKED; }
static enum lzu_outcome open_job(int create_ok)
{
    char path[160]; sysFSStat st; uint32_t i;
    int64_t t0 = now();
    S->phase = LZU_P_INVENTORY; sink(1);
    /* Recover already walked the source for the probe. Bind the job to that inventory. */
    if (!create_ok && walk()) return blocked("Could not read the disc file tree (or more than 8192 entries).");
    job_paths();
    totals_reset();
    snprintf(path,sizeof(path),"%s/JOB.LZU",job);
    if (!sysLv2FsStat(path,&st)) {
        char inv[160]; snprintf(inv,sizeof(inv),"%s/INVENTORY.LZU",job);
        if (!same_text(path,emit_job) || !same_text(inv,emit_inventory))
            return blocked("A job for this title exists but the disc identity or file tree differs. Nothing changed.");
        S->resumed = 1;
    } else {
        char root[64], sub[160];
        struct wr w;
        if (!create_ok) return blocked("No recovery job for this disc on the selected destination.");
        snprintf(root,sizeof(root),"%s/" LZU_ROOT_DIR,dest);
        snprintf(sub,sizeof(sub),"%s/JB",job);
        if (ensure_dir(root) || ensure_dir(job) || ensure_dir(sub)) return blocked("Cannot create the job folder.");
        snprintf(sub,sizeof(sub),"%s/maps",job);
        if (ensure_dir(sub) || ensure_dir(jb)) return blocked("Cannot create the job folder.");
        snprintf(sub,sizeof(sub),"%s/INVENTORY.LZU",job);
        if (wr_open(&w,sub)) return blocked("Cannot create the inventory.");
        emit_inventory(&w);
        if (wr_close(&w)) return blocked("Cannot write the inventory.");
        if (wr_open(&w,path)) return blocked("Cannot create the job file.");
        emit_job(&w);
        if (wr_close(&w)) return blocked("Cannot write the job file.");
    }
    if (create_ok && S->published) return blocked("Already in GAMES (published earlier). Verify Backup checks it again.");
    job_ok = 1;
    if (create_ok) for (i = 0; i < nE; ++i) if (E[i].dir) {
        char d[448];
        if (snprintf(d,sizeof(d),"%s/%s",jb,E[i].path) >= (int)sizeof(d) || ensure_dir(d))
            return blocked("Cannot create the staged folder tree.");
    }
    S->phase_us[LZU_P_INVENTORY] += (uint64_t)(now() - t0);
    for (i = 0; i < nE; ++i) {
        if (stopped()) return LZU_O_CANCELLED;
        if (!E[i].dir) work(i,W_LOAD);
    }
    return LZU_O_NONE;
}
static enum lzu_outcome space_check(void)
{
    uint64_t need = RESERVE + (UINT64_C(4) << 20), a = 0, b = 0; uint32_t i, rc;
    int usb = strncmp(dest,"/dev_usb",8) == 0;
    S->phase = LZU_P_SPACE; sink(1);
    for (i = 0; i < nE; ++i) {
        const struct entry *e = &E[i]; uint64_t have = 0; sysFSStat st; char out[448];
        if (e->dir || e->state == LZU_F_COMPLETE) continue;
        if (usb && e->size > FAT32_MAX)
            return blocked("A file is 4 GiB or larger; FAT32 cannot hold it. Use the internal HDD.");
        if (snprintf(out,sizeof(out),"%s/%s",jb,e->path) >= (int)sizeof(out)) return blocked("A staged path is too long.");
        if (!sysLv2FsStat(out,&st)) have = st.st_size < e->size ? st.st_size : e->size;
        need += e->size - have + (e->size / 65536 + 2) * 12 * NA_REC + NA_HDR;
    }
    rc = lzr_fs_raw_free_pair(dest,&a,&b);
    if (!rc) rc = lz_space_pair(a,b);
    S->need = need; S->free = rc ? 0 : b;
    if (rc) return blocked("Free space is unknown on this destination; refusing to start.");
    if (b < need) {
        note("Needs %llu MiB free, reports %llu MiB. Nothing was started.",
             (unsigned long long)(need >> 20),(unsigned long long)(b >> 20));
        return LZU_O_BLOCKED;
    }
    return LZU_O_NONE;
}
/* Re-reads every staged file and matches it with its journal (exact size, per-cell hashes,
 * SHA-256, MD5). Read-only. Returns NONE when every file matched, else why not. */
static enum lzu_outcome verify_staged(int only_unchecked)
{
    uint32_t i, count = 0, bad = 0; int64_t t0 = now(); char out[448]; sysFSStat st;
    S->phase = LZU_P_VERIFY; sink(1);
    for (i = 0; i < nE; ++i) {
        struct entry *e = &E[i];
        if (stopped()) return LZU_O_CANCELLED;
        if (snprintf(out,sizeof(out),"%s/%s",jb,e->path) >= (int)sizeof(out)) return blocked("A staged path is too long.");
        if (e->dir) { if (!is_dir(out)) ++bad; continue; }
        if (only_unchecked && e->checked) continue;
        if (!e->sealed || sysLv2FsStat(out,&st) || !regular(&st) || st.st_size != e->size) {
            account(e,-1); e->checked = 0; if (e->sealed) e->state = LZU_F_ERROR; account(e,1); ++bad; continue;
        }
        if (work(i,W_VERIFY) == NA_CANCEL) return LZU_O_CANCELLED;
        if (!e->checked) ++bad;
    }
    if (count_tree(jb,&count) || count != nE) {           /* also at the end of Recover, before GAMES */
        note("The staged folder has entries that are not in the disc inventory."); ++bad;
    }
    S->phase_us[LZU_P_VERIFY] += (uint64_t)(now() - t0);
    for (i = 0; i < nE; ++i) if (!E[i].dir && !E[i].checked) ++bad;
    S->verified_all = !bad && S->complete == S->files;
    S->mismatch = bad;
    return bad ? LZU_O_PARTIAL : LZU_O_NONE;
}
/* Header evidence, not an authentication result. Paths are proxies, not a region map. */
static int data_area(const char *p) { return !strncmp(p,"PS3_GAME/USRDIR/",16); }
static int top_level(const char *p)
{ return !strcmp(p,"PS3_DISC.SFB") || (!strncmp(p,"PS3_GAME/",9) && !strchr(p + 9,'/')); }
/* A single proprietary extension is not a format contract. Corroborated failures
 * across different known formats still need review before recommending a backup. */
static int corroborated(const char **first, const char *path)
{
    const char *magic = expected_magic(path);
    if (!magic) return 0;
    if (!*first) *first = magic;
    return memcmp(*first,magic,4) != 0;
}
static enum lzu_rep probe(void)
{
    uint32_t i; char path[LZU_PATH + 16]; int64_t t0 = now();
    S->phase = LZU_P_PROBE; sink(1);
    S->rep_top_ok = S->rep_top_checked = S->rep_data_ok = S->rep_data_checked = 0; S->eboot_sce = -1;
    for (i = 0; i < nE; ++i) {
        int data, eboot; uint8_t s;
        if (E[i].dir || !expected_magic(E[i].path)) continue;
        data = data_area(E[i].path); eboot = !strcmp(E[i].path,BOOT_PATH);
        if (!data && !top_level(E[i].path)) continue;
        if (data && !eboot && S->rep_data_checked >= 32) continue; /* a sample is enough */
        if (stopped()) return LZU_R_UNKNOWN;
        if (snprintf(path,sizeof(path),"/dev_bdvd/%s",E[i].path) >= (int)sizeof(path)) continue;
        s = structure_of(path,E[i].path,E[i].size);
        if (s == LZU_S_UNREADABLE) continue; /* I/O failures belong to adaptive recovery */
        if (data) { ++S->rep_data_checked; if (s == LZU_S_MATCH) ++S->rep_data_ok; }
        else { ++S->rep_top_checked; if (s == LZU_S_MATCH) ++S->rep_top_ok; }
        if (eboot) S->eboot_sce = s == LZU_S_MATCH;
        if (snprintf(S->current,sizeof(S->current),"%s",E[i].path) < 0) S->current[0] = 0;
        sink(0);
    }
    S->phase_us[LZU_P_PROBE] += (uint64_t)(now() - t0);
    if (S->eboot_sce < 0 || !S->rep_top_ok) return LZU_R_UNKNOWN;
    if (!S->eboot_sce && !S->rep_data_ok && S->rep_data_checked >= 2)
        return LZU_R_UNDECRYPTED;
    if (!S->eboot_sce || S->rep_top_ok != S->rep_top_checked) return LZU_R_MIXED;
    return S->rep_data_ok == S->rep_data_checked ? LZU_R_DECRYPTED : LZU_R_MIXED;
}
static const char *rep_name(enum lzu_rep r)
{
    static const char *const n[] = {"UNKNOWN","EXPECTED_HEADERS","SYSTEMATIC_HEADER_MISMATCH","MIXED_HEADERS"};
    return (unsigned)r <= LZU_R_MIXED ? n[r] : "?";
}

/* ---------- owner backup (optional source) ----------
 * An ISO the owner made earlier (PS3ISO/NAME.iso or NAME.iso.0, .1, ...) for the same title and
 * revision. Checked against this disc wherever an independent check exists; never modified. */
static uint8_t bk_a[1u << 18] __attribute__((aligned(128)));
static uint8_t bk_b[1u << 18] __attribute__((aligned(128)));

const char *lzu_backup_name(enum lzu_backup b)
{
    static const char *const n[] = {"NONE_FOUND","READY","INCOMPLETE","MISMATCH","UNREADABLE","CANCELLED"};
    return (unsigned)b <= LZU_B_CANCELLED ? n[b] : "?";
}
static int ends_with(const char *s, const char *suf)
{ size_t a = strlen(s), b = strlen(suf); return a >= b && !strcasecmp(s + a - b,suf); }
static int cmp_file(const void *a, const void *b)
{ return strcmp((*(struct lzi_file *const *)a)->path,(*(struct lzi_file *const *)b)->path); }
static struct lzi_file *iso_find(const char *path)
{
    struct lzi_file key, *k = &key, **hit;
    if (!IX || snprintf(key.path,sizeof(key.path),"%s",path) >= (int)sizeof(key.path)) return NULL;
    hit = bsearch(&k,IX,nIF,sizeof(*IX),cmp_file);
    return hit ? *hit : NULL;
}
static int find_backup(void)
{
    static const char *const roots[] = {"/dev_hdd0","/dev_usb000","/dev_usb001","/dev_usb002","/dev_usb003",
                                        "/dev_usb004","/dev_usb005","/dev_usb006","/dev_usb007"};
    uint64_t best = 0; unsigned r; int found = 0;
    for (r = 0; r < sizeof(roots)/sizeof(*roots); ++r) {
        char dir[32], path[256]; int fd; sysFSDirent ent; u64 n = 0;
        snprintf(dir,sizeof(dir),"%s/PS3ISO",roots[r]);
        if (sysLv2FsOpenDir(dir,&fd)) continue;
        while (!sysLv2FsReadDir(fd,&ent,&n) && n) {
            struct lzi_image m; int z; lz_sfo info; uint8_t sha[32]; lz_sha256 h; uint64_t score;
            if (stopped()) break;
            if (ent.d_type == DT_DIR || !(ends_with(ent.d_name,".iso") || ends_with(ent.d_name,".iso.0"))) continue;
            if (snprintf(path,sizeof(path),"%s/%s",dir,ent.d_name) >= (int)sizeof(path) || lzi_open(&m,path)) continue;
            z = lzi_param_sfo(&m,sfo_buf,sizeof(sfo_buf));
            lzi_close(&m);
            if (z <= 0) continue;
            memset(&info,0,sizeof(info));
            lz_parse_sfo(sfo_buf,(size_t)z,&info);
            if (!info.valid || strcmp(info.title_id,title) || strcmp(info.version,revision)) continue;
            lz_sha256_init(&h); lz_sha256_update(&h,sfo_buf,(size_t)z); lz_sha256_final(&h,sha);
            score = (memcmp(sha,sfo_sha,32) ? 0 : UINT64_C(1) << 62) +
                    (m.regions && m.volume == m.avail ? UINT64_C(1) << 61 : 0) + (m.avail >> 1) + 1;
            if (score > best) { best = score; IMG = m; found = 1; S->b_sfo_identical = !memcmp(sha,sfo_sha,32); }
        }
        sysLv2FsCloseDir(fd);
    }
    IMG.fd = -1; IMG.fd_part = -1;
    return found;
}
/* Streams a file's extents from the image, optionally comparing with the disc file. */
static int iso_stream(struct lzi_file *f, int disc_fd, int *equal, lz_sha256 *h, lz_md5 *m)
{
    unsigned x; *equal = disc_fd >= 0;
    for (x = 0; x < f->extents; ++x) {
        uint64_t at = (uint64_t)f->lba[x] * LZI_SECTOR, left = f->len[x];
        while (left) {
            size_t k = left < sizeof(bk_a) ? (size_t)left : sizeof(bk_a);
            if (stopped()) return 1;
            if (lzi_read(&IMG,at,bk_a,k)) return -1;
            if (h) lz_sha256_update(h,bk_a,k);
            if (m) lz_md5_update(m,bk_a,k);
            if (disc_fd >= 0 && *equal) {
                size_t got = 0; u64 r = 0;
                while (got < k && !sysLv2FsRead(disc_fd,bk_b + got,k - got,&r) && r) got += (size_t)r;
                if (got != k || memcmp(bk_a,bk_b,k)) *equal = 0;
            }
            at += k; left -= k;
        }
    }
    return 0;
}
static void load_reference(void)
{
    /* Optional integrity reference supplied by the owner: md5sum-style "hash  path" lines. */
    char path[160], rev[16], *buf, *p, *end; size_t k = 0, i; sysFSStat st; int fd; u64 x = 0, got = 0;
    for (i = 0; revision[i] && k < sizeof(rev) - 1; ++i) if (revision[i] != '.') rev[k++] = revision[i];
    rev[k] = 0;
    snprintf(path,sizeof(path),"%s/" LZU_ROOT_DIR "/REFERENCE/%s-%s.md5",dest,title,rev);
    ref_tested = 0;
    if (sysLv2FsStat(path,&st)) return;
    ref_tested = 1;
    if (!regular(&st) || !st.st_size || st.st_size > (UINT64_C(4) << 20) ||
        !(buf = malloc((size_t)st.st_size + 1))) { ++S->b_read_errors; return; }
    if (sysLv2FsOpen(path,SYS_O_RDONLY,&fd,0,NULL,0)) { free(buf); ++S->b_read_errors; return; }
    while (got < st.st_size && !sysLv2FsRead(fd,buf + got,st.st_size - got,&x) && x) got += x;
    sysLv2FsClose(fd);
    if (got != st.st_size || memchr(buf,0,(size_t)got)) { free(buf); ++S->b_read_errors; return; }
    buf[got] = 0;
    for (p = buf; *p; p = end) {
        char hexmd5[33]; struct lzi_file *f; const char *name; char *nl = strchr(p,'\n');
        end = nl ? nl + 1 : p + strlen(p);
        if (nl) *nl = 0;
        if (nl && nl > p && nl[-1] == '\r') nl[-1] = 0;
        if (strlen(p) < 34 || p[32] != ' ') { if (*p) ++S->b_ref_diff; continue; }
        name = p + 33; while (*name == ' ' || *name == '*') ++name;
        if (!strncmp(name,"./",2)) name += 2; else if (*name == '/') ++name;
        f = iso_find(name);
        if (!f || f->dir || BR[f - IF].state != 1 || BR[f - IF].referenced) { ++S->b_ref_diff; continue; }
        BR[f - IF].referenced = 1;
        hex(BR[f - IF].md5,16,hexmd5);
        if (strncasecmp(hexmd5,p,32)) ++S->b_ref_diff; else ++S->b_ref_match;
    }
    free(buf);
}
static void backup_free(void)
{
    lzi_close(&IMG);
    free(IF); free(IX); free(BR); IF = NULL; IX = NULL; BR = NULL; nIF = 0;
}
static enum lzu_backup backup_check_at(const char *image)
{
    uint32_t i; int64_t t0 = now(); int complete, mounted_pup = 0, boot_ok = 0;
    const char *pup = "PS3_UPDATE/PS3UPDAT.PUP";
    struct lzi_file *update; const char *first_bad = NULL; int systematic = 0;
    S->phase = LZU_P_BACKUP; sink(1);
    backup_free();
    if (image) {
        /* a specific image (the decrypted one): same checks as an owner backup */
        lz_sha256 h; uint8_t sha[32]; int z;
        if (lzi_open(&IMG,image)) return S->backup = LZU_B_UNREADABLE;
        z = lzi_param_sfo(&IMG,sfo_buf,sizeof(sfo_buf));
        if (z > 0) { lz_sha256_init(&h); lz_sha256_update(&h,sfo_buf,(size_t)z); lz_sha256_final(&h,sha);
                     S->b_sfo_identical = !memcmp(sha,sfo_sha,32); }
    } else if (!find_backup()) return S->backup = LZU_B_NONE;
    if (snprintf(S->backup_path,sizeof(S->backup_path),"%s",IMG.path) < 0) S->backup_path[0] = 0;
    S->b_parts = IMG.parts; S->b_avail = IMG.avail; S->b_volume = IMG.volume;
    S->b_parts_expected = IMG.split && IMG.part_size[0] ? (unsigned)((IMG.volume + IMG.part_size[0] - 1) / IMG.part_size[0]) : 1;
    IF = calloc(ISO_MAX,sizeof(*IF)); IX = calloc(ISO_MAX,sizeof(*IX)); BR = calloc(ISO_MAX,sizeof(*BR));
    if (!IF || !IX || !BR || lzi_tree(&IMG,IF,ISO_MAX,&nIF)) return S->backup = LZU_B_UNREADABLE;
    for (i = 0; i < nIF; ++i) IX[i] = &IF[i];
    qsort(IX,nIF,sizeof(*IX),cmp_file);
    for (i = 1; i < nIF; ++i)
        if (!strcmp(IX[i-1]->path,IX[i]->path)) ++S->b_layout_diff;
    /* layout: the disc tree and the backup tree must be the same set with the same sizes */
    for (i = 0; i < nE; ++i) {
        struct lzi_file *f = iso_find(E[i].path);
        if (!strcmp(E[i].path,pup)) mounted_pup = 1;
        if (!f || f->dir != E[i].dir || (!f->dir && f->size != E[i].size)) ++S->b_layout_diff;
    }
    /* F1 and G1: mounted PS3_UPDATE is empty. Only allow this exact extra file;
     * it still counts for extent coverage, full hashing and owner references. */
    update = iso_find(pup);
    if (!mounted_pup && nIF == nE + 1 && !S->b_layout_diff && update && !update->dir && update->size)
        S->b_iso_only_update = 1;
    else if (nIF != nE) S->b_layout_diff += nIF > nE ? nIF - nE : nE - nIF;
    for (i = 0; i < nIF; ++i) if (!IF[i].dir) {
        ++S->b_files;
        if (lzi_file_present(&IMG,&IF[i])) ++S->b_present; else S->b_missing_bytes += IF[i].size;
    }
    complete = IMG.avail == IMG.volume && S->b_present == S->b_files && IMG.parts == S->b_parts_expected;
    for (i = 1; i < IMG.parts; ++i)
        if (IMG.part_size[i-1] != IMG.part_size[0] || IMG.part_size[i] > IMG.part_size[0]) complete = 0;
    /* plaintext regions: byte-for-byte equal to what this disc returns */
    for (i = 0; i < nE; ++i) {
        struct lzi_file *f; char path[LZU_PATH + 16]; int fd, eq, rc; unsigned x, plain = 1;
        if (E[i].dir || !(f = iso_find(E[i].path)) || f->dir || f->size != E[i].size || !lzi_file_present(&IMG,f)) continue;
        for (x = 0; x < f->extents; ++x) plain &= (unsigned)lzi_plain(&IMG,f->lba[x],
            (uint32_t)(((uint64_t)f->len[x] + LZI_SECTOR - 1) / LZI_SECTOR));
        if (top_level(E[i].path)) plain = 1; /* never let the candidate exempt its own metadata */
        if (!plain || !f->extents) continue;
        if (snprintf(S->current,sizeof(S->current),"%s",E[i].path) < 0) S->current[0] = 0;
        sink(0);
        if (snprintf(path,sizeof(path),"/dev_bdvd/%s",E[i].path) >= (int)sizeof(path) ||
            sysLv2FsOpen(path,SYS_O_RDONLY,&fd,0,NULL,0)) { ++S->b_plain_diff; continue; }
        rc = iso_stream(f,fd,&eq,NULL,NULL);
        sysLv2FsClose(fd);
        if (rc > 0) return S->backup = LZU_B_CANCELLED;
        if (rc < 0) ++S->b_read_errors; else if (eq) ++S->b_plain_equal; else ++S->b_plain_diff;
    }
    /* headers of the backup's own files */
    for (i = 0; i < nIF; ++i) {
        const char *mg = IF[i].dir ? NULL : expected_magic(IF[i].path);
        if (!mg || !lzi_file_present(&IMG,&IF[i]) || IF[i].size < 4) continue;
        if (lzi_read(&IMG,(uint64_t)IF[i].lba[0] * LZI_SECTOR,bk_a,4)) { ++S->b_read_errors; continue; }
        if (memcmp(bk_a,mg,4)) {
            ++S->b_hdr_warn;
            systematic |= corroborated(&first_bad,IF[i].path);
        } else ++S->b_hdr_ok;
        if (!strcmp(IF[i].path,BOOT_PATH)) boot_ok = !memcmp(bk_a,mg,4);
    }
    if (complete && !S->b_layout_diff && !S->b_plain_diff) {
        /* every byte of the backup is read once: readability, SHA-256 and MD5 per file */
        for (i = 0; i < nIF; ++i) {
            lz_sha256 h; lz_md5 m; int eq, rc;
            if (IF[i].dir) continue;
            if (snprintf(S->current,sizeof(S->current),"%s",IF[i].path) < 0) S->current[0] = 0;
        sink(0);
            lz_sha256_init(&h); lz_md5_init(&m);
            rc = iso_stream(&IF[i],-1,&eq,&h,&m);
            if (rc > 0) return S->backup = LZU_B_CANCELLED;
            if (rc < 0) { BR[i].state = 2; ++S->b_read_errors; continue; }
            lz_sha256_final(&h,BR[i].sha); lz_md5_final(&m,BR[i].md5); BR[i].state = 1; ++S->b_hashed;
        }
        load_reference();
    }
    lzi_close(&IMG);
    S->phase_us[LZU_P_BACKUP] += (uint64_t)(now() - t0);
    if (!complete) return S->backup = LZU_B_INCOMPLETE;
    if (!IMG.regions || !S->b_plain_equal || !boot_ok || systematic || S->b_layout_diff || S->b_plain_diff ||
        S->b_ref_diff || !S->b_sfo_identical)
        return S->backup = LZU_B_MISMATCH;
    if (S->b_read_errors || S->b_hashed != S->b_files) return S->backup = LZU_B_UNREADABLE;
    return S->backup = LZU_B_READY;
}
static enum lzu_backup backup_check(void) { return backup_check_at(NULL); }

/* Wait for positive evidence. A mount may still be settling when PARAM.SFO first appears. */
static void tree_digest(uint8_t out[32])
{
    uint32_t i; lz_sha256 h;
    lz_sha256_init(&h);
    for (i = 0; i < nE; ++i) {
        lz_sha256_update(&h,E[i].path,strlen(E[i].path)+1);
        lz_sha256_update(&h,&E[i].dir,1);
        lz_sha256_update(&h,&E[i].size,sizeof(E[i].size));
    }
    lz_sha256_final(&h,out);
}
static enum lzu_outcome wait_reinsert(void)
{
    int out = 0, retries = 0; uint8_t original[32], current[32];
#ifdef LZ_LAZARUS_HOST
    const char *lim = getenv("LZ_SIM_WAIT_LIMIT"); long polls = lim ? atol(lim) : -1;
#endif
    tree_digest(original);
    S->phase = LZU_P_WAIT; sink(1);
    for (;;) {
        lz_sfo info; uint8_t sha[32];
        if (stopped()) return LZU_O_CANCELLED;
#ifdef LZ_LAZARUS_HOST
        if (polls >= 0 && polls-- == 0) return LZU_O_CANCELLED; /* simulator only: end the wait */
#endif
        sysUsleep(500000);
        sink(1);
        if (read_sfo(sha,&info) || !info.valid) { out = 1; continue; }
        if (memcmp(sha,sfo_sha,32)) return blocked("A different disc was inserted; nothing was started.");
        if (out) { ++S->reinserts; out = 0; retries = 3; }
        if (!retries) continue;
        --retries;
        if (walk()) { S->phase = LZU_P_WAIT; continue; }
        tree_digest(current);
        if (memcmp(original,current,32)) {
            if (retries) continue;
            return blocked("Disc file tree changed; nothing was started.");
        }
        totals_reset();
        S->rep = probe();
        if (stopped()) return LZU_O_CANCELLED;
        if (S->eboot_sce == 1 && S->rep_top_ok && S->rep_data_ok >= 2) {
            if (read_sfo(sha,&info) || memcmp(sha,sfo_sha,32)) return blocked("Disc changed during recheck.");
            return LZU_O_NONE;
        }
        S->phase = LZU_P_WAIT; sink(1);
    }
}

/* ---------- D-036: the owner's disc key, raw read, decrypted ISO ----------
 * Only when the console returns this disc's game data undecrypted. The key comes only from
 * files the owner placed in LAZARUS/KEYS on their own storage; it is accepted only if it turns
 * the disc's own detection sector into the documented header, and is never written anywhere
 * (reports name the key file). Raw reads use syscalls 600/601/602/609 only. The image is
 * journaled per 1 MiB block (SHA-256), read back, checked like an owner backup, compared with
 * an earlier owner backup when one exists, and only then moved into <dest>/PS3ISO. */
#define DEC_BLOCK 512u                       /* sectors per hashed block: 1 MiB */
#define DEC_PART_PS3 UINT64_C(0xFFE00000)    /* multiMAN/webMAN split size: 4 GiB - 2 MiB */
#ifdef LZ_LAZARUS_HOST
static uint64_t dec_part_size(void)
{   /* simulator only: small parts so tests cover the split layout (multiple of 1 MiB) */
    const char *e = getenv("LZ_SIM_DEC_PART"); uint64_t v = e ? strtoull(e,NULL,10) : 0;
    return v && !(v % (DEC_BLOCK * 2048u)) ? v : DEC_PART_PS3;
}
#define DEC_PART dec_part_size()
#else
#define DEC_PART DEC_PART_PS3
#endif
#define DEC_SYNC 64u                         /* blocks per checkpoint */
#define DEC_HDR 4096u
static const char *const storage_roots[] = {"/dev_hdd0","/dev_usb000","/dev_usb001","/dev_usb002","/dev_usb003",
                                            "/dev_usb004","/dev_usb005","/dev_usb006","/dev_usb007"};
#define NROOTS (sizeof(storage_roots)/sizeof(*storage_roots))
static struct lzi_image RAW = {.fd = -1, .fd_part = -1};
static struct lzi_file *RF, **RX;
static uint32_t nRF;
static lz_aes128_dec KD;
static uint8_t rawbuf[LZB_MAX * LZB_SECTOR] __attribute__((aligned(128)));
static uint8_t blk[DEC_BLOCK * LZB_SECTOR] __attribute__((aligned(128)));
static char iso_dir[128], iso_name[72];
struct dec_hdr {
    char magic[8];
    uint8_t sfo[32], detect[32];             /* PARAM.SFO and decrypted detection-sector digests */
    uint64_t volume_sectors, part_bytes, done_blocks;
    uint32_t block_sectors, regions, region[2 * LZI_MAX_REGIONS];
};
static struct dec_hdr DH;
static uint8_t *DHASH;

const char *lzu_key_name(enum lzu_key k)
{
    static const char *const n[] = {"NOT_TRIED","NO_KEY_FOLDER","NO_KEYS_IN_FOLDER","NO_MATCHING_KEY","AMBIGUOUS",
                                    "UNCONFIRMED","RAW_READ_UNAVAILABLE","RAW_VOLUME_UNREADABLE","MATCHED"};
    return (unsigned)k <= LZU_K_MATCHED ? n[k] : "?";
}
const char *lzu_dec_name(enum lzu_dec d)
{
    static const char *const n[] = {"NONE","PLACED","STAGED","READ_ERROR","READBACK_MISMATCH","VERIFY_FAILED",
                                    "EARLIER_BACKUP_DIFFERS","CANCELLED","NO_SPACE","WRITE_ERROR","TARGET_EXISTS",
                                    "EARLIER_BACKUP_COMPARE_INCOMPLETE","PLACEMENT_INTERRUPTED"};
    return (unsigned)d <= LZU_D_PLACE_INTERRUPTED ? n[d] : "?";
}
static int lzw_active;   /* Create ISO from RAW: sectors come from the preserved parts, never from the drive */
static int lzw_src_read(uint64_t lba, uint32_t n, uint8_t *buf);
static int lzw_block_bad(uint64_t b, size_t bytes);
static int raw_sectors(uint64_t lba, uint32_t n, uint8_t *buf)
{
    unsigned a; int rc = -1;
    if (lzw_active) return lzw_src_read(lba,n,buf);
    for (a = 0; a < 4; ++a) {
        if (a) { ++S->dec_retries; sysUsleep(20000u << a); }
        if (!(rc = lzb_read(lba,n,buf))) return 0;
        if (stopped()) break;
    }
    ++S->dec_read_errors;
    return rc ? rc : -1;
}
static int raw_src(void *ctx, uint64_t off, void *buf, size_t n)
{
    uint8_t *p = buf; (void)ctx;
    while (n) {
        uint64_t lba = off / LZB_SECTOR; size_t in = (size_t)(off % LZB_SECTOR), take;
        uint64_t want = (in + n + LZB_SECTOR - 1) / LZB_SECTOR;
        uint32_t k = want > LZB_MAX ? LZB_MAX : (uint32_t)want;
        if (raw_sectors(lba,k,rawbuf)) return -1;
        take = (size_t)k * LZB_SECTOR - in; if (take > n) take = n;
        memcpy(p,rawbuf + in,take); p += take; off += take; n -= take;
    }
    return 0;
}
static struct lzi_file *raw_find(const char *path)
{
    struct lzi_file key, *k = &key, **hit;
    if (!RX || snprintf(key.path,sizeof(key.path),"%s",path) >= (int)sizeof(key.path)) return NULL;
    hit = bsearch(&k,RX,nRF,sizeof(*RX),cmp_file);
    return hit ? *hit : NULL;
}
static void raw_free(void)
{
    lzi_close(&RAW); free(RF); free(RX); RF = NULL; RX = NULL; nRF = 0;
    free(DHASH); DHASH = NULL;
    lz_aes_wipe(&KD,sizeof(KD));
    lzb_close();
}

struct keyscan {
    const uint8_t *det, *logi; uint64_t det_lba; const char *magic; int logi_ok, found;
    uint8_t key[16];
};
static int hexv(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static int head_ok(const lz_aes128_dec *c, const uint8_t *ct, uint64_t lba, const char *magic, size_t m)
{
    uint8_t iv[16], out[16]; unsigned j;
    lz_ps3_sector_iv(lba,iv);
    lz_aes128_decrypt_block(c,ct,out);
    for (j = 0; j < 16; ++j) out[j] ^= iv[j];
    j = !memcmp(out,magic,m);
    lz_aes_wipe(out,sizeof(out));
    return (int)j;
}
static void try_key(struct keyscan *ks, const uint8_t key[16], const char *file, const char *label, size_t ll)
{
    lz_aes128_dec c; int raw, lg = 0;
    ++S->keys_tested;
    lz_aes128_dec_init(&c,key);
    raw = head_ok(&c,ks->det,ks->det_lba,ks->magic,8);
    if (ks->logi_ok) lg = head_ok(&c,ks->logi,ks->det_lba,ks->magic,8);
    lz_aes_wipe(&c,sizeof(c));
    if (lg) S->key_logical_match = 1;
    if (!raw) return;
    S->key_raw_match = 1;
    if (ks->found && !memcmp(ks->key,key,16)) return;     /* the same key listed twice */
    if (ks->found++) return;                              /* a second, different key also fits */
    memcpy(ks->key,key,16);
    snprintf(S->key_file,sizeof(S->key_file),"%s",file);
    if (ll >= sizeof(S->key_label)) ll = sizeof(S->key_label) - 1;
    memcpy(S->key_label,label,ll); S->key_label[ll] = 0;
    clean_text(S->key_file); clean_text(S->key_label);   /* owner-supplied text: no control bytes */
}
static void scan_keys(struct keyscan *ks)
{
    unsigned r; int folders = 0;
    for (r = 0; r < NROOTS && !stopped(); ++r) {
        char dir[40], path[200]; int fd; sysFSDirent ent; u64 n = 0;
        snprintf(dir,sizeof(dir),"%s/" LZU_ROOT_DIR "/KEYS",storage_roots[r]);
        if (sysLv2FsOpenDir(dir,&fd)) continue;
        ++folders;
        while (!sysLv2FsReadDir(fd,&ent,&n) && n && !stopped()) {
            sysFSStat st; int h; char *buf, *p, *base; u64 x = 0, got = 0; size_t bl;
            if (ent.d_type == DT_DIR || ent.d_name[0] == '.') continue;
            if (snprintf(path,sizeof(path),"%s/%s",dir,ent.d_name) >= (int)sizeof(path)) continue;
            if (sysLv2FsStat(path,&st) || !regular(&st) || st.st_size < 16 || st.st_size > (UINT64_C(8) << 20)) continue;
            if (!(buf = malloc((size_t)st.st_size + 1))) continue;
            if (sysLv2FsOpen(path,SYS_O_RDONLY,&h,0,NULL,0)) { free(buf); continue; }
            while (got < st.st_size && !sysLv2FsRead(h,buf + got,st.st_size - got,&x) && x) got += x;
            sysLv2FsClose(h);
            if (got != st.st_size) { free(buf); continue; }
            ++S->key_files;
            buf[got] = 0;
            base = ent.d_name; bl = strlen(base);
            { char *dot = strrchr(base,'.'); if (dot && dot != base) bl = (size_t)(dot - base); }
            if (got == 16 && (ends_with(ent.d_name,".dkey") || ends_with(ent.d_name,".key")))
                try_key(ks,(const uint8_t *)buf,path,base,bl);
            else for (p = buf; p < buf + got; ) {
                uint8_t k[16]; unsigned i; char *eol = memchr(p,'\n',(size_t)(buf + got - p)), *lab, *end;
                if (!eol) eol = buf + got;
                while (p < eol && (*p == ' ' || *p == '\t')) ++p;
                for (i = 0; i < 32 && p + i < eol && hexv(p[i]) >= 0; ++i) {}
                if (i == 32 && (p + 32 == eol || p[32] == ' ' || p[32] == '\t' || p[32] == '\r')) {
                    for (i = 0; i < 16; ++i) k[i] = (uint8_t)(hexv(p[2*i]) << 4 | hexv(p[2*i+1]));
                    lab = p + 32; end = eol;
                    while (lab < end && (*lab == ' ' || *lab == '\t')) ++lab;
                    while (end > lab && (end[-1] == '\r' || end[-1] == ' ')) --end;
                    if (end > lab) try_key(ks,k,path,lab,(size_t)(end - lab)); else try_key(ks,k,path,base,bl);
                    lz_aes_wipe(k,sizeof(k));
                }
                p = eol + 1;
            }
            lz_aes_wipe(buf,(size_t)got);
            free(buf);
        }
        sysLv2FsCloseDir(fd);
    }
    S->key = !folders ? LZU_K_NO_FOLDER : !S->keys_tested ? LZU_K_NO_KEYS : !ks->found ? LZU_K_NO_MATCH :
             ks->found > 1 ? LZU_K_AMBIGUOUS : LZU_K_MATCHED;
}
/* A second encrypted file with a known header must agree, so one coincidental match is never enough. */
static int confirm_key(const struct lzi_file *det)
{
    uint32_t i; int tried = 0;
    for (i = 0; i < nRF && tried < 3; ++i) {
        const struct lzi_file *f = &RF[i]; const char *mg = f->dir ? NULL : expected_magic(f->path);
        if (!mg || f == det || f->size < 16 || !f->extents || lzi_plain(&RAW,f->lba[0],1)) continue;
        if (raw_sectors(f->lba[0],1,rawbuf)) return 0;
        if (!head_ok(&KD,rawbuf,f->lba[0],mg,4)) return 0;
        ++tried;
    }
    return 1;
}
static void sector_digest(const uint8_t *s, uint8_t out[32])
{ lz_sha256 h; lz_sha256_init(&h); lz_sha256_update(&h,s,LZB_SECTOR); lz_sha256_final(&h,out); }
static void decrypt_sectors(uint64_t lba, uint32_t n, uint8_t *buf)
{
    uint32_t s; uint8_t iv[16];
    for (s = 0; s < n; ++s)
        if (!lzi_plain(&RAW,(uint32_t)(lba + s),1)) {
            lz_ps3_sector_iv(lba + s,iv);
            lz_aes128_cbc_decrypt(&KD,iv,buf + (size_t)s * LZB_SECTOR,LZB_SECTOR);
        }
}
static void part_path_of(const char *dir, unsigned i, char *out, size_t cap)
{ snprintf(out,cap,"%.80s/%.71s.%u",dir,iso_name,i); }
static int jr_write(int fd, uint64_t at, const void *p, size_t n)
{ size_t w = 0; int rc = raw_write(fd,at,p,n,&w); return rc ? rc : w != n ? -2 : 0; }
static int checkpoint(int jfd, int pfd, uint64_t from, uint64_t to)
{
    int rc = 0;
    if (pfd >= 0 && (rc = sysLv2FsFsync(pfd))) return rc;
    if (to > from && (rc = jr_write(jfd,DEC_HDR + from * 32,DHASH + from * 32,(size_t)(to - from) * 32))) return rc;
    if ((rc = sysLv2FsFsync(jfd))) return rc;
    DH.done_blocks = to;
    if ((rc = jr_write(jfd,0,&DH,sizeof(DH)))) return rc;
    return sysLv2FsFsync(jfd);
}
static enum lzu_outcome dec_stop(enum lzu_dec d, enum lzu_outcome o, const char *why)
{
    S->dec = d;
    if (why) note("%s",why);
    return o;
}
static void iso_paths(void)
{
    char rev[16]; size_t i, k = 0; char legacy[72], name[64], probe[200]; sysFSStat st;
    for (i = 0; revision[i] && k < sizeof(rev) - 1; ++i) if (revision[i] != '.') rev[k++] = revision[i];
    rev[k] = 0;
    snprintf(iso_dir,sizeof(iso_dir),"%s/" LZU_ROOT_DIR "/%s-%s-ISO",dest,title,rev);
    /* A title already decrypting/placed under the old "<TITLE_ID>-LAZARUS.iso[.N]" name keeps that
     * name for life (checked by whether part 0 already exists, staged or placed), so an earlier or
     * in-progress recovery is never orphaned by a naming-format change. Only a title with nothing
     * under that name yet gets the new, friendlier "<game title> [<TITLE_ID>].iso" name. */
    snprintf(legacy,sizeof(legacy),"%.15s-LAZARUS.iso",title);
    snprintf(probe,sizeof(probe),"%.64s/%.32s.0",iso_dir,legacy);
    if (sysLv2FsStat(probe,&st)) {
        snprintf(probe,sizeof(probe),"%.15s/PS3ISO/%.32s",dest,legacy);
        if (sysLv2FsStat(probe,&st)) snprintf(probe,sizeof(probe),"%.15s/PS3ISO/%.32s.0",dest,legacy);
    }
    if (!sysLv2FsStat(probe,&st)) { snprintf(iso_name,sizeof(iso_name),"%s",legacy); return; }
    display_name(name,sizeof(name));
    snprintf(iso_name,sizeof(iso_name),"%s.iso",name);
}
/* Reads an image back against the write journal's per-block SHA-256.
 * 0 equal, 1 cancelled, -1 missing/short/unreadable, -2 a block differs (*bad = first such block). */
static int readback_image(const char *part0, uint64_t volume, uint64_t *bad)
{
    struct lzi_image W = {.fd = -1, .fd_part = -1};
    uint64_t nblocks = (volume / LZB_SECTOR + DEC_BLOCK - 1) / DEC_BLOCK, b;
    unsigned nparts = (unsigned)((volume + DEC_PART - 1) / DEC_PART);
    *bad = 0;
    if (lzi_open(&W,part0) || W.avail != volume || W.parts != nparts) { lzi_close(&W); return -1; }
    for (b = 0; b < nblocks; ++b) {
        uint64_t at = b * DEC_BLOCK * (uint64_t)LZB_SECTOR;
        size_t bytes = (size_t)(volume - at < sizeof(blk) ? volume - at : sizeof(blk));
        uint8_t d[32]; lz_sha256 h;
        if (stopped()) { lzi_close(&W); return 1; }
        if (lzi_read(&W,at,blk,bytes)) { lzi_close(&W); *bad = b; return -1; }
        lz_sha256_init(&h); lz_sha256_update(&h,blk,bytes); lz_sha256_final(&h,d);
        if (memcmp(d,DHASH + b * 32,32)) { lzi_close(&W); *bad = b; return -2; }
        S->verified = at + bytes; sink(0);
    }
    lzi_close(&W);
    return 0;
}
static enum lzu_outcome decrypt_image(const struct lzi_file *det, const uint8_t det_plain[32])
{
    char jpath[160], p0[200], tgt[200]; sysFSStat st;
    uint64_t vol = RAW.volume / LZB_SECTOR, nblocks = (vol + DEC_BLOCK - 1) / DEC_BLOCK, b, done, free_b = 0, need, bad = 0;
    unsigned nparts = (unsigned)((RAW.volume + DEC_PART - 1) / DEC_PART), pi, cur = ~0u;
    int jfd = -1, pfd = -1, rc; int64_t t0 = now(), tl;
    (void)det;
    iso_paths();
    snprintf(jpath,sizeof(jpath),"%s/DECRYPT.LZU",iso_dir);
    S->dec_total = RAW.volume;
    for (pi = 0; pi < nparts; ++pi) {
        char d[48]; snprintf(d,sizeof(d),"%s/PS3ISO",dest);
        part_path_of(d,pi,tgt,sizeof(tgt));
        if (!sysLv2FsStat(tgt,&st)) {
            snprintf(S->dec_path,sizeof(S->dec_path),"%s",tgt);
            return dec_stop(LZU_D_TARGET_EXISTS,blocked("A file named like the decrypted image already exists in PS3ISO and "
                            "does not verify. Lazarus never overwrites it."),NULL);
        }
    }
    if (!(DHASH = calloc((size_t)nblocks,32))) return blocked("Not enough memory for the image journal.");
    memset(&DH,0,sizeof(DH));
    memcpy(DH.magic,"LZDEC/1\n",8); memcpy(DH.sfo,sfo_sha,32); memcpy(DH.detect,det_plain,32);
    DH.volume_sectors = vol; DH.part_bytes = DEC_PART; DH.block_sectors = DEC_BLOCK; DH.regions = RAW.regions;
    memcpy(DH.region,RAW.region,sizeof(DH.region));
    if (!sysLv2FsStat(jpath,&st)) {
        struct dec_hdr old; u64 x = 0, got = 0; size_t want;
        if (sysLv2FsOpen(jpath,SYS_O_RDWR,&jfd,0,NULL,0)) return blocked("Cannot open the image journal.");
        while (got < sizeof(old) && !sysLv2FsRead(jfd,(char *)&old + got,sizeof(old) - got,&x) && x) got += x;
        if (got != sizeof(old) || old.done_blocks > nblocks) old.magic[0] = 0;
        DH.done_blocks = old.done_blocks;          /* everything but progress must be identical */
        old.done_blocks = 0;
        { uint64_t d = DH.done_blocks; DH.done_blocks = 0;
          if (memcmp(&old,&DH,sizeof(DH))) { sysLv2FsClose(jfd);
              return blocked("An unfinished decrypted image of this title was made from a different disc or key. Nothing changed."); }
          DH.done_blocks = d; }
        want = (size_t)DH.done_blocks * 32;
        if (want && (seek_to(jfd,DEC_HDR) || sysLv2FsRead(jfd,DHASH,want,&x) || x != want)) DH.done_blocks = 0;
        S->resumed = 1;
    } else {
        char root[64]; snprintf(root,sizeof(root),"%s/" LZU_ROOT_DIR,dest);
        if (ensure_dir(root) || ensure_dir(iso_dir) ||
            sysLv2FsOpen(jpath,SYS_O_WRONLY | SYS_O_CREAT | SYS_O_EXCL,&jfd,0600,NULL,0)) return blocked("Cannot create the image folder.");
        if (jr_write(jfd,0,&DH,sizeof(DH)) || sysLv2FsFsync(jfd)) { sysLv2FsClose(jfd); return blocked("Cannot write the image journal."); }
    }
    done = DH.done_blocks;
    /* a part shorter than the journal says (should not happen: data is synced first) re-reads from there */
    while (done) {
        uint64_t end = done * DEC_BLOCK * (uint64_t)LZB_SECTOR, at = (end - 1) / DEC_PART;
        part_path_of(iso_dir,(unsigned)at,p0,sizeof(p0));
        if (!sysLv2FsStat(p0,&st) && st.st_size >= end - at * DEC_PART) break;
        --done;
    }
    S->dec_resume_from = S->dec_done = done * DEC_BLOCK * (uint64_t)LZB_SECTOR;
    if (S->dec_done > RAW.volume) S->dec_done = RAW.volume;
    need = RAW.volume - S->dec_done + RESERVE;
    if (f_space(NULL,&free_b) || free_b < need) {
        S->need = need; S->free = free_b; sysLv2FsClose(jfd);
        return dec_stop(LZU_D_NO_SPACE,blocked("Not enough free space for the decrypted image on this destination. Progress is kept."),NULL);
    }
    /* read, decrypt, write, hash: one pass over the disc */
    S->phase = LZU_P_DECRYPT; S->total = RAW.volume; S->verified = S->dec_done; sink(1);
    tl = now();
    for (b = done; b < nblocks; ++b) {
        uint64_t lba0 = b * DEC_BLOCK, at = lba0 * LZB_SECTOR;
        uint32_t n = (uint32_t)(vol - lba0 < DEC_BLOCK ? vol - lba0 : DEC_BLOCK), c;
        unsigned part = (unsigned)(at / DEC_PART);
        lz_sha256 h; size_t bytes = (size_t)n * LZB_SECTOR;
        for (c = 0; c < n; c += LZB_MAX) {
            uint32_t m = n - c < LZB_MAX ? n - c : LZB_MAX, s;
            if (stopped()) { rc = checkpoint(jfd,pfd,done,b); goto cancelled; }
            if (!raw_sectors(lba0 + c,m,blk + (size_t)c * LZB_SECTOR)) continue;
            for (s = 0; s < m; ++s)
                if (raw_sectors(lba0 + c + s,1,blk + (size_t)(c + s) * LZB_SECTOR)) {
                    S->dec_bad_lba = lba0 + c + s;
                    checkpoint(jfd,pfd,done,b);
                    if (pfd >= 0) sysLv2FsClose(pfd);
                    sysLv2FsClose(jfd);
                    return dec_stop(LZU_D_READ_ERROR,blocked("A disc sector could not be read after retries. Progress is kept: "
                                    "clean the disc and run Create a playable backup again."),NULL);
                }
        }
        if (lzw_active && lzw_block_bad(b,bytes)) {   /* the RAW changed on the destination since it was verified */
            checkpoint(jfd,pfd,done,b);
            if (pfd >= 0) sysLv2FsClose(pfd);
            sysLv2FsClose(jfd);
            return dec_stop(LZU_D_READ_ERROR,blocked("A preserved RAW block no longer matches the hash taken when it was read. "
                            "Nothing was made from it; run Preserve RAW again to check and repair it."),NULL);
        }
        decrypt_sectors(lba0,n,blk);
        if (part != cur) {
            if (pfd >= 0) { if (sysLv2FsFsync(pfd)) goto write_error; sysLv2FsClose(pfd); pfd = -1; }
            part_path_of(iso_dir,part,p0,sizeof(p0));
            if (sysLv2FsOpen(p0,SYS_O_WRONLY | SYS_O_CREAT,&pfd,0600,NULL,0)) goto write_error;
            cur = part;
        }
        if (jr_write(pfd,at - (uint64_t)part * DEC_PART,blk,bytes)) goto write_error;
        lz_sha256_init(&h); lz_sha256_update(&h,blk,bytes); lz_sha256_final(&h,DHASH + b * 32);
        S->dec_done = at + bytes; S->verified = S->dec_done;
        S->dec_session += bytes; S->reads_ok += (bytes + 65535) / 65536;
        S->dec_us = (uint64_t)(now() - tl);
        sink(0);
        if ((b + 1) % DEC_SYNC == 0 || b + 1 == nblocks) {
            if (checkpoint(jfd,pfd,done,b + 1)) goto write_error;
            done = b + 1;
        }
    }
    if (pfd >= 0) { sysLv2FsClose(pfd); pfd = -1; }
    S->phase_us[LZU_P_DECRYPT] += (uint64_t)(now() - t0);
    /* read the written image back against the block hashes */
    t0 = now();
    S->phase = LZU_P_VERIFY; S->verified = 0; sink(1);
    part_path_of(iso_dir,0,p0,sizeof(p0));
    rc = readback_image(p0,RAW.volume,&bad);
    if (rc == 1) { sysLv2FsClose(jfd); return dec_stop(LZU_D_CANCELLED,LZU_O_CANCELLED,
                   "Cancelled during readback. The image is kept; Create a playable backup checks it again."); }
    if (rc) {
        S->dec_readback = rc == -2 ? 2 : 3;
        checkpoint(jfd,-1,bad,bad);        /* re-acquire from the first bad or unreadable block next time */
        sysLv2FsClose(jfd);
        return dec_stop(LZU_D_READBACK_MISMATCH,LZU_O_PARTIAL,
                        "Readback of the written image does not match what was written. That part is read again on the next Create a playable backup.");
    }
    S->dec_readback = 1;
    sysLv2FsClose(jfd);
    S->phase_us[LZU_P_VERIFY] += (uint64_t)(now() - t0);
    return LZU_O_NONE;
cancelled:
    if (pfd >= 0) sysLv2FsClose(pfd);
    sysLv2FsClose(jfd);
    (void)rc;
    return dec_stop(LZU_D_CANCELLED,LZU_O_CANCELLED,"Cancelled. Progress is kept; Create a playable backup resumes.");
write_error:
    if (pfd >= 0) sysLv2FsClose(pfd);
    sysLv2FsClose(jfd);
    return dec_stop(LZU_D_WRITE_ERROR,blocked("Writing the image to the destination failed. Progress up to the last checkpoint is kept."),NULL);
}
/* The decrypted image must equal the owner's earlier backup wherever that backup has bytes.
 * Required whenever a consistent earlier backup exists. Outcome in S->cmp_state:
 *   1 EQUAL     every overlapping byte was read on both sides and matched;
 *   2 DIFFERENT at least one sector differed (stays DIFFERENT even if a later read fails);
 *   3 INCOMPLETE an image could not be opened or a read failed before any difference.
 * Returns 1 when the comparison is required, 0 when there is nothing to compare, -1 on cancel. */
static int compare_earlier(void)
{
    struct lzi_image a = {.fd = -1, .fd_part = -1}, b = {.fd = -1, .fd_part = -1};
    char p0[200]; uint64_t at = 0, end; int failed = 0;
#ifdef LZ_LAZARUS_HOST
    const char *fe = getenv("LZ_SIM_CMP_FAIL_AT"); uint64_t fail_at = fe ? strtoull(fe,NULL,10) : UINT64_MAX;
#endif
    S->cmp_state = 0; S->cmp_bytes = 0; S->cmp_diff_sectors = 0; S->cmp_first_diff = 0;
    if (S->ob_state == LZU_B_NONE || !S->ob_path[0] || !S->ob_consistent) return 0;
    part_path_of(iso_dir,0,p0,sizeof(p0));
    if (lzi_open(&a,S->ob_path) || lzi_open(&b,p0) || !a.avail || !b.avail) {
        lzi_close(&a); lzi_close(&b); S->cmp_state = 3; return 1;
    }
    end = a.avail < b.avail ? a.avail : b.avail;
    S->phase = LZU_P_VERIFY; S->current[0] = 0; S->total = end; S->verified = 0; sink(1);
    while (at < end) {
        size_t k = end - at < sizeof(bk_a) ? (size_t)(end - at) : sizeof(bk_a), s;
        if (stopped()) { lzi_close(&a); lzi_close(&b); S->cmp_state = 0; return -1; }
#ifdef LZ_LAZARUS_HOST
        if (at + k > fail_at) { failed = 1; break; }   /* simulator only: unreadable earlier backup */
#endif
        if (lzi_read(&a,at,bk_a,k) || lzi_read(&b,at,bk_b,k)) { failed = 1; break; }
        for (s = 0; s < k; s += LZB_SECTOR) {
            size_t z = k - s < LZB_SECTOR ? k - s : LZB_SECTOR;
            if (memcmp(bk_a + s,bk_b + s,z) && !S->cmp_diff_sectors++) S->cmp_first_diff = (at + s) / LZB_SECTOR;
        }
        at += k; S->cmp_bytes = at; S->verified = at; sink(0);
    }
    lzi_close(&a); lzi_close(&b);
    S->cmp_state = S->cmp_diff_sectors ? 2 : failed || at != end ? 3 : 1;
    return 1;
}
/* ---- placement into PS3ISO, journaled ----
 * PLACING.LZU (written durably before the first rename) records the image geometry. Parts are
 * renamed from the last to part 0: scanners (webMAN, find_backup) only list NAME.iso.0, so no
 * image is visible until every part is in place. After an interruption, Recover Disc re-reads
 * every part where it is against DECRYPT.LZU's block hashes and finishes the moves. Nothing in
 * PS3ISO is ever overwritten; a conflict or a missing part stops with an explicit message. */
static struct { uint64_t volume, part; unsigned n; } PL;
static char placed_to[200];
static void emit_placing(struct wr *w)
{ wr_printf(w,"LZPLACE/1 %llu %llu %u\n",(unsigned long long)PL.volume,(unsigned long long)PL.part,PL.n); }
static void emit_placed(struct wr *w) { wr_printf(w,"%s\n",placed_to); }
static uint64_t pl_size(unsigned i) { uint64_t off = (uint64_t)i * PL.part; return PL.volume - off < PL.part ? PL.volume - off : PL.part; }
#ifdef LZ_LAZARUS_HOST
static int sim_hook(const char *name)
{   /* simulator only: count renames; LZ_SIM_PLACE_CRASH=k exits after k, LZ_SIM_PLACE_FAIL=k fails the k-th */
    static long renames; const char *e = getenv(name);
    if (!strcmp(name,"tick")) return (int)++renames;
    return e && atol(e) == renames ? 1 : 0;
}
#endif
static enum lzu_outcome place_fail(enum lzu_dec d, const char *fmt, unsigned part)
{ S->dec = d; note(fmt,part); return LZU_O_BLOCKED; }
static enum lzu_outcome finish_placement(void)
{
    char d[48], from[200], to[200], mk[160]; unsigned i; sysFSStat sf, st;
    snprintf(d,sizeof(d),"%s/PS3ISO",dest);
    S->phase = LZU_P_PUBLISH; sink(1);
    for (i = PL.n; i-- > 0; ) {   /* check every part first: a conflict anywhere moves nothing */
        int hf, ht;
        part_path_of(iso_dir,i,from,sizeof(from)); part_path_of(d,i,to,sizeof(to));
        hf = !sysLv2FsStat(from,&sf); ht = !sysLv2FsStat(to,&st);
        if (hf && ht) return place_fail(LZU_D_PLACE_INTERRUPTED,"Image part %u exists both in the LAZARUS folder and in PS3ISO. "
                                        "Nothing was overwritten or moved; move the PS3ISO file away, then run Create a playable backup.",i);
        if (!hf && !ht) return place_fail(LZU_D_PLACE_INTERRUPTED,"Image part %u is missing from both the LAZARUS folder and PS3ISO. "
                                          "Nothing was changed; see the report.",i);
    }
    for (i = PL.n; i-- > 0; ) {
        int hf, ht;
        part_path_of(iso_dir,i,from,sizeof(from)); part_path_of(d,i,to,sizeof(to));
        hf = !sysLv2FsStat(from,&sf); ht = !sysLv2FsStat(to,&st);
        if (hf && ht) return place_fail(LZU_D_PLACE_INTERRUPTED,"Image part %u exists both in the LAZARUS folder and in PS3ISO. "
                                        "Nothing was overwritten; move the PS3ISO file away, then run Create a playable backup.",i);
        if (!hf && !ht) return place_fail(LZU_D_PLACE_INTERRUPTED,"Image part %u is missing from both the LAZARUS folder and PS3ISO. "
                                          "Nothing was changed; see the report.",i);
        if (ht) {
            if (st.st_size != pl_size(i)) return place_fail(LZU_D_PLACE_INTERRUPTED,"PS3ISO holds a part %u of unexpected size; "
                                                            "it was not touched.",i);
            continue;   /* moved before the interruption */
        }
        if (sf.st_size != pl_size(i)) return place_fail(LZU_D_PLACE_INTERRUPTED,"Staged image part %u has an unexpected size; "
                                                        "nothing more was moved.",i);
#ifdef LZ_LAZARUS_HOST
        if (sim_hook("LZ_SIM_PLACE_FAIL")) { sim_hook("tick"); goto rename_failed; }
#endif
        if (sysLv2FsRename(from,to)) goto rename_failed;
#ifdef LZ_LAZARUS_HOST
        sim_hook("tick");
        if (sim_hook("LZ_SIM_PLACE_CRASH")) _Exit(7);   /* simulated power loss mid-placement */
#endif
    }
    part_path_of(d,0,placed_to,sizeof(placed_to));
    snprintf(mk,sizeof(mk),"%s/PLACED.LZU",iso_dir);
    if (replace_text(mk,emit_placed)) return place_fail(LZU_D_PLACE_INTERRUPTED,"The image is in PS3ISO but its record could not be "
                                                         "written (part %u). Run Create a playable backup again.",0);
    snprintf(mk,sizeof(mk),"%s/PLACING.LZU",iso_dir);
    sysLv2FsUnlink(mk);
    snprintf(S->dec_path,sizeof(S->dec_path),"%s",placed_to);
    S->dec = LZU_D_PLACED;
    return LZU_O_NONE;
rename_failed:
    return place_fail(LZU_D_PLACE_INTERRUPTED,"Moving image part %u into PS3ISO failed. Part 0 moves last, so no partial image "
                      "is visible; run Create a playable backup to finish.",i);
}
static enum lzu_outcome place_image(void)
{
    char d[48], to[200], from[200], mk[160]; unsigned i; sysFSStat st;
    PL.volume = RAW.volume; PL.part = DEC_PART; PL.n = (unsigned)((RAW.volume + DEC_PART - 1) / DEC_PART);
    snprintf(d,sizeof(d),"%s/PS3ISO",dest);
    if (ensure_dir(d)) return dec_stop(LZU_D_WRITE_ERROR,blocked("Cannot create the PS3ISO folder."),NULL);
    for (i = 0; i < PL.n; ++i) {
        part_path_of(d,i,to,sizeof(to)); part_path_of(iso_dir,i,from,sizeof(from));
        if (!sysLv2FsStat(to,&st)) return dec_stop(LZU_D_TARGET_EXISTS,blocked("A file with the image's name appeared in PS3ISO. Nothing was moved."),NULL);
        if (sysLv2FsStat(from,&st) || st.st_size != pl_size(i)) return dec_stop(LZU_D_PLACE_INTERRUPTED,blocked("A staged image part is missing or has the wrong size. Nothing was moved."),NULL);
    }
    snprintf(mk,sizeof(mk),"%s/PLACING.LZU",iso_dir);
    if (replace_text(mk,emit_placing)) return dec_stop(LZU_D_WRITE_ERROR,blocked("Cannot record the placement. Nothing was moved."),NULL);
    return finish_placement();
}
/* Re-reads one part, wherever it currently is, against the journal's block hashes. 0 equal. */
static int verify_part(const char *path, unsigned i)
{
    int fd; uint64_t at = 0, size = pl_size(i), first = (uint64_t)i * PL.part / (DEC_BLOCK * (uint64_t)LZB_SECTOR);
    if (sysLv2FsOpen(path,SYS_O_RDONLY,&fd,0,NULL,0)) return -1;
    while (at < size) {
        size_t k = size - at < sizeof(blk) ? (size_t)(size - at) : sizeof(blk), got = 0; u64 x = 0;
        uint8_t dg[32]; lz_sha256 h;
        if (stopped()) { sysLv2FsClose(fd); return 1; }
        while (got < k && !sysLv2FsRead(fd,blk + got,k - got,&x) && x) got += (size_t)x;
        if (got != k) { sysLv2FsClose(fd); return -1; }
        lz_sha256_init(&h); lz_sha256_update(&h,blk,k); lz_sha256_final(&h,dg);
        if (memcmp(dg,DHASH + (first + at / sizeof(blk)) * 32,32)) { sysLv2FsClose(fd); return -2; }
        at += k; S->verified += k; sink(0);
    }
    sysLv2FsClose(fd);
    return 0;
}
/* Finishes a placement interrupted by power loss, a crash or a failed rename. */
static enum lzu_outcome resume_placement(void)
{
    char mk[160], jp[160], line[96], d[48], path[200]; sysFSStat st; int fd, r; u64 x = 0; unsigned long long v = 0, pb = 0; unsigned n = 0, i;
    struct dec_hdr hd; uint64_t nblocks;
    iso_paths();
    snprintf(mk,sizeof(mk),"%s/PLACING.LZU",iso_dir);
    if (sysLv2FsStat(mk,&st)) return LZU_O_NONE;
    memset(line,0,sizeof(line));
    if (st.st_size >= sizeof(line) || sysLv2FsOpen(mk,SYS_O_RDONLY,&fd,0,NULL,0)) return place_fail(LZU_D_PLACE_INTERRUPTED,"Placement record %u unreadable; nothing was moved.",0);
    sysLv2FsRead(fd,line,sizeof(line) - 1,&x); sysLv2FsClose(fd);
    if (sscanf(line,"LZPLACE/1 %llu %llu %u",&v,&pb,&n) != 3 || !v || pb != DEC_PART || n != (v + pb - 1) / pb || n > LZI_MAX_PARTS)
        return place_fail(LZU_D_PLACE_INTERRUPTED,"Placement record %u is not valid; nothing was moved.",0);
    PL.volume = v; PL.part = pb; PL.n = n;
    nblocks = (v / LZB_SECTOR + DEC_BLOCK - 1) / DEC_BLOCK;
    snprintf(jp,sizeof(jp),"%s/DECRYPT.LZU",iso_dir);
    if (sysLv2FsOpen(jp,SYS_O_RDONLY,&fd,0,NULL,0)) return place_fail(LZU_D_PLACE_INTERRUPTED,"Image journal %u missing; nothing was moved.",0);
    r = sysLv2FsRead(fd,&hd,sizeof(hd),&x) || x != sizeof(hd) || memcmp(hd.magic,"LZDEC/1\n",8) || memcmp(hd.sfo,sfo_sha,32) ||
        hd.volume_sectors * LZB_SECTOR != v || hd.part_bytes != pb || hd.done_blocks != nblocks;
    if (!r && (DHASH = calloc((size_t)nblocks,32)) != NULL) {
        r = seek_to(fd,DEC_HDR) || sysLv2FsRead(fd,DHASH,(size_t)nblocks * 32,&x) || x != nblocks * 32;
    } else r = 1;
    sysLv2FsClose(fd);
    if (r) { free(DHASH); DHASH = NULL; return place_fail(LZU_D_PLACE_INTERRUPTED,"Image journal %u does not match this disc; nothing was moved.",0); }
    S->dec_total = v; S->total = v; S->verified = 0;
    S->phase = LZU_P_VERIFY; sink(1);
    snprintf(d,sizeof(d),"%s/PS3ISO",dest);
    for (i = 0; i < n; ++i) {
        part_path_of(iso_dir,i,path,sizeof(path));
        if (sysLv2FsStat(path,&st)) part_path_of(d,i,path,sizeof(path));
        if ((r = verify_part(path,i))) {
            free(DHASH); DHASH = NULL;
            if (r == 1) return dec_stop(LZU_D_CANCELLED,LZU_O_CANCELLED,"Cancelled while finishing the placement; nothing more was moved.");
            return place_fail(LZU_D_PLACE_INTERRUPTED,"Image part %u does not match its journal; it was not placed. See the report.",i);
        }
    }
    S->dec_readback = 1;
    {   enum lzu_outcome o = finish_placement();
        free(DHASH); DHASH = NULL;
        if (o != LZU_O_NONE) return o; }
    note("An interrupted placement was finished after every part was re-read against the image journal.");
    return LZU_O_NONE;
}
static void bfields_reset(void)
{
    memset((char *)S + offsetof(struct lzu_status,backup),0,
           offsetof(struct lzu_status,b_iso_only_update) + sizeof(S->b_iso_only_update) - offsetof(struct lzu_status,backup));
}
static void save_owner(void)
{
    S->ob_state = S->backup;
    snprintf(S->ob_path,sizeof(S->ob_path),"%s",S->backup != LZU_B_NONE ? S->backup_path : "");
    S->ob_parts = S->b_parts; S->ob_parts_expected = S->b_parts_expected;
    S->ob_present = S->b_present; S->ob_files = S->b_files;
    S->ob_sfo_identical = S->b_sfo_identical;
    /* only a backup that agreed with the disc so far is a fair yardstick */
    S->ob_consistent = S->b_sfo_identical && !S->b_layout_diff && !S->b_plain_diff && !S->b_hdr_warn && !S->b_read_errors;
}
static enum lzu_outcome decrypt_recover(void)
{
    static const char *const det_paths[] = {BOOT_PATH,"PS3_GAME/LICDIR/LIC.DAT"};
    static const char *const det_magic[] = {"SCE\0\0\0\0\2","PS3LICDA"};
    uint64_t sectors = 0; struct keyscan ks; uint32_t i; const struct lzi_file *det = NULL;
    static uint8_t detbuf[LZB_SECTOR] __attribute__((aligned(128)));
    uint8_t logi[16], det_plain[32], iv[16]; enum lzu_outcome o; int64_t t0 = now(); char p0[200];
    memset(&ks,0,sizeof(ks));
    S->phase = LZU_P_KEY; sink(1);
    if (lzb_open(&sectors)) { S->key = LZU_K_RAW_UNAVAILABLE; raw_free(); return LZU_O_NONE; }
    if (lzi_open_source(&RAW,"/dev_bdvd (raw sectors)",sectors * LZB_SECTOR,raw_src,NULL) || !RAW.regions ||
        !(RF = calloc(ISO_MAX,sizeof(*RF))) || !(RX = calloc(ISO_MAX,sizeof(*RX))) || lzi_tree(&RAW,RF,ISO_MAX,&nRF))
        { S->key = LZU_K_RAW_UNREADABLE; raw_free(); return LZU_O_NONE; }
    for (i = 0; i < nRF; ++i) RX[i] = &RF[i];
    qsort(RX,nRF,sizeof(*RX),cmp_file);
    /* the raw volume must describe the mounted disc (a mounted PS3_UPDATE may be hidden) */
    for (i = 0; i < nE; ++i) {
        const struct lzi_file *f = raw_find(E[i].path);
        if (!strcmp(E[i].path,"PS3_UPDATE/PS3UPDAT.PUP")) continue;
        if (!f || f->dir != E[i].dir || (!f->dir && f->size != E[i].size)) { S->key = LZU_K_RAW_UNREADABLE; raw_free(); return LZU_O_NONE; }
    }
    for (i = 0; i < 2 && !det; ++i) {
        const struct lzi_file *f = raw_find(det_paths[i]);
        if (f && !f->dir && f->size >= 16 && f->extents && !lzi_plain(&RAW,f->lba[0],1)) { det = f; ks.magic = det_magic[i]; }
    }
    if (!det) { S->key = LZU_K_UNCONFIRMED; raw_free(); return LZU_O_NONE; }
    snprintf(S->key_detect,sizeof(S->key_detect),"%s@%u",det->path,det->lba[0]);
    if (raw_sectors(det->lba[0],1,detbuf)) { S->key = LZU_K_RAW_UNREADABLE; raw_free(); return LZU_O_NONE; }
    if (snprintf(p0,sizeof(p0),"/dev_bdvd/%s",det->path) < (int)sizeof(p0)) {
        int fd; u64 x = 0;
        if (!sysLv2FsOpen(p0,SYS_O_RDONLY,&fd,0,NULL,0)) {
            ks.logi_ok = !sysLv2FsRead(fd,logi,sizeof(logi),&x) && x == sizeof(logi);
            sysLv2FsClose(fd);
        }
    }
    ks.det = detbuf; ks.logi = logi; ks.det_lba = det->lba[0];
    scan_keys(&ks);
    if (stopped()) { lz_aes_wipe(ks.key,16); raw_free(); return LZU_O_CANCELLED; }
    if (S->key != LZU_K_MATCHED) { lz_aes_wipe(ks.key,16); raw_free(); return LZU_O_NONE; }
    lz_aes128_dec_init(&KD,ks.key);
    lz_aes_wipe(ks.key,sizeof(ks.key));
    if (!confirm_key(det)) { S->key = LZU_K_UNCONFIRMED; raw_free(); return LZU_O_NONE; }
    memcpy(blk,detbuf,LZB_SECTOR);
    lz_ps3_sector_iv(det->lba[0],iv);
    lz_aes128_cbc_decrypt(&KD,iv,blk,LZB_SECTOR);
    sector_digest(blk,det_plain);
    S->key_matches = 1;
    S->phase_us[LZU_P_KEY] += (uint64_t)(now() - t0);
    o = decrypt_image(det,det_plain);
    if (o != LZU_O_NONE) { raw_free(); return o; }
    /* the decrypted image is now checked exactly like an owner backup */
    bfields_reset();
    S->dec_checked = 1;
    part_path_of(iso_dir,0,p0,sizeof(p0));
    if (backup_check_at(p0) != LZU_B_READY) {
        enum lzu_backup r = S->backup;
        raw_free();
        if (r == LZU_B_CANCELLED) return dec_stop(LZU_D_CANCELLED,LZU_O_CANCELLED,"Cancelled during the image check. The image is kept.");
        return dec_stop(LZU_D_VERIFY_FAILED,LZU_O_PARTIAL,
                        "The decrypted image did not pass the backup checks (see report). It was not placed in PS3ISO.");
    }
    {   int req = compare_earlier();
        if (req < 0) { raw_free(); return dec_stop(LZU_D_CANCELLED,LZU_O_CANCELLED,"Cancelled during the comparison. The image is kept."); }
        if (S->cmp_state == 2) {
            raw_free();
            return dec_stop(LZU_D_EARLIER_DIFFERS,LZU_O_PARTIAL,
                            "The decrypted image differs from your earlier backup where both have data. Neither was changed; it was not placed.");
        }
        if (req && S->cmp_state != 1) {
            raw_free();
            return dec_stop(LZU_D_COMPARE_INCOMPLETE,LZU_O_PARTIAL,
                            "The comparison with your earlier backup could not be completed. The image is kept, not placed; run Create a playable backup again.");
        }
    }
    o = place_image();
    raw_free();
    if (o != LZU_O_NONE) return o;
    S->backup = LZU_B_READY; snprintf(S->backup_path,sizeof(S->backup_path),"%s",S->dec_path);
    note("Decrypted with your disc key (%s). Readback matches what was written and the checks against the disc passed. "
         "Playability untested until launched.",S->key_label);
    return LZU_O_COMPLETE;
}

#include "lzu_raw.inc"

static enum lzu_outcome stop_reason(enum na_status st)
{
    if (st == NA_CANCEL) return LZU_O_CANCELLED;
    if (st == NA_IDENTITY || st == NA_SOURCE_STOP) return blocked("Disc changed, removed or unreadable as a whole. Progress is kept; reinsert and Resume.");
    if (st == NA_SPACE) return blocked("Destination is full. Progress is kept.");
    if (st == NA_SYNC || st == NA_STORAGE || st == NA_INVALID) return blocked("Destination write/sync failed. Progress up to the last checkpoint is kept.");
    return LZU_O_NONE;
}
static enum lzu_outcome publish_staged(void);
/* Waits for the owner's answer to a question the run cannot decide. 1 = X (continue), 0 = O / cancel. */
static int ask_unplayable(void)
{
    int64_t w0 = now();
    S->ask = 1; S->phase = LZU_P_WAIT; sink(1);
    for (;;) {
        if (stopped()) { S->ask = 0; sink(1); return 0; }
        if (!H || !H->ask || H->ask(H->user)) break;
        sysUsleep(50000);
    }
    run_t0 += now() - w0;   /* the time spent deciding is not recovery time */
    S->ask = 0; S->ask_confirmed = 1; sink(1);
    return 1;
}
/* Why the disc has no identity, in words the owner can act on (nothing is guessed: only what exists on /dev_bdvd). */
static enum lzu_outcome no_identity(void)
{
    sysFSStat st;
    if (sysLv2FsStat("/dev_bdvd",&st))
        return blocked("No disc found in the drive. Insert a PS3 game disc and run it again.");
    if (sysLv2FsStat("/dev_bdvd/PS3_GAME",&st))
        return blocked("This disc is not a PS3 game disc (no PS3_GAME folder), or the console cannot read it. Nothing was written.");
    return blocked("The disc's PARAM.SFO cannot be read, so its title is unknown. Nothing was written. "
                   "Advanced: Preserve RAW can still keep every readable sector.");
}
static enum lzu_outcome recover(void)
{
    enum lzu_outcome o; uint32_t i; unsigned round; uint64_t base;
    if (identify()) return no_identity();
    S->phase = LZU_P_INVENTORY; sink(1);
    if (walk()) return blocked("Could not read the disc file tree (or more than 8192 entries).");
    totals_reset();
    S->rep = probe();
    if (stopped()) return LZU_O_CANCELLED;
    if (S->rep == LZU_R_MIXED) {
        /* Some headers disagree: the launch executable comes back undecrypted but too few other files have a known
         * header to call the disc undecrypted (MotorStorm: one such file), or game data does not match while the
         * executable does. A logical copy may not be playable, so the owner's key is tried first. Only this case pays for the key search (D-038); without a fitting key nothing changes
         * and the logical copy continues exactly as before. */
        if ((o = resume_placement()) != LZU_O_NONE) return o;
        save_owner();
        if ((o = decrypt_recover()) != LZU_O_NONE) return o;
        S->phase = LZU_P_INVENTORY; sink(1);
        /* No fitting key and the launch file is undecrypted: the copy would take hours and could never be
         * published as playable. The owner decides, with the facts on screen. O or the XMB cancels. */
        if (S->eboot_sce == 0 && !ask_unplayable()) {
            note("Cancelled before copying: it could not be made playable without your disc key. Put it in LAZARUS/KEYS "
                 "(HDD or USB) and run again. Nothing was written.");
            return LZU_O_CANCELLED;
        }
    }
    if (S->rep == LZU_R_UNDECRYPTED) {
        /* Bytes delivered now are not a usable backup: never stored as one. */
        if ((o = resume_placement()) != LZU_O_NONE) return o;   /* D-036 placement cut short earlier */
        if (backup_check() == LZU_B_READY) {
            note("Readable ISO candidate. Game data not independently verified.");
            return LZU_O_COMPLETE;
        }
        if (S->backup == LZU_B_CANCELLED) return LZU_O_CANCELLED;
        /* D-036: the owner's key folder, then a verified decrypted image */
        save_owner();
        if ((o = decrypt_recover()) != LZU_O_NONE) return o;
        if (S->key == LZU_K_NO_FOLDER) note("No disc key folder (LAZARUS/KEYS). Eject and re-insert for automatic recheck.");
        else if (S->key == LZU_K_NO_MATCH || S->key == LZU_K_NO_KEYS)
            note("No key in LAZARUS/KEYS fits this disc (%u tested). Eject and re-insert for automatic recheck.",S->keys_tested);
        else if (S->key != LZU_K_NOT_TRIED)
            note("Disc key: %s. Eject and re-insert for automatic recheck.",lzu_key_name(S->key));
        else
            note("Game headers disagree. Eject and re-insert for automatic recheck.");
        if ((o = wait_reinsert()) != LZU_O_NONE) return o;
        note("Executable and game headers recognized after re-insertion; recovering.");
    }
    if ((o = open_job(1)) != LZU_O_NONE) return o;
    if ((o = space_check()) != LZU_O_NONE) return o;
    base = S->verified;
    for (round = 0; round < 2; ++round) {
        int64_t t0 = now();
        S->phase = round ? LZU_P_RECOVER : LZU_P_ACQUIRE;
        if (round) S->adaptive = S->partial != 0;
        for (i = 0; i < nE; ++i) {
            enum na_status st;
            if (E[i].dir || E[i].state == LZU_F_COMPLETE || E[i].state == LZU_F_ERROR) continue;
            if (round && E[i].state != LZU_F_PARTIAL) continue;
            if (stopped()) return LZU_O_CANCELLED;
            st = work(i,round ? W_ADAPT : W_SWEEP);
            S->session_verified = S->verified > base ? S->verified - base : 0;
            if ((o = stop_reason(st)) != LZU_O_NONE) return o;
        }
        S->phase_us[S->phase] += (uint64_t)(now() - t0);
    }
    if (S->complete == S->files) {
        /* files sealed in an earlier session are re-read now, so VERIFIED is never inherited */
        o = verify_staged(1);
        if (o == LZU_O_CANCELLED) return o;
        if (o != LZU_O_NONE) {
            note("A staged file no longer matches its recovery record. Run Verify Backup; nothing is published.");
            return LZU_O_PARTIAL;
        }
        /* Every staged byte has now been read back in this session (sealed now, or re-read above) and
         * the staged tree holds nothing else: the same guarantee Publish gave. Place it in GAMES. A
         * refusal (structure, existing target) keeps the verified backup in the job; the note says why. */
        o = publish_staged();
        return o == LZU_O_CANCELLED ? o : LZU_O_COMPLETE;
    }
    S->verified_all = 0;
    note("Not every file is verified; nothing was placed in GAMES (see report).");
    return LZU_O_PARTIAL;
}
static enum lzu_outcome verify(void)
{
    uint32_t i; enum lzu_outcome o;
    if (!identify()) { if ((o = open_job(0)) != LZU_O_NONE) return o; }
    else {
        offline_mode = 1;
        if (find_offline_job()) return blocked("No disc and no recovery job found on this destination.");
        job_paths();
        if (load_inventory_file()) return blocked("Job inventory is missing or damaged.");
        job_ok = 1;
        totals_reset();
        for (i = 0; i < nE; ++i) if (!E[i].dir) work(i,W_LOAD);
    }
    o = verify_staged(0);
    if (o == LZU_O_CANCELLED) return o;
    return o == LZU_O_NONE && !S->errors ? LZU_O_COMPLETE : LZU_O_PARTIAL;
}
static enum lzu_outcome publish(void)
{
    enum lzu_outcome o;
    if (identify()) return blocked("Insert the disc that was recovered, then Publish.");
    if ((o = open_job(0)) != LZU_O_NONE) return o;
    S->phase = LZU_P_PUBLISH;
    if (S->published) return blocked("Already published.");
    if (S->complete != S->files || S->errors) return blocked("Not every file is COMPLETE; nothing was published.");
    /* The journal says COMPLETE; the staged bytes must still say so. Re-read all of them. */
    o = verify_staged(0);
    if (o == LZU_O_CANCELLED) { note("Publish cancelled during verification; nothing was moved."); return o; }
    if (o != LZU_O_NONE || S->errors)
        return blocked("Staged files no longer match their verified recovery records (see report). "
                       "Nothing was published; the job is unchanged.");
    return publish_staged();
}
/* Structure gate, then one rename of the verified JB folder into GAMES (no copy). The caller has
 * just verified every staged byte. */
static enum lzu_outcome publish_staged(void)
{
    char games[64], name[64], target[128], pub[160]; struct wr w;
    S->phase = LZU_P_PUBLISH;
    /* Extensions on arbitrary game assets are hints, not a format contract. */
    {
        uint32_t i; const char *first_bad = NULL; int boot_ok = 0;
        for (i = 0; i < nE; ++i) {
            if (!strcmp(E[i].path,BOOT_PATH)) boot_ok = E[i].structure == LZU_S_MATCH;
            if (E[i].structure == LZU_S_UNREADABLE ||
                (E[i].structure == LZU_S_MISMATCH && corroborated(&first_bad,E[i].path)))
                return blocked("STRUCTURAL WARNING: unreadable or conflicting headers. Not published to GAMES.");
        }
        if (!boot_ok)
            return blocked("STRUCTURAL WARNING: missing or unrecognized launch executable. Not published to GAMES.");
        if (S->struct_warn) note("Other file headers differ; see report. Playability untested.");
    }
    if (stopped()) return LZU_O_CANCELLED;
    snprintf(games,sizeof(games),"%s/GAMES",dest);
    games_name(name,sizeof(name));
    snprintf(target,sizeof(target),"%s/%s",games,name);
    snprintf(pub,sizeof(pub),"%s/PUBLISHED.LZU",job);
    if (ensure_dir(games)) return blocked("Cannot create GAMES.");
    {
        sysFSStat st;
        if ((uint32_t)sysLv2FsStat(target,&st) != FS_MISSING)
            return blocked("GAMES target exists or cannot be checked; nothing overwritten.");
    }
    /* A power cut may leave a valid intent before rename. Reuse only after full re-verification. */
    if (!publish_intent) {
        if (wr_open(&w,pub)) return blocked("Cannot record the publish intent.");
        wr_printf(&w,"%s\n",target);
        if (wr_close(&w)) { sysLv2FsUnlink(pub); return blocked("Cannot record the publish intent."); }
    }
    if (stopped()) return LZU_O_CANCELLED;
    if (sysLv2FsRename(jb,target)) return blocked("Rename into GAMES failed; staged copy unchanged.");
    strcpy(jb,target); S->published = 1;
    snprintf(S->games_path,sizeof(S->games_path),"%s",target);
    return LZU_O_COMPLETE;
}
static enum lzu_outcome inspect(void)
{
    uint32_t i; char path[LZU_PATH + 16];
    if (identify()) return no_identity();
    S->phase = LZU_P_INVENTORY; sink(1);
    if (walk()) return blocked("Could not read the disc file tree.");
    job_paths();
    totals_reset();
    for (i = 0; i < nE; ++i) {
        if (E[i].dir) continue;
        if (stopped()) return LZU_O_CANCELLED;
        E[i].structure = snprintf(path,sizeof(path),"/dev_bdvd/%s",E[i].path) >= (int)sizeof(path) ?
                         LZU_S_UNREADABLE : structure_of(path,E[i].path,E[i].size);
        if (E[i].structure == LZU_S_MATCH) ++S->struct_ok;
        else if (E[i].structure != LZU_S_NA) ++S->struct_warn;
        if (snprintf(S->current,sizeof(S->current),"%s",E[i].path) < 0) S->current[0] = 0;
        sink(0);
    }
    S->rep = probe();
    note(S->rep == LZU_R_UNDECRYPTED ? "Systematic game header mismatch. Authentication state unknown." :
         S->struct_warn ? "Some files on the disc do not start with their expected header (see report)."
                        : "Every checked file starts with its expected header.");
    return LZU_O_COMPLETE;
}

enum lzu_outcome lzu_run(enum lzu_action a, unsigned d, const struct lzu_host *host, struct lzu_status *s)
{
    int64_t t0 = now();
    H = host; S = s; memset(S,0,sizeof(*S)); last_sink = 0; run_t0 = t0; live = NULL; offline_mode = 0; job_ok = 0;
    job[0] = jb[0] = 0; nE = 0; title[0] = revision[0] = 0;
    S->action = a; S->eboot_sce = -1; ref_tested = 0;
    if (d >= LZU_DESTS) { S->outcome = LZU_O_BLOCKED; return S->outcome; }
    strcpy(dest,dests[d]); strcpy(S->dest,dest);
    S->outcome = a == LZU_A_RECOVER ? recover() : a == LZU_A_VERIFY ? verify() :
                 a == LZU_A_PUBLISH ? publish() : a == LZU_A_PRESERVE_RAW ? raw_preserve() :
                 a == LZU_A_RAW_TO_ISO ? raw_to_iso() : inspect();
    /* D-037/D-042: a Recover that ends COMPLETE releases the disc, unless the owner turned eject
     * off; any other result keeps it in the drive so the owner can retry. A failed eject is
     * reported and changes nothing else. */
    if (a == LZU_A_RECOVER && S->outcome == LZU_O_COMPLETE && !H->no_eject) {
        int rc = lzb_eject();
        S->ejected = rc ? 2 : 1; S->eject_rc = (uint32_t)rc;
    }
    S->elapsed_us = (uint64_t)(now() - run_t0);
    write_reports();
    backup_free();
    S->phase = LZU_P_DONE;
    sink(1);
    return S->outcome;
}
