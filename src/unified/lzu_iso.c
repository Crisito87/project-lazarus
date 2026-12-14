/* Read-only ISO 9660 / Joliet reader for an owner's PS3 ISO backup (see lzu_iso.h).
 * Format facts used: volume descriptors from sector 16 (ECMA-119), Joliet SVD escape
 * "%/@", "%/C" or "%/E"; PS3 sector 0 holds a big-endian count of unencrypted regions
 * followed (at byte 8) by [first,last] LBA pairs. Nothing here decrypts or writes. */
#include "lzu_iso.h"
#include <lv2/sysfs.h>
#include <sys/file.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3]; }

static int split_base(const char *path, char *base, size_t cap)
{
    size_t n = strlen(path);
    if (n < 6 || n >= cap || strcasecmp(path + n - 6,".iso.0")) return 0;
    memcpy(base,path,n - 1); base[n - 1] = 0; /* "NAME.iso." */
    return 1;
}
static int part_path(const struct lzi_image *m, unsigned i, char *out, size_t cap)
{
    char base[256];
    if (!m->split) return snprintf(out,cap,"%s",m->path) >= (int)cap ? -1 : 0;
    if (!split_base(m->path,base,sizeof(base))) return -1;
    return snprintf(out,cap,"%s%u",base,i) >= (int)cap ? -1 : 0;
}
void lzi_close(struct lzi_image *m)
{
    if (m->fd >= 0) sysLv2FsClose(m->fd);
    m->fd = -1; m->fd_part = -1;
}
int lzi_read(struct lzi_image *m, uint64_t off, void *buf, size_t n)
{
    uint8_t *p = buf;
    if (off > m->avail || n > m->avail - off) return -1;
    if (m->src) return m->src(m->ctx,off,buf,n) ? -1 : 0;
    while (n) {
        unsigned i = 0; uint64_t base = 0, in, take; u64 got = 0, at = 0; char path[272];
        while (i < m->parts && off >= base + m->part_size[i]) base += m->part_size[i++];
        if (i == m->parts) return -1;
        in = off - base;
        take = m->part_size[i] - in < n ? m->part_size[i] - in : n;
        if (m->fd_part != (int)i) {
            lzi_close(m);
            if (part_path(m,i,path,sizeof(path)) || sysLv2FsOpen(path,SYS_O_RDONLY,&m->fd,0,NULL,0)) { m->fd = -1; return -1; }
            m->fd_part = (int)i;
        }
        if (sysLv2FsLSeek64(m->fd,in,0,&at) || at != in) return -1;
        while (take) {
            if (sysLv2FsRead(m->fd,p,take,&got) || !got || got > take) return -1;
            p += got; off += got; n -= (size_t)got; take -= got;
        }
    }
    return 0;
}
static int parse_head(struct lzi_image *m);
int lzi_open_source(struct lzi_image *m, const char *label, uint64_t avail,
                    int (*src)(void *, uint64_t, void *, size_t), void *ctx)
{
    memset(m,0,sizeof(*m)); m->fd = -1; m->fd_part = -1;
    if (!src || snprintf(m->path,sizeof(m->path),"%s",label) >= (int)sizeof(m->path)) return -1;
    m->src = src; m->ctx = ctx; m->parts = 1; m->part_size[0] = avail; m->avail = avail;
    return parse_head(m);
}
int lzi_open(struct lzi_image *m, const char *path)
{
    sysFSStat st; unsigned i;
    memset(m,0,sizeof(*m)); m->fd = -1; m->fd_part = -1;
    if (snprintf(m->path,sizeof(m->path),"%s",path) >= (int)sizeof(m->path)) return -1;
    { char base[256]; m->split = (unsigned)split_base(path,base,sizeof(base)); }
    for (i = 0; i < LZI_MAX_PARTS; ++i) {
        char p[272];
        if (part_path(m,i,p,sizeof(p)) || sysLv2FsStat(p,&st) || (st.st_mode & 0170000) != 0100000 || !st.st_size) break;
        if (st.st_size > UINT64_MAX - m->avail) return -1;
        m->part_size[i] = st.st_size; m->avail += st.st_size; ++m->parts;
        if (!m->split) break;
    }
    if (!m->parts) return -1;
    return parse_head(m);
}
static int parse_head(struct lzi_image *m)
{
    uint8_t s[LZI_SECTOR]; unsigned i; uint32_t n;
    if (m->avail < 17 * LZI_SECTOR) return -1;
    if (lzi_read(m,16 * (uint64_t)LZI_SECTOR,s,sizeof(s)) || s[0] != 1 || memcmp(s + 1,"CD001",5) ||
        (s[128] | s[129] << 8) != LZI_SECTOR || le32(s+80) < 17 || le32(s+80) != be32(s+84))
        { lzi_close(m); return -1; }
    m->volume = (uint64_t)le32(s + 80) * LZI_SECTOR;
    if (lzi_read(m,0,s,sizeof(s))) { lzi_close(m); return -1; }
    n = be32(s);
    if (n && n <= LZI_MAX_REGIONS) {
        uint32_t prev = 0;
        for (i = 0; i < n; ++i) {
            uint32_t a = be32(s + 8 + 8 * i), b = be32(s + 12 + 8 * i);
            if (b < a || (!i && a) || (i && a <= prev) || (uint64_t)b * LZI_SECTOR >= m->volume) { m->regions = 0; break; }
            m->region[2*i] = a; m->region[2*i+1] = b; prev = b; m->regions = i + 1;
        }
    }
    return 0;
}
int lzi_plain(const struct lzi_image *m, uint32_t lba, uint32_t sectors)
{
    unsigned i; uint64_t last = (uint64_t)lba + (sectors ? sectors : 1) - 1;
    for (i = 0; i < m->regions; ++i)
        if (lba >= m->region[2*i] && last <= m->region[2*i+1]) return 1;
    return 0;
}
int lzi_file_present(const struct lzi_image *m, const struct lzi_file *f)
{
    unsigned i;
    for (i = 0; i < f->extents; ++i)
        if ((uint64_t)f->lba[i] * LZI_SECTOR + f->len[i] > m->avail ||
            (uint64_t)f->lba[i] * LZI_SECTOR + f->len[i] > m->volume) return 0;
    return 1;
}

