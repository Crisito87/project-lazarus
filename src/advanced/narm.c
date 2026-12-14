#include "narm.h"
#include "../core/lz_sha256.h"
#include "../core/lz_md5.h"
#include <stdlib.h>
#include <string.h>

/* NARM/1 is binary, big endian and not the Python ARM1 journal. */
enum tag { R_SESSION = 1, R_PASS, R_PASS_END, R_TRY, R_OBS, R_DATA, R_VERIFY,
           R_INVALID, R_DONE, R_LOST, R_EXPORT, R_FINAL, R_COMMIT, R_ROUND };
enum data_kind { D_PREFIX, D_FULL, D_CONFLICT, D_HOLD };
enum { MAX_RECORDS = 2000000 };
struct rec { unsigned tag, flag; uint32_t i, length, code; uint64_t a, b; uint8_t sha[32], aux[16]; };
static const uint8_t magic[8] = { 'L','Z','N','A','R','M','1',0 };
static const uint8_t magic2[8] = { 'L','Z','N','A','R','M','2',0 };
static int commit(struct na_job *j);

static void put32(uint8_t *p, uint32_t v)
{ p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static uint32_t get32(const uint8_t *p)
{ return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3]; }
static void put64(uint8_t *p, uint64_t v) { put32(p, (uint32_t)(v >> 32)); put32(p+4, (uint32_t)v); }
static uint64_t get64(const uint8_t *p) { return (uint64_t)get32(p)<<32 | get32(p+4); }
static void sha(const void *data, size_t n, uint8_t out[32])
{ lz_sha256 h; lz_sha256_init(&h); lz_sha256_update(&h,data,n); lz_sha256_final(&h,out); }
static void chain(const uint8_t prev[32], const uint8_t buf[128], uint8_t out[32])
{
    lz_sha256 h; lz_sha256_init(&h); lz_sha256_update(&h,prev,32);
    lz_sha256_update(&h,buf,96); lz_sha256_final(&h,out);
}
static void add64(uint64_t *acc, uint64_t n)
{ *acc = n > UINT64_MAX - *acc ? UINT64_MAX : *acc + n; }
static uint64_t off(const struct na_job *j, uint32_t i) { return (uint64_t)i * j->policy.granule; }
static uint32_t span(const struct na_job *j, uint32_t a, uint32_t count)
{
    uint64_t end = off(j, a + count);
    if (end > j->id.size) end = j->id.size;
    return (uint32_t)(end - off(j, a));
}
static uint64_t now(struct na_job *j) { return j->ops.clock ? j->ops.clock(j->ops.ctx) : 0; }
static uint64_t since(struct na_job *j, uint64_t t0) { uint64_t t = now(j); return t > t0 ? t - t0 : 0; }
static int cancelled(struct na_job *j) { return j->ops.cancel && j->ops.cancel(j->ops.ctx); }
static void notice(struct na_job *j) { if (j->ops.progress) j->ops.progress(j->ops.ctx); }
static int string_ok(const char *p, size_t cap, int path)
{
    size_t i, base = 0;
    for (i = 0; i < cap; ++i) {
        unsigned char c = (unsigned char)p[i];
        if (!c || (path && c == '/')) {
            size_t n = i - base;
            if (!n || (path && n <= 2 && p[base] == '.' && (n == 1 || p[base+1] == '.'))) return 0;
            if (!c) return 1;
            base = i + 1;
        } else if (c < 32 || c > 126 || c == ':' || c == '\\') return 0;
    }
    return 0;
}
static int identity_ok(const struct na_identity *id)
{
    return id->representation == NA_REP_LOGICAL && id->size && id->size <= INT64_MAX &&
           string_ok(id->title, sizeof(id->title), 0) && string_ok(id->revision, sizeof(id->revision), 0) &&
           string_ok(id->path, sizeof(id->path), 1);
}
int na_same_identity(const struct na_identity *a, const struct na_identity *b)
{
    return identity_ok(a) && identity_ok(b) && a->size == b->size && a->stamp == b->stamp &&
           a->representation == b->representation && !strcmp(a->title, b->title) &&
           !strcmp(a->revision, b->revision) && !strcmp(a->path, b->path) &&
           !memcmp(a->fingerprint, b->fingerprint, 32);
}
static int bound(struct na_job *j)
{
    struct na_identity current;
    memset(&current, 0, sizeof(current));
    return !j->ops.identity(j->ops.ctx, &current) && na_same_identity(&current, &j->id);
}
static int policy_ok(const struct na_job *j)
{
    const struct na_policy *p = &j->policy;
    return p->quantum && p->granule >= p->quantum && p->block >= p->granule &&
           p->block <= j->capacity && p->block <= NA_IO_MAX && !(p->granule % p->quantum) &&
           !(p->block % p->granule) && p->passes && p->passes <= 32 &&
           p->per_cell && p->per_cell <= UINT16_MAX && p->total && p->total <= 200000 &&
           p->pack_limit >= j->id.size && p->pack_limit <= INT64_MAX &&
           p->mode <= NA_MODE_DIRECT && p->commit <= (UINT32_C(1) << 30) &&
           (!p->mode || p->commit) &&
           (j->id.size - 1) / p->granule + 1 <= NA_MAX_CELLS;
}
static enum na_status fail_io(struct na_job *j, enum na_status st, int rc)
{
    if (rc == -28 || (uint32_t)rc == UINT32_C(0x80010023)) st = NA_SPACE;
    j->error = st; j->raw_io = rc; return st;
}
static int exact(struct na_job *j, enum na_file file, uint64_t at, void *buf, size_t n, int write)
{
    unsigned char *p = buf;
    while (n) {
        size_t got = 0;
        int rc = write ? j->ops.write(j->ops.ctx,file,at,p,n,&got) :
                          j->ops.read(j->ops.ctx,file,at,p,n,&got);
        if (rc || !got || got > n) {
            fail_io(j, write ? NA_STORAGE : NA_CORRUPT, rc);
            return -1;
        }
        if (write) add64(&j->dest_write,got); else add64(&j->dest_read,got);
        p += got; at += got; n -= got;
    }
    return 0;
}
static int flushed(struct na_job *j, enum na_file file)
{
    int rc = j->ops.sync(j->ops.ctx,file);
    if (rc) { fail_io(j, NA_SYNC, rc); return -1; }
    return 0;
}
static int room(struct na_job *j, uint64_t needed)
{
    uint64_t bytes = 0;
    int rc = j->ops.free_bytes(j->ops.ctx,&bytes);
    if (rc) { fail_io(j,NA_STORAGE,rc); return 0; }
    if (bytes < j->policy.reserve || needed > bytes - j->policy.reserve) {
        fail_io(j,NA_SPACE,0); return 0;
    }
    return 1;
}
static void state(struct na_job *j, uint32_t i, enum na_state next)
{
    struct na_cell *c = &j->cells[i]; uint32_t n = span(j,i,1);
    if (c->state == NA_VERIFIED) j->verified -= n;
    if (c->state == NA_CONFLICT) j->conflict -= n;
    c->state = (uint8_t)next;
    if (next == NA_VERIFIED) j->verified += n;
    if (next == NA_CONFLICT) j->conflict += n;
}
static uint32_t per_cell(const struct na_job *j) { return j->policy.per_cell * (j->rounds + 1); }
static uint32_t total(const struct na_job *j) { return j->policy.total * (j->rounds + 1); }
static int eligible(const struct na_job *j, uint32_t i)
{
    const struct na_cell *c = &j->cells[i];
    return c->state != NA_VERIFIED && c->state != NA_CONFLICT && c->state != NA_ACQUIRED &&
           !c->hold && c->attempts < per_cell(j);
}
static int in_attempt(const struct na_job *j, uint32_t i)
{ return j->started && i >= j->pending && i - j->pending < j->tried; }