/* ---------- directory records ---------- */
struct root { uint32_t lba, size; int joliet; };
static int find_root(struct lzi_image *m, struct root *r)
{
    uint8_t s[LZI_SECTOR]; unsigned k;
    memset(r,0,sizeof(*r));
    for (k = 16; k < 32; ++k) {
        if (lzi_read(m,(uint64_t)k * LZI_SECTOR,s,sizeof(s)) || memcmp(s + 1,"CD001",5)) return -1;
        if (s[0] == 1 && !r->joliet) { r->lba = le32(s + 156 + 2); r->size = le32(s + 156 + 10); }
        if (s[0] == 2 && s[88] == '%' && s[89] == '/' && (s[90] == '@' || s[90] == 'C' || s[90] == 'E')) {
            if (le32(s+80) != be32(s+84) || (uint64_t)le32(s+80) * LZI_SECTOR != m->volume) return -1;
            r->lba = le32(s + 156 + 2); r->size = le32(s + 156 + 10); r->joliet = 1;
        }
        if (s[0] == 255) return r->size ? 0 : -1;
    }
    return -1;
}
/* Decodes a record name into UTF-8 without the ";version" suffix. Returns -1 when invalid. */
static int rec_name(const uint8_t *r, int joliet, char *out, size_t cap)
{
    unsigned len = r[32], i; size_t k = 0;
    const uint8_t *nm = r + 33;
    if (joliet) {
        if (len & 1) return -1;
        for (i = 0; i < len; i += 2) {
            unsigned c = (unsigned)nm[i] << 8 | nm[i+1];
            if (c == ';') break;
            if (c < 0x80) { if (k + 1 >= cap) return -1; out[k++] = (char)c; }
            else if (c < 0x800) { if (k + 2 >= cap) return -1; out[k++] = (char)(0xC0 | c >> 6); out[k++] = (char)(0x80 | (c & 63)); }
            else { if (k + 3 >= cap) return -1; out[k++] = (char)(0xE0 | c >> 12); out[k++] = (char)(0x80 | ((c >> 6) & 63)); out[k++] = (char)(0x80 | (c & 63)); }
        }
    } else {
        for (i = 0; i < len && nm[i] != ';'; ++i) { if (k + 1 >= cap) return -1; out[k++] = (char)nm[i]; }
        if (k && out[k-1] == '.') --k;
    }
    out[k] = 0;
    return k ? 0 : -1;
}
/* Calls back for each record of a directory (except . and ..). */
typedef int (*rec_fn)(void *, const uint8_t *rec, const char *name);
static int each_record(struct lzi_image *m, uint32_t lba, uint32_t size, int joliet, rec_fn fn, void *u)
{
    uint8_t *d; uint32_t off = 0; int rc = 0;
    if (!size || size > (UINT32_C(8) << 20)) return -1;
    if (!(d = malloc(size))) return -1;
    if (lzi_read(m,(uint64_t)lba * LZI_SECTOR,d,size)) { free(d); return -1; }
    while (off < size && !rc) {
        unsigned n = d[off]; char name[LZI_PATH];
        if (!n) { off = (off / LZI_SECTOR + 1) * LZI_SECTOR; continue; }
        if (n < 34 || off + n > size || 33u + d[off+32] > n) { rc = -1; break; }
        if (!(d[off+32] == 1 && (d[off+33] == 0 || d[off+33] == 1))) {
            if (rec_name(d + off,joliet,name,sizeof(name))) { rc = -1; break; }
            rc = fn(u,d + off,name);
        }
        off += n;
    }
    free(d);
    return rc;
}