static int apply(struct na_job *j, const struct rec *r)
{
    struct na_cell *c = r->i < j->count ? &j->cells[r->i] : NULL;
    uint32_t i, n = c ? span(j,r->i,1) : 0;
    if (j->sealed && r->tag != R_COMMIT) return -1; /* the batch holding R_FINAL ends in R_COMMIT */
    switch (r->tag) {
    case R_SESSION:
        if (!r->a || j->started) return -1;
        j->session = r->a; break;
    case R_PASS:
        if (!j->session || j->started || j->pass_open || j->pass >= j->policy.passes || j->exporting) return -1;
        ++j->pass; j->cursor = 0; j->pass_open = 1; break;
    case R_PASS_END:
        if (!j->pass_open || j->started) return -1;
        j->pass_open = 0; break;
    case R_TRY:
        if (!j->session || j->started || j->exporting || !c || !r->length ||
            r->length > j->count - r->i || r->length > j->policy.block / j->policy.granule ||
            span(j,r->i,r->length) > j->policy.block ||
            j->attempts >= total(j) || r->a < j->pack_end || r->a > j->policy.pack_limit) return -1;
        if (r->flag) {
            if (r->flag != 1 || r->length != 1 || c->attempts >= per_cell(j) ||
                c->damaged || c->ref.len != n || (c->state != NA_VERIFIED && c->state != NA_UNCERTAIN)) return -1;
        } else {
            if (!j->pass_open || r->i < j->cursor) return -1;
            for (i = r->i; i < r->i + r->length; ++i)
                if (!eligible(j,i) || j->cells[i].pass == j->pass) return -1;
        }
        for (i = r->i; i < r->i + r->length && !r->flag; ++i)
            if (j->cells[i].attempts) { ++j->retries; break; }
        for (i = r->i; i < r->i + r->length; ++i) {
            ++j->cells[i].attempts;
            if (!r->flag) j->cells[i].pass = (uint8_t)j->pass;
            state(j,i,NA_UNCERTAIN);
        }
        if (!r->flag) j->cursor = r->i + r->length;
        j->pending = r->i; j->tried = r->length; j->audit = r->flag; ++j->attempts;
        j->started = 1; j->observed = 0; j->admitted = 0;
        j->requested = span(j,r->i,r->length); j->visited = off(j,r->i);
        /* Permanently reserve existing uncommitted tails before admitting a new blob. */
        j->pack_end = r->a;
        break;
    case R_OBS:
        if (!j->started || j->observed || r->i != j->pending || r->flag > NA_SOURCE_CANCEL || r->b > 1) return -1;
        if ((r->flag == NA_READ_OK || r->flag == NA_READ_SHORT) &&
            (!r->b || r->a != off(j,r->i) || r->code || !r->length ||
             (r->flag == NA_READ_OK ? r->length != j->requested : r->length >= j->requested))) return -1;
        j->admitted = r->flag <= NA_READ_SHORT ? r->length : 0;
        j->last_status = (enum na_read_status)r->flag; j->last_raw = r->code;
        j->last_count = r->length; j->last_landed = r->a; j->observed = 1;
        if (j->admitted) ++j->reads_ok; else ++j->read_errors;
        add64(&j->source_io,j->admitted);
        break;
    case R_DATA:
        if (!c || !in_attempt(j,r->i) || !j->observed || c->state != NA_UNCERTAIN ||
            !r->length || r->length > n || r->flag > D_HOLD ||
            off(j,r->i) - off(j,j->pending) + r->length > j->admitted ||
            r->a != (j->direct && r->flag <= D_FULL ? off(j,r->i) : j->pack_end) ||
            r->length > j->policy.pack_limit - r->a) return -1;
        if ((r->flag == D_FULL && r->length != n) || (r->flag == D_PREFIX && r->length == n) ||
            (r->flag >= D_CONFLICT && (!c->ref.len || c->alternate.len))) return -1;
        {
            struct na_ref *b = r->flag >= D_CONFLICT ? &c->alternate : &c->ref;
            b->at = r->a; b->len = r->length; memcpy(b->sha,r->sha,32);
        }
        if (!j->direct || r->flag >= D_CONFLICT) j->pack_end = r->a + r->length;
        if (r->flag == D_CONFLICT) state(j,r->i,NA_CONFLICT);
        else if (r->flag == D_HOLD) c->hold = 1;
        else {
            c->damaged = 0;
            state(j,r->i,r->flag == D_FULL ? NA_ACQUIRED : NA_UNCERTAIN);
        }
        break;
    case R_VERIFY:
        if (!c || c->damaged || c->ref.len != n || memcmp(r->sha,c->ref.sha,32) ||
            (c->state != NA_ACQUIRED &&
             !(c->state == NA_UNCERTAIN && in_attempt(j,r->i) && j->observed &&
               off(j,r->i) - off(j,j->pending) + n <= j->admitted))) return -1;
        if (c->attempts > 1) add64(&j->retry_recovered,n);
        state(j,r->i,NA_VERIFIED); break;
    case R_INVALID:
        if (!c || !c->ref.len || c->damaged || j->started || j->exporting) return -1;
        c->damaged = 1;
        if (c->state != NA_CONFLICT) state(j,r->i,NA_UNCERTAIN);
        break;
    case R_DONE: case R_LOST:
        if (!j->started || (r->tag == R_DONE && !j->observed)) return -1;
        if (r->tag == R_DONE)
            for (i = j->pending; i < j->pending + j->tried; ++i)
                if (j->cells[i].state == NA_UNCERTAIN && !j->cells[i].ref.len) state(j,i,NA_FAILED);
        if (r->tag == R_DONE) add64(&j->t_source,r->b);
        j->started = j->observed = j->audit = 0; break;
    case R_EXPORT:
        if (j->started || j->verified != j->id.size || j->conflict || j->exporting) return -1;
        j->exporting = 1; break;
    case R_FINAL:
        if (!j->exporting || j->started || j->verified != j->id.size || r->a != j->id.size) return -1;
        memcpy(j->final_sha,r->sha,32); memcpy(j->final_md5,r->aux,16); j->sealed = 1; break;
    case R_COMMIT:
        if (!j->batch) return -1;
        j->t_sync = r->a; break;
    case R_ROUND:
        if (!j->batch || j->started || j->pass_open || j->exporting || j->rounds >= 255 ||
            r->a != (uint64_t)j->rounds + 1) return -1;
        ++j->rounds; j->pass = 0; j->cursor = 0;
        for (i = 0; i < j->count; ++i)
            if (j->cells[i].state != NA_VERIFIED && j->cells[i].state != NA_CONFLICT) j->cells[i].pass = 0;
        break;
    default: return -1;
    }
    return 0;
}

static int write_rec(struct na_job *j, const struct rec *r)
{
    uint8_t b[NA_REC] = {0};
    if (j->poisoned || j->map_end >= NA_HDR + (uint64_t)MAX_RECORDS * NA_REC) {
        fail_io(j,NA_LIMIT,0); return -1;
    }
    j->poisoned = 1;
    if (apply(j,r)) { fail_io(j,NA_CORRUPT,0); return -1; }
    b[0] = (uint8_t)r->tag; b[1] = (uint8_t)r->flag;
    put32(b+4,r->i); put32(b+8,r->length); put32(b+12,r->code);
    put64(b+16,r->a); put64(b+24,r->b); memcpy(b+32,r->sha,32); memcpy(b+64,r->aux,16);
    chain(j->previous,b,b+96);
    if (j->batch) { /* NARM/2: durable only at the next commit(), after the data sync */
        memcpy(j->batch + (size_t)j->batched * NA_REC,b,NA_REC); ++j->batched;
        memcpy(j->previous,b+96,32); j->map_end += NA_REC; j->poisoned = 0;
        return j->batched >= NA_BATCH - 1 ? commit(j) : 0;
    }
    if (exact(j,NA_MAP,j->map_end,b,sizeof(b),1) || flushed(j,NA_MAP)) return -1;
    memcpy(j->previous,b+96,32); j->map_end += NA_REC; j->map_durable = j->map_end;
    j->poisoned = 0; return 0;
}
/* Data before metadata: sync payload, then one journal write ending in R_COMMIT, then
 * sync the journal. A crash before the journal sync loses at most this batch (records
 * after the last durable R_COMMIT are discarded on replay; their bytes are re-read). */