struct walkctx {
    struct lzi_file *out; uint32_t max, count;
    const char *prefix;
    int continuing;
};
static int add_record(void *v, const uint8_t *r, const char *name)
{
    struct walkctx *w = v; struct lzi_file *f;
    char path[LZI_PATH];
    if (snprintf(path,sizeof(path),"%s%s%s",w->prefix,w->prefix[0] ? "/" : "",name) >= (int)sizeof(path)) return -1;
    /* multi-extent: consecutive records of one file; the previous carried flag 0x80 */
    if (le32(r+2) != be32(r+6) || le32(r+10) != be32(r+14)) return -1;
    if (w->continuing) {
        f = &w->out[w->count-1];
        if (strcmp(f->path,path) || f->extents == LZI_MAX_EXTENTS || (r[25] & 2)) return -1;
    } else {
        if (w->count == w->max) return -1;
        f = &w->out[w->count++]; memset(f,0,sizeof(*f));
        strcpy(f->path,path); f->dir = (r[25] & 2) != 0;
    }
    f->lba[f->extents] = le32(r + 2); f->len[f->extents] = le32(r + 10);
    w->continuing = r[25] & 0x80;
    if (w->continuing && (f->dir || !f->len[f->extents])) return -1;
    if (!f->dir) f->size += f->len[f->extents];
    ++f->extents;
    return 0;
}
int lzi_tree(struct lzi_image *m, struct lzi_file *out, uint32_t max, uint32_t *count)
{
    struct root r; struct walkctx w; uint32_t next = 0, i;
    *count = 0;
    if (find_root(m,&r)) return -1;
    w.out = out; w.max = max; w.count = 0; w.prefix = "";
    w.continuing = 0;
    if (each_record(m,r.lba,r.size,r.joliet,add_record,&w) || w.continuing) return -1;
    /* breadth-first: directories are expanded in the order they were added */
    while (next < w.count) {
        struct lzi_file *d = &out[next++];
        uint32_t before = w.count;
        if (!d->dir) continue;
        w.prefix = d->path;
        if (each_record(m,d->lba[0],d->len[0],r.joliet,add_record,&w) || w.continuing) return -1;
        for (i = before; i < w.count; ++i) if (strlen(out[i].path) <= strlen(d->path)) return -1;
    }
    *count = w.count;
    return 0;
}

struct findctx { const char *name; uint32_t lba, size; int dir, found; };
static int match(void *v, const uint8_t *r, const char *name)
{
    struct findctx *f = v;
    if (!f->found && !strcasecmp(name,f->name)) {
        f->lba = le32(r + 2); f->size = le32(r + 10); f->dir = (r[25] & 2) != 0; f->found = 1;
    }
    return 0;
}
int lzi_param_sfo(struct lzi_image *m, uint8_t *buf, size_t cap)
{
    struct root r; struct findctx f;
    if (find_root(m,&r)) return -1;
    memset(&f,0,sizeof(f)); f.name = "PS3_GAME";
    if (each_record(m,r.lba,r.size,r.joliet,match,&f) || !f.found || !f.dir) return -1;
    { uint32_t lba = f.lba, size = f.size;
      memset(&f,0,sizeof(f)); f.name = "PARAM.SFO";
      if (each_record(m,lba,size,r.joliet,match,&f) || !f.found || f.dir || !f.size || f.size > cap) return -1; }
    if (lzi_read(m,(uint64_t)f.lba * LZI_SECTOR,buf,f.size)) return -1;
    return (int)f.size;
}