static int commit(struct na_job *j)
{
    uint8_t *b;
    uint64_t t0;
    if (!j->batch || !j->batched) return 0;
    if (j->poisoned) return -1;
    t0 = now(j); j->poisoned = 1;
    if (flushed(j,NA_PACK)) return -1;
    b = j->batch + (size_t)j->batched * NA_REC;
    memset(b,0,NA_REC); b[0] = R_COMMIT; put32(b+8,j->batched);
    put64(b+16,j->t_sync); put64(b+24,j->commits + 1);
    chain(j->previous,b,b+96);
    if (exact(j,NA_MAP,j->map_durable,j->batch,(size_t)(j->batched + 1) * NA_REC,1) ||
        flushed(j,NA_MAP)) return -1;
    memcpy(j->previous,b+96,32);
    j->map_end += NA_REC; j->map_durable = j->map_end;
    j->batched = 0; j->since_commit = 0; ++j->commits;
    add64(&j->t_sync,since(j,t0));
    j->poisoned = 0; return 0;
}
static enum na_status settle(struct na_job *j, enum na_status st)
{
    if (j->batch && j->batched && !j->poisoned && commit(j)) return j->error;
    return st;
}
static int simple(struct na_job *j, unsigned tag)
{ struct rec r = {0}; r.tag = tag; return write_rec(j,&r); }
static void header(const struct na_job *j, uint8_t b[NA_HDR])
{
    memset(b,0,NA_HDR); memcpy(b,j->version == 2 ? magic2 : magic,8);
    put64(b+8,j->id.size); put64(b+16,j->id.stamp); put64(b+24,j->acquisition);
    put32(b+32,j->id.representation); put32(b+36,j->policy.block); put32(b+40,j->policy.quantum);
    put32(b+44,j->policy.granule); put32(b+48,j->policy.passes); put32(b+52,j->policy.per_cell);
    put32(b+56,j->policy.total); put64(b+64,j->policy.pack_limit); put64(b+72,j->policy.reserve);
    memcpy(b+80,j->id.title,16); memcpy(b+96,j->id.revision,16); memcpy(b+112,j->id.path,NA_PATH);
    memcpy(b+304,j->id.fingerprint,32);
    if (j->version == 2) { put32(b+336,j->policy.mode); put32(b+340,j->policy.commit); }
    sha(b,352,b+352);
}
static int unpack(struct na_job *j, const uint8_t b[NA_HDR])
{
    uint8_t dg[32]; sha(b,352,dg);
    if (memcmp(b+352,dg,32)) return -1;
    if (!memcmp(b,magic2,8)) {
        j->version = 2; j->policy.mode = get32(b+336); j->policy.commit = get32(b+340);
        if (!j->policy.commit) return -1;
    } else if (memcmp(b,magic,8)) return -1;
    else j->version = 1;
    j->id.size = get64(b+8); j->id.stamp = get64(b+16); j->acquisition = get64(b+24);
    j->id.representation = get32(b+32); j->policy.block = get32(b+36); j->policy.quantum = get32(b+40);
    j->policy.granule = get32(b+44); j->policy.passes = get32(b+48); j->policy.per_cell = get32(b+52);
    j->policy.total = get32(b+56); j->policy.pack_limit = get64(b+64); j->policy.reserve = get64(b+72);
    memcpy(j->id.title,b+80,16); memcpy(j->id.revision,b+96,16); memcpy(j->id.path,b+112,NA_PATH);
    memcpy(j->id.fingerprint,b+304,32); memcpy(j->previous,b+352,32);
    return !j->acquisition || !identity_ok(&j->id) || !policy_ok(j) ? -1 : 0;
}
static int replay(struct na_job *j, uint64_t size)
{
    uint8_t b[NA_REC], digest[32];
    if ((size - NA_HDR) / NA_REC > MAX_RECORDS) return -1;
    if (j->batch) {
        /* Find the last durable R_COMMIT. Only a torn tail of at most one batch may follow
         * it; a break further from the end is corruption, never silently dropped. */
        uint8_t prev[32]; uint64_t pos = NA_HDR, good = NA_HDR;
        memcpy(prev,j->previous,32);
        while (size - pos >= NA_REC) {
            if (exact(j,NA_MAP,pos,b,sizeof(b),0)) return -1;
            chain(prev,b,digest);
            if (memcmp(digest,b+96,32)) break;
            memcpy(prev,b+96,32); pos += NA_REC;
            if (b[0] == R_COMMIT) good = pos;
        }
        if (size - good > (uint64_t)NA_BATCH * NA_REC) return -1;
        size = good;
    }
    while (size - j->map_end >= NA_REC) {
        struct rec r = {0};
        if (exact(j,NA_MAP,j->map_end,b,sizeof(b),0)) return -1;
        chain(j->previous,b,digest);
        if (memcmp(digest,b+96,32)) return -1;
        r.tag = b[0]; r.flag = b[1]; r.i = get32(b+4); r.length = get32(b+8); r.code = get32(b+12);
        r.a = get64(b+16); r.b = get64(b+24); memcpy(r.sha,b+32,32); memcpy(r.aux,b+64,16);
        if (apply(j,&r)) return -1;
        memcpy(j->previous,b+96,32); j->map_end += NA_REC;
    }
    return 0;
}
static int check_ref(struct na_job *j, const struct na_ref *b)
{
    uint8_t digest[32];
    if (exact(j,NA_PACK,b->at,j->check,b->len,0)) return -1;
    sha(j->check,b->len,digest);
    return memcmp(digest,b->sha,32) ? 1 : 0;
}
static int verify_cell(struct na_job *j, uint32_t i)
{
    struct rec r = {0}; int check = check_ref(j,&j->cells[i].ref);
    if (check) { if (check > 0) fail_io(j,NA_CORRUPT,0); return -1; }
    r.tag = R_VERIFY; r.i = i; memcpy(r.sha,j->cells[i].ref.sha,32);
    return write_rec(j,&r);
}
static int validate_pack(struct na_job *j)
{
    uint32_t i;
    for (i = 0; i < j->count; ++i) {
        struct na_cell *c = &j->cells[i]; int a, b = 0;
        struct rec r = {0};
        if (cancelled(j)) { fail_io(j,NA_CANCEL,0); return -1; }
        if (!c->ref.len) continue;
        a = check_ref(j,&c->ref);
        if (c->alternate.len) b = check_ref(j,&c->alternate);
        if (a < 0 || b < 0) return -1;
        if (a || b) {
            if (j->sealed || j->exporting) { fail_io(j,NA_CORRUPT,0); return -1; }
            if (!c->damaged) {
                r.tag = R_INVALID; r.i = i;
                if (write_rec(j,&r)) return -1;
            }
        } else if (c->state == NA_ACQUIRED) {
            r.tag = R_VERIFY; r.i = i; memcpy(r.sha,c->ref.sha,32);
            if (write_rec(j,&r)) return -1;
        }
    }
    return 0;
}

enum na_status na_open(struct na_job *j, const struct na_ops *ops, const struct na_policy *p,
                       uint64_t acq, uint64_t session, int create,
                       void *buffer, void *check, uint32_t capacity)
{
    uint64_t msize = 0, out_size = 0;
    uint8_t h[NA_HDR];
    struct rec r = {0};
    int rc;
    memset(j,0,sizeof(*j));
    if (!ops || !ops->identity || !ops->source || !ops->size || !ops->read || !ops->write ||
        !ops->sync || !ops->trim_map || !ops->create_out || !ops->reopen_out || !ops->free_bytes ||
        !buffer || !check || buffer == check || !session || capacity > NA_IO_MAX) return NA_INVALID;
    j->ops = *ops; j->buffer = buffer; j->check = check; j->capacity = capacity;
    if (ops->size(ops->ctx,NA_MAP,&msize) || ops->size(ops->ctx,NA_PACK,&j->pack_size)) return NA_STORAGE;
    if (create) {
        if (!acq || !p || msize || j->pack_size) return NA_INVALID;
        if (ops->identity(ops->ctx,&j->id) || !identity_ok(&j->id)) return NA_IDENTITY;
        j->policy = *p; j->acquisition = acq;
        j->version = p->mode || p->commit ? 2 : 1;
        if (!policy_ok(j)) return NA_INVALID;
    } else {
        if (msize < NA_HDR || exact(j,NA_MAP,0,h,sizeof(h),0) || unpack(j,h)) return NA_CORRUPT;
        if (!bound(j)) return NA_IDENTITY;
    }
    j->count = (uint32_t)((j->id.size - 1) / j->policy.granule + 1);
    j->cells = calloc(j->count,sizeof(*j->cells));
    if (!j->cells) return NA_STORAGE;
    if (j->version == 2 && !(j->batch = malloc((size_t)NA_BATCH * NA_REC))) return NA_STORAGE;
    j->direct = j->policy.mode == NA_MODE_DIRECT;
    if (j->direct) j->pack_end = j->id.size; /* evidence variants append past the payload */
    j->map_end = j->map_durable = NA_HDR;
    if (create) {
        if (!j->direct && ops->size(ops->ctx,NA_OUT,&out_size) != NA_ABSENT) return NA_OUTPUT;
        if (!room(j,NA_HDR + NA_REC)) return j->error;
        header(j,h);
        if (exact(j,NA_MAP,0,h,sizeof(h),1) || flushed(j,NA_MAP)) return j->error;
        memcpy(j->previous,h+352,32);
    } else {
        if (replay(j,msize) || j->pack_size > j->policy.pack_limit ||
            (j->pack_size < j->pack_end && (!j->direct || j->pack_end > j->id.size))) return NA_CORRUPT;
        if (!j->direct) {
            rc = ops->size(ops->ctx,NA_OUT,&out_size);
            if ((!j->exporting && rc != NA_ABSENT) || (j->exporting && rc && rc != NA_ABSENT)) return NA_OUTPUT;
            j->out_size = rc ? 0 : out_size;
        }
        j->map_durable = j->map_end;
        if (j->map_end != msize) {
            rc = ops->trim_map(ops->ctx,j->map_end);
            if (rc) return fail_io(j,NA_STORAGE,rc);
            if (flushed(j,NA_MAP)) return j->error;
        }
        if (j->started && simple(j,R_LOST)) return j->error;
        /* A sealed direct job passed a full readback; Verify re-reads it on request. */
        if (!(j->direct && j->sealed) && validate_pack(j)) return j->error;
    }
    if (!j->sealed) {
        r.tag = R_SESSION; r.a = session;
        if (write_rec(j,&r)) return j->error;
    }
    return settle(j,NA_OK);
}
void na_close(struct na_job *j)
{ free(j->cells); j->cells = NULL; free(j->batch); j->batch = NULL; }

/* Next append position: past real file bytes and every referenced blob. */
static uint64_t tail(const struct na_job *j)
{ return j->pack_size > j->pack_end ? j->pack_size : j->pack_end; }
static int keep(struct na_job *j, uint32_t i, const unsigned char *bytes, uint32_t n)
{
    struct na_cell *c = &j->cells[i];
    struct rec r = {0};
    uint32_t full = span(j,i,1);
    uint64_t at;
    r.tag = R_DATA; r.i = i; r.length = n;
    r.flag = n == full ? D_FULL : D_PREFIX;
    sha(bytes,n,r.sha);
    if (c->ref.len) {
        if (!c->damaged) {
            int check = check_ref(j,&c->ref);
            if (check) { if (check > 0) fail_io(j,NA_CORRUPT,0); return -1; }
            if (memcmp(bytes,j->check,n < c->ref.len ? n : c->ref.len)) r.flag = D_CONFLICT;
            else if (n <= c->ref.len) {
                if (n == full) {
                    r.tag = R_VERIFY;
                    return write_rec(j,&r);
                }
                return 0;
            }
        } else if (n < c->ref.len) r.flag = D_HOLD;
        else if (n == c->ref.len && memcmp(r.sha,c->ref.sha,32)) r.flag = D_CONFLICT;
        else if (n > c->ref.len) {
            uint8_t prior[32]; sha(bytes,c->ref.len,prior);
            if (memcmp(prior,c->ref.sha,32)) r.flag = D_CONFLICT;
        }
    }
    at = j->direct && r.flag <= D_FULL ? off(j,i) : tail(j);
    if (at > j->policy.pack_limit || n > j->policy.pack_limit - at) { fail_io(j,NA_SPACE,0); return -1; }
    r.a = at; j->poisoned = 1;
    if (exact(j,NA_PACK,at,(void *)bytes,n,1) || (!j->batch && flushed(j,NA_PACK))) return -1;
    if (at + n > j->pack_size) j->pack_size = at + n;
    j->poisoned = 0;
    if (write_rec(j,&r)) return -1;
    return r.flag == D_FULL ? verify_cell(j,i) : 0;
}
static enum na_status attempt(struct na_job *j, uint32_t i, uint32_t cells, int audit)
{
    struct rec r = {0};
    struct na_read a;
    uint64_t at = off(j,i);
    uint32_t length = span(j,i,cells), done = 0, k;
    if (cancelled(j)) return NA_CANCEL;
    if (at % j->policy.quantum || (length % j->policy.quantum && at + length != j->id.size)) return NA_INVALID;
    if (!bound(j)) return NA_IDENTITY;
    if (!room(j, length + (uint64_t)(4 + 2*cells)*NA_REC)) return j->error;
    uint64_t t0;
    r.tag = R_TRY; r.i = i; r.flag = (unsigned)audit; r.length = cells; r.a = tail(j);
    if (write_rec(j,&r)) return j->error;
    if (cancelled(j)) return NA_CANCEL; /* intent will be replayed as uncertain */
    t0 = now(j);
    a = j->ops.source(j->ops.ctx,at,j->buffer,length,j->reopen_next || audit);
    t0 = since(j,t0);
    if (!bound(j)) return NA_IDENTITY;
    if ((a.status == NA_READ_OK || a.status == NA_READ_SHORT) && (!a.landed_known || a.landed != at))
        a.status = NA_WRONG_SEEK;
    if (a.status <= NA_READ_SHORT && (a.got > length || a.raw)) a.status = NA_SOURCE_ERROR;
    if (a.status <= NA_READ_SHORT) a.status = !a.got ? NA_EOF : a.got < length ? NA_READ_SHORT : NA_READ_OK;
    r.tag = R_OBS; r.flag = a.status; r.i = i; r.length = a.got; r.code = a.raw;
    r.a = a.landed; r.b = !!a.landed_known;
    if (write_rec(j,&r)) return j->error;
    for (k = i; k < i+cells && done < j->admitted; ++k) {
        uint32_t n = span(j,k,1);
        if (n > j->admitted - done) n = j->admitted - done;
        if (keep(j,k,j->buffer+done,n)) return j->error;
        done += n;
    }
    r.tag = R_DONE; r.flag = 0; r.i = 0; r.length = 0; r.code = 0; r.a = 0; r.b = t0;
    memset(r.sha,0,32);
    if (write_rec(j,&r)) return j->error;
    j->since_commit += done;
    if (j->batch && j->since_commit >= j->policy.commit && commit(j)) return j->error;
    j->reopen_next = a.status != NA_READ_OK;
    notice(j);
    if (a.raw == UINT32_C(0x8001002D) || a.raw == UINT32_C(0x8001003A) ||
        a.raw == UINT32_C(0x80010029) || a.raw == UINT32_C(0x80010009))
        return NA_SOURCE_STOP; /* absent/unmounted/permission: do not sweep the rest */
    return a.status == NA_SOURCE_CANCEL || cancelled(j) ? NA_CANCEL : NA_OK;
}
static enum na_status recover(struct na_job *j, uint32_t budget);
enum na_status na_recover(struct na_job *j, uint32_t budget)
{
    if (!j->cells || j->poisoned) return NA_INVALID;
    return settle(j,recover(j,budget));
}
static enum na_status recover(struct na_job *j, uint32_t budget)
{
    if (!j->cells || j->poisoned || j->started || j->exporting || !budget) return NA_INVALID;
    while (j->verified != j->id.size) {
        uint32_t i, cells, width;
        enum na_status st;
        if (cancelled(j)) return NA_CANCEL;
        if (!budget || j->attempts >= total(j)) return NA_LIMIT;
        if (!j->pass_open) {
            for (i = 0; i < j->count && !eligible(j,i); ++i) {}
            if (i == j->count || j->pass >= j->policy.passes) break;
            if (j->pass_cap && j->pass >= j->pass_cap) return NA_LIMIT;
            if (simple(j,R_PASS)) return j->error;
            if (j->pass > 1) j->reopen_next = 1;
        }
        for (i = j->cursor; i < j->count && !eligible(j,i); ++i) {}
        if (i == j->count) {
            if (simple(j,R_PASS_END)) return j->error;
            continue;
        }
        width = (j->policy.block / j->policy.granule) >> (j->pass - 1);
        if (!width) width = 1;
        for (cells = 1; cells < width && cells < j->count - i && eligible(j,i+cells); ++cells) {}
        st = attempt(j,i,cells,0);
        if (st != NA_OK) return st;
        --budget;
    }
    return j->verified == j->id.size ? NA_OK : NA_PARTIAL;
}
int na_exhausted(const struct na_job *j)
{
    uint32_t i;
    if (!j->cells || j->sealed || j->pass_open || j->started) return 0;
    for (i = 0; i < j->count && !eligible(j,i); ++i) {}
    return i == j->count || j->pass >= j->policy.passes || j->attempts >= total(j);
}
enum na_status na_round(struct na_job *j)
{
    struct rec r = {0};
    uint32_t i;
    if (!j->cells || !j->batch || j->poisoned || j->started || j->pass_open || j->exporting || j->sealed)
        return NA_INVALID;
    for (i = 0; i < j->count; ++i)
        if (j->cells[i].state != NA_VERIFIED && j->cells[i].state != NA_CONFLICT && !j->cells[i].hold) break;
    if (i == j->count) return NA_INVALID; /* nothing a new round could read */
    r.tag = R_ROUND; r.a = (uint64_t)j->rounds + 1;
    if (write_rec(j,&r)) return j->error;
    return settle(j,NA_OK);
}
enum na_status na_audit(struct na_job *j, uint32_t i)
{
    if (!j->cells || j->poisoned || j->started || j->exporting || i >= j->count ||
        j->attempts >= total(j) || j->cells[i].attempts >= per_cell(j) ||
        (j->cells[i].state != NA_VERIFIED && j->cells[i].state != NA_UNCERTAIN) ||
        j->cells[i].damaged || j->cells[i].ref.len != span(j,i,1)) return NA_INVALID;
    return settle(j,attempt(j,i,1,1));
}

static enum na_status readback(struct na_job *j, const uint8_t expected[32])
{
    uint64_t size = 0, pos = 0;
    uint8_t digest[32]; lz_sha256 h;
    if (j->ops.reopen_out(j->ops.ctx) || j->ops.size(j->ops.ctx,NA_OUT,&size) || size != j->id.size)
        return NA_OUTPUT;
    j->out_size = size;
    lz_sha256_init(&h);
    while (pos < size) {
        uint32_t n = size - pos < j->capacity ? (uint32_t)(size - pos) : j->capacity;
        if (cancelled(j)) return NA_CANCEL;
        if (exact(j,NA_OUT,pos,j->check,n,0)) return NA_OUTPUT;
        lz_sha256_update(&h,j->check,n); pos += n; j->visited = pos; notice(j);
    }
    lz_sha256_final(&h,digest);
    return memcmp(digest,expected,32) ? NA_OUTPUT : NA_OK;
}
/* NARM/2 direct: the staged file is the payload. One sequential pass re-reads every
 * byte from the destination, checks each block against the digest recorded when it was
 * acquired, and hashes the whole file: this is the full readback. */
static enum na_status stream(struct na_job *j, uint8_t out[32])
{
    uint64_t pos = 0, size = 0, t0 = now(j);
    uint32_t i;
    lz_sha256 h; lz_md5 m;
    if (j->ops.size(j->ops.ctx,NA_PACK,&size) || size != j->id.size) return NA_OUTPUT;
    lz_sha256_init(&h); lz_md5_init(&m);
    for (i = 0; i < j->count; ++i) {
        const struct na_cell *c = &j->cells[i];
        int k;
        if (cancelled(j)) return NA_CANCEL;
        if (c->state != NA_VERIFIED || c->ref.at != pos || c->ref.len != span(j,i,1)) return NA_CORRUPT;
        k = check_ref(j,&c->ref);
        if (k) return k < 0 ? NA_OUTPUT : NA_CORRUPT;
        lz_sha256_update(&h,j->check,c->ref.len);
        if (j->want_md5) lz_md5_update(&m,j->check,c->ref.len);
        pos += c->ref.len; j->visited = pos; j->out_size = pos; notice(j);
    }
    lz_sha256_final(&h,out);
    if (j->want_md5) lz_md5_final(&m,j->final_md5);
    add64(&j->t_verify,since(j,t0));
    return pos == j->id.size ? NA_OK : NA_CORRUPT;
}
static enum na_status export_direct(struct na_job *j)
{
    struct rec r = {0};
    enum na_status st;
    if (j->verified != j->id.size || j->conflict || j->pack_end != j->id.size) return NA_PARTIAL;
    if (!room(j,2 * NA_REC)) return j->error;
    if (!j->exporting && simple(j,R_EXPORT)) return j->error;
    if (settle(j,NA_OK) != NA_OK || flushed(j,NA_PACK)) return j->error;
    st = stream(j,r.sha);
    if (st != NA_OK) return st;
    if (!bound(j)) return NA_IDENTITY;
    r.tag = R_FINAL; r.a = j->id.size; r.b = j->t_verify;
    if (j->want_md5) memcpy(r.aux,j->final_md5,16);
    if (write_rec(j,&r)) return j->error;
    notice(j); return settle(j,NA_OK);
}
enum na_status na_verify_output(struct na_job *j)
{
    if (!j->cells || !j->sealed || j->poisoned) return NA_PARTIAL;
    if (!bound(j)) return NA_IDENTITY;
    if (j->direct) {
        uint8_t digest[32], md5[16]; enum na_status st;
        memcpy(md5,j->final_md5,16);
        st = stream(j,digest);
        if (st == NA_OK && j->want_md5 && memcmp(md5,j->final_md5,16)) st = NA_OUTPUT;
        return st != NA_OK ? st : memcmp(digest,j->final_sha,32) ? NA_OUTPUT : NA_OK;
    }
    if (validate_pack(j)) return j->error;
    return readback(j,j->final_sha);
}
enum na_status na_export(struct na_job *j)
{
    uint64_t existing = 0, pos = 0;
    uint32_t i;
    int rc;
    lz_sha256 h; struct rec r = {0}; enum na_status st;
    if (!j->cells || j->started || j->poisoned) return NA_INVALID;
    if (j->sealed) return na_verify_output(j);
    if (!bound(j)) return NA_IDENTITY;
    if (j->direct) return export_direct(j);
    if (validate_pack(j)) return j->error;
    if (j->verified != j->id.size || j->conflict) return NA_PARTIAL;
    rc = j->ops.size(j->ops.ctx,NA_OUT,&existing);
    if (rc && rc != NA_ABSENT) return fail_io(j,NA_OUTPUT,rc);
    if (existing > j->id.size || (!rc && !j->exporting)) return NA_OUTPUT;
    if (!room(j,j->id.size - existing + 2*NA_REC)) return j->error;
    if (!j->exporting && simple(j,R_EXPORT)) return j->error;
    if (rc == NA_ABSENT && (rc = j->ops.create_out(j->ops.ctx))) return fail_io(j,NA_OUTPUT,rc);
    lz_sha256_init(&h);
    for (i = 0; i < j->count; ++i) {
        uint32_t n = j->cells[i].ref.len, prefix = existing > pos ?
                     (existing - pos < n ? (uint32_t)(existing - pos) : n) : 0;
        if (cancelled(j)) return NA_CANCEL;
        if (j->cells[i].state != NA_VERIFIED || pos != off(j,i) || check_ref(j,&j->cells[i].ref))
            return NA_CORRUPT;
        if (prefix && (exact(j,NA_OUT,pos,j->buffer,prefix,0) || memcmp(j->check,j->buffer,prefix)))
            return NA_OUTPUT; /* never overwrite a discrepant candidate */
        if (prefix < n && exact(j,NA_OUT,pos+prefix,j->check+prefix,n-prefix,1)) return j->error;
        lz_sha256_update(&h,j->check,n); pos += n; j->visited = pos;
        if (pos > j->out_size) j->out_size = pos;
        notice(j);
    }
    if (pos != j->id.size) return NA_CORRUPT;
    if (flushed(j,NA_OUT)) return j->error;
    lz_sha256_final(&h,r.sha);
    st = readback(j,r.sha);
    if (st != NA_OK) return st;
    if (!bound(j)) return NA_IDENTITY;
    r.tag = R_FINAL; r.a = j->id.size;
    if (write_rec(j,&r)) return j->error;
    notice(j); return NA_OK;
}
void na_snapshot(const struct na_job *j, struct na_progress *p, int map_bins)
{
    uint32_t i;
    static const uint8_t priority[] = {3,2,1,4,5,6};
    memset(p,0,sizeof(*p));
    p->expected = j->id.size; p->verified = j->verified; p->conflict = j->conflict;
    p->current = j->visited; p->pack = j->pack_size; p->map = j->map_end; p->output = j->out_size;
    p->source_io = j->source_io;
    p->dest_read = j->dest_read; p->dest_write = j->dest_write; p->attempts = j->attempts;
    p->pass = j->pass; p->finalized = j->sealed;
    p->reads_ok = j->reads_ok; p->read_errors = j->read_errors; p->retries = j->retries;
    p->retry_recovered = j->retry_recovered; p->commits = j->commits;
    p->uncommitted = j->batch ? j->since_commit : 0;
    p->source_us = j->t_source; p->sync_us = j->t_sync; p->verify_us = j->t_verify;
    if (!j->count || !j->cells) return;
    for (i = 0; i < j->count; ++i) {
        uint32_t n = span(j,i,1);
        switch (j->cells[i].state) {
        case NA_UNREAD: p->unread += n; break;
        case NA_FAILED: p->failed += n; break;
        case NA_UNCERTAIN: case NA_ACQUIRED: p->uncertain += n; break;
        default: break;
        }
    }
    if (!map_bins) return;
    for (i = 0; i < 32; ++i) {
        uint32_t a = (uint32_t)((uint64_t)i*j->count/32), b = (uint32_t)(((uint64_t)i+1)*j->count/32);
        uint8_t s = j->cells[a].state;
        for (; a < b; ++a) if (priority[j->cells[a].state] > priority[s]) s = j->cells[a].state;
        p->sectors[i] = s;
    }
}
const char *na_status_name(enum na_status s)
{
    static const char *const names[] = {"OK","PARTIAL","CANCELLED","LIMIT","CORRUPT","IDENTITY",
                                        "DEST_IO","SYNC_FAILED","NO_SPACE","OUTPUT_INVALID","INVALID","SOURCE_STOP"};
    return (unsigned)s < sizeof(names)/sizeof(*names) ? names[s] : "UNKNOWN";
}
const char *na_read_name(enum na_read_status s)
{
    static const char *const names[] = {"COMPLETE","SHORT","EOF","SEEK_FAILED","WRONG_SEEK",
                                        "READ_FAILED","REOPEN_FAILED","CANCELLED"};
    return (unsigned)s < sizeof(names)/sizeof(*names) ? names[s] : "UNKNOWN";
}
