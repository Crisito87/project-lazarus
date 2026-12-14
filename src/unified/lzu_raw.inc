/* Preserve RAW (no key needed) and Create ISO from RAW. Included by lzu.c (shares its helpers and state).
 *
 * Job folder  <dest>/LAZARUS/RAW/<TITLE|unknown>-<REV|unknown>-<sectors>/
 *   RAW.LZW      identity, written once (exclusive create): capacity, part size, title, revision and the
 *                SHA-256 of a few fixed sectors, so a different disc is refused on resume
 *   RAW.MAP      append-only journal of 64-byte records with CRC-32: sector ranges (READ / FAILED /
 *                UNCERTAIN / UNREAD) and the SHA-256 of every fully read 1 MiB block. The newest record wins.
 *   image.raw.NNN[.incomplete]  1 GiB parts at their natural offsets; the suffix goes away only when every
 *                sector of the part is READ. Sectors that are not READ are stored as zeros (FAT32 has no
 *                sparse files): RAW.MAP is the only authority on what is data.
 *   MANIFEST.TXT state INCOMPLETE / COMPLETE / VERIFIED, counts, unrecovered ranges, affected files
 * Order of durability: part data first (fsync), then the journal records (fsync). A record can never say
 * READ for bytes that are not on the destination; a crash loses at most the last 64 blocks of progress.
 * D-038: a healthy disc takes one read, one write and the mandatory readback. Retry splitting and the
 * confirming second read start only on a failed read (or when the owner turns the second read on). */

#define LZW_UNIT 32u                     /* sectors per drive read */
#define LZW_BLK 512u                     /* sectors per hashed block: 1 MiB */
#define LZW_REC 64u
#define LZW_HDR 512u
#define LZW_NSAMP 6u
#define LZW_PEND 128u
#ifdef LZ_LAZARUS_HOST
#define LZW_CKPT (getenv("LZ_SIM_RAW_CKPT") ? (unsigned)atoi(getenv("LZ_SIM_RAW_CKPT")) : 64u)
#else
#define LZW_CKPT 64u                     /* blocks between checkpoints */
#endif
#define LZW_SKIP 8u                      /* consecutive single-sector failures before the rest of a run is left */
#define LZW_PART_PS3 (UINT64_C(1) << 30)
#define LZW_RESERVE_HDD (UINT64_C(1) << 30)
enum { LZW_UNREAD, LZW_READ, LZW_FAILED, LZW_UNCERTAIN };
enum { LZW_RS_NONE, LZW_RS_INCOMPLETE, LZW_RS_COMPLETE, LZW_RS_VERIFIED };
static const uint32_t lzw_samp_lba[LZW_NSAMP] = {0,16,17,32,64,1024};

struct lzw_pr { uint8_t kind, st; uint32_t count; uint64_t lba; uint8_t sha[32]; };
static struct {
    int open, ro, damaged;
    char dir[160], id[64], title[16], rev[16];
    uint64_t sectors, part_bytes, psec, nblocks, mend, cnt[4], psize_cur, hash_late;
    unsigned nparts, npend;
    uint32_t mask;
    uint8_t samp[LZW_NSAMP][32];
    uint8_t *map, *hash, *hashed, *pinc;
    uint32_t *pdone;
    int mfd, pfd, rfd; unsigned pidx, ridx; int rfd_open;
    struct lzw_pr pend[LZW_PEND];
    char fp[65];
} W;
static uint8_t lzw_cbuf[LZW_UNIT * LZB_SECTOR] __attribute__((aligned(128)));
static uint8_t lzw_one[LZB_SECTOR] __attribute__((aligned(128)));

/* ---------- small pieces ---------- */
static uint32_t lzw_crc(const uint8_t *p, size_t n)
{
    uint32_t c = ~UINT32_C(0); unsigned k;
    while (n--) { c ^= *p++; for (k = 0; k < 8; ++k) c = c & 1 ? (c >> 1) ^ UINT32_C(0xEDB88320) : c >> 1; }
    return ~c;
}
static void p32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void p64(uint8_t *p, uint64_t v) { p32(p,(uint32_t)(v >> 32)); p32(p + 4,(uint32_t)v); }
static int rd_full(int fd, uint64_t at, void *buf, size_t n)
{
    size_t got = 0; u64 x = 0;
    if (seek_to(fd,at)) return -1;
    while (got < n && !sysLv2FsRead(fd,(char *)buf + got,n - got,&x) && x) got += (size_t)x;
    return got == n ? 0 : -1;
}
static unsigned lzw_get(uint64_t s) { return (W.map[s >> 2] >> ((s & 3) * 2)) & 3u; }
static void lzw_put(uint64_t s, unsigned st)
{
    unsigned o = lzw_get(s), sh = (unsigned)(s & 3) * 2; unsigned p;
    if (o == st) return;
    W.map[s >> 2] = (uint8_t)((W.map[s >> 2] & ~(3u << sh)) | (st << sh));
    --W.cnt[o]; ++W.cnt[st];
    p = (unsigned)(s / W.psec);
    if (o == LZW_READ) --W.pdone[p];
    if (st == LZW_READ) ++W.pdone[p];
}
static void lzw_free(void)
{
    if (W.mfd >= 0 && W.open) sysLv2FsClose(W.mfd);
    if (W.pfd >= 0) sysLv2FsClose(W.pfd);
    if (W.rfd_open) sysLv2FsClose(W.rfd);
    free(W.map); free(W.hash); free(W.hashed); free(W.pinc); free(W.pdone);
    memset(&W,0,sizeof(W)); W.mfd = W.pfd = W.rfd = -1;
}
static uint64_t lzw_psize(unsigned i)
{ uint64_t off = (uint64_t)i * W.part_bytes, tot = W.sectors * LZB_SECTOR; return tot - off < W.part_bytes ? tot - off : W.part_bytes; }
static int lzw_pcomplete(unsigned i) { return W.pdone[i] == lzw_psize(i) / LZB_SECTOR; }
static void lzw_ppath(unsigned i, int inc, char *o, size_t n) { snprintf(o,n,"%s/image.raw.%03u%s",W.dir,i,inc ? ".incomplete" : ""); }
static uint64_t lzw_part_part_bytes(void)
{
#ifdef LZ_LAZARUS_HOST
    const char *e = getenv("LZ_SIM_RAW_PART"); uint64_t v = e ? strtoull(e,NULL,10) : 0;
    return v && !(v % (LZW_BLK * (uint64_t)LZB_SECTOR)) ? v : LZW_PART_PS3;
#else
    return LZW_PART_PS3;
#endif
}

/* ---------- header and journal ---------- */
static void lzw_hdr_pack(uint8_t *h)
{
    unsigned i; memset(h,0,LZW_HDR);
    memcpy(h,"LZRAW/1\n",8); p64(h + 8,W.sectors); p64(h + 16,W.part_bytes); p32(h + 24,W.mask); p32(h + 28,LZW_NSAMP);
    memcpy(h + 32,W.title,16); memcpy(h + 48,W.rev,16);
    for (i = 0; i < LZW_NSAMP; ++i) { p32(h + 64 + i * 36,lzw_samp_lba[i]); memcpy(h + 68 + i * 36,W.samp[i],32); }
    p32(h + LZW_HDR - 4,lzw_crc(h,LZW_HDR - 4));
}
static int lzw_hdr_unpack(const uint8_t *h)
{
    unsigned i;
    if (memcmp(h,"LZRAW/1\n",8) || g32(h + LZW_HDR - 4) != lzw_crc(h,LZW_HDR - 4) || g32(h + 28) != LZW_NSAMP) return -1;
    W.sectors = g64(h + 8); W.part_bytes = g64(h + 16); W.mask = g32(h + 24);
    if (!W.sectors || !W.part_bytes || W.part_bytes % (LZW_BLK * (uint64_t)LZB_SECTOR) || W.sectors > (UINT64_C(1) << 36)) return -1;
    memcpy(W.title,h + 32,16); memcpy(W.rev,h + 48,16); W.title[15] = W.rev[15] = 0;
    for (i = 0; i < LZW_NSAMP; ++i) { if (g32(h + 64 + i * 36) != lzw_samp_lba[i]) return -1; memcpy(W.samp[i],h + 68 + i * 36,32); }
    return 0;
}
static int lzw_alloc(void)
{
    W.psec = W.part_bytes / LZB_SECTOR;
    W.nblocks = (W.sectors + LZW_BLK - 1) / LZW_BLK;
    W.nparts = (unsigned)((W.sectors * LZB_SECTOR + W.part_bytes - 1) / W.part_bytes);
    W.map = calloc((size_t)(W.sectors + 3) / 4,1); W.hash = calloc((size_t)W.nblocks,32);
    W.hashed = calloc((size_t)(W.nblocks + 7) / 8,1); W.pinc = calloc(W.nparts,1); W.pdone = calloc(W.nparts,sizeof(uint32_t));
    if (!W.map || !W.hash || !W.hashed || !W.pinc || !W.pdone) return -1;
    W.cnt[LZW_UNREAD] = W.sectors;
    return 0;
}
static void lzw_apply(const struct lzw_pr *r)
{
    if (r->kind == 1) { uint64_t s; for (s = r->lba; s < r->lba + r->count; ++s) lzw_put(s,r->st); }
    else { memcpy(W.hash + (r->lba / LZW_BLK) * 32,r->sha,32); W.hashed[(r->lba / LZW_BLK) >> 3] |= (uint8_t)(1u << ((r->lba / LZW_BLK) & 7)); }
}
static void lzw_ser(const struct lzw_pr *r, uint8_t *o)
{
    memset(o,0,LZW_REC); o[0] = r->kind; o[1] = r->st; p32(o + 4,r->count); p64(o + 8,r->lba); memcpy(o + 16,r->sha,32);
    p32(o + 60,lzw_crc(o,60));
}
static int lzw_parse(const uint8_t *o, struct lzw_pr *r)
{
    if (g32(o + 60) != lzw_crc(o,60)) return -1;
    r->kind = o[0]; r->st = o[1]; r->count = g32(o + 4); r->lba = g64(o + 8); memcpy(r->sha,o + 16,32);
    if (r->kind == 1) return r->st > 3 || !r->count || r->lba >= W.sectors || r->count > W.sectors - r->lba ? -2 : 0;
    if (r->kind == 2) return r->lba % LZW_BLK || r->lba / LZW_BLK >= W.nblocks ? -2 : 0;
    return -2;
}
/* 0 ok, -2 corrupt (a bad record with valid records after it), -1 unreadable */
static int lzw_replay(void)
{
    char p[200]; sysFSStat st; uint64_t at = 0, size; uint8_t rec[LZW_REC]; struct lzw_pr r; int rc;
    snprintf(p,sizeof(p),"%s/RAW.MAP",W.dir);
    if (sysLv2FsStat(p,&st)) return -1;
    size = st.st_size;
    while (at + LZW_REC <= size) {
        if (rd_full(W.mfd,at,rec,LZW_REC)) return -1;
        rc = lzw_parse(rec,&r);
        if (rc == -2 && g32(rec + 60) == lzw_crc(rec,60)) return -2;   /* valid CRC, impossible content */
        if (rc) break;
        lzw_apply(&r); at += LZW_REC;
    }
    if (at < size) {   /* a torn last record is normal after a power cut; anything valid after it is not */
        if (at + 2 * LZW_REC <= size && !rd_full(W.mfd,at + LZW_REC,rec,LZW_REC) && !lzw_parse(rec,&r)) return -2;
        if (!W.ro) sysLv2FsFtruncate(W.mfd,at);
    }
    W.mend = at;
    return 0;
}
static int lzw_flush(void)
{
    unsigned i; uint8_t out[LZW_PEND * LZW_REC];
    if (W.pfd >= 0 && sysLv2FsFsync(W.pfd)) return -1;
    for (i = 0; i < W.npend; ++i) lzw_ser(&W.pend[i],out + (size_t)i * LZW_REC);
    if (W.npend && jr_write(W.mfd,W.mend,out,(size_t)W.npend * LZW_REC)) return -1;
    if (sysLv2FsFsync(W.mfd)) return -1;
    W.mend += (uint64_t)W.npend * LZW_REC; W.npend = 0;
    return 0;
}
static int lzw_queue(uint8_t kind, uint8_t st, uint64_t lba, uint32_t count, const uint8_t *sha)
{
    struct lzw_pr *r;
    if (kind == 1 && W.npend && W.pend[W.npend - 1].kind == 1 && W.pend[W.npend - 1].st == st &&
        W.pend[W.npend - 1].lba + W.pend[W.npend - 1].count == lba) { W.pend[W.npend - 1].count += count; return 0; }
    if (W.npend == LZW_PEND && lzw_flush()) return -1;
    r = &W.pend[W.npend++]; memset(r,0,sizeof(*r)); r->kind = kind; r->st = st; r->lba = lba; r->count = count;
    if (sha) memcpy(r->sha,sha,32);
    return 0;
}
static int lzw_set_range(uint64_t lba, uint32_t count, unsigned st)
{
    uint64_t s; for (s = lba; s < lba + count; ++s) lzw_put(s,st);
    return lzw_queue(1,(uint8_t)st,lba,count,NULL);
}

/* ---------- opening, identity, parts ---------- */
static int lzw_part_names(int fix)
{   /* the suffix must follow the map: .incomplete until every sector of the part is READ */
    unsigned i; char a[200], b[200]; sysFSStat st;
    for (i = 0; i < W.nparts; ++i) {
        int hf, hi, c = lzw_pcomplete(i);
        lzw_ppath(i,0,a,sizeof(a)); lzw_ppath(i,1,b,sizeof(b));
        hf = !sysLv2FsStat(a,&st); hi = !sysLv2FsStat(b,&st);
        if (hf && hi) return -1;
        W.pinc[i] = (uint8_t)(hi || (!hf && !c));
        if (fix && !W.ro) {
            if (c && hi) { if (sysLv2FsRename(b,a)) return -1; W.pinc[i] = 0; }
            else if (!c && hf) { if (sysLv2FsRename(a,b)) return -1; W.pinc[i] = 1; }
        }
    }
    return 0;
}
/* Sectors the map calls READ must be on the destination: anything beyond the part file's end goes back to UNREAD. */
static int lzw_reconcile(void)
{
    unsigned i; char a[200]; sysFSStat st; int have;
    for (i = 0; i < W.nparts; ++i) {
        uint64_t first = (uint64_t)i * W.psec, last = first + lzw_psize(i) / LZB_SECTOR, s, size = 0, keep, run = 0, from = 0;
        lzw_ppath(i,W.pinc[i],a,sizeof(a));
        have = !sysLv2FsStat(a,&st); if (have) size = st.st_size;
        keep = first + size / LZB_SECTOR;
        for (s = keep < last ? keep : last; s <= last; ++s) {
            int bad = s < last && lzw_get(s) == LZW_READ;
            if (bad) { if (!run++) from = s; }
            else if (run) {
                if (W.ro) { for (; run; --run) lzw_put(from + run - 1,LZW_UNREAD); W.damaged = 1; }
                else { if (lzw_set_range(from,(uint32_t)run,LZW_UNREAD)) return -1; run = 0; W.damaged = 1; }
            }
        }
    }
    return W.ro ? 0 : lzw_flush();
}
static void lzw_name(const char *t, const char *r, uint64_t sectors, char *o, size_t n)
{
    char rv[16]; size_t i, k = 0;
    for (i = 0; r && r[i] && k < sizeof(rv) - 1; ++i) if (r[i] != '.') rv[k++] = r[i];
    rv[k] = 0;
    snprintf(o,n,"%s-%s-%llu",t && t[0] ? t : "unknown",rv[0] ? rv : "unknown",(unsigned long long)sectors);
}
/* Opens an existing job folder, or creates one when `create` (identity from W.title/rev/samp/sectors). */
static int lzw_open_dir(const char *dir, int create, int ro)
{
    char p[200]; uint8_t h[LZW_HDR]; int hfd; sysFSStat st; int rc;
    W.ro = ro; snprintf(W.dir,sizeof(W.dir),"%s",dir); W.mfd = W.pfd = W.rfd = -1;
    snprintf(p,sizeof(p),"%s/RAW.LZW",dir);
    if (create) {
        lzw_hdr_pack(h);
        if (sysLv2FsOpen(p,SYS_O_WRONLY | SYS_O_CREAT | SYS_O_EXCL,&hfd,0600,NULL,0)) return -1;
        if (jr_write(hfd,0,h,LZW_HDR) || sysLv2FsFsync(hfd)) { sysLv2FsClose(hfd); return -1; }
        sysLv2FsClose(hfd);
    } else {
        if (sysLv2FsStat(p,&st) || st.st_size != LZW_HDR || sysLv2FsOpen(p,SYS_O_RDONLY,&hfd,0,NULL,0)) return -1;
        rc = rd_full(hfd,0,h,LZW_HDR); sysLv2FsClose(hfd);
        if (rc || lzw_hdr_unpack(h)) return -1;
    }
    if (lzw_alloc()) return -1;
    snprintf(p,sizeof(p),"%s/RAW.MAP",dir);
    if (sysLv2FsOpen(p,ro ? SYS_O_RDONLY : SYS_O_RDWR | SYS_O_CREAT,&W.mfd,0600,NULL,0)) return -1;
    W.open = 1;
    if ((rc = lzw_replay())) return rc;
    if (lzw_part_names(1)) return -1;
    return lzw_reconcile();
}

/* ---------- reading the preserved parts ---------- */
static int lzw_rawread(uint64_t off, void *buf, size_t n)
{
    uint8_t *o = buf;
    while (n) {
        unsigned i = (unsigned)(off / W.part_bytes); uint64_t in = off - (uint64_t)i * W.part_bytes, take = lzw_psize(i) - in;
        char p[200];
        if (i >= W.nparts || in >= lzw_psize(i)) return -1;
        if (take > n) take = n;
        if (!W.rfd_open || W.ridx != i) {
            if (W.rfd_open) sysLv2FsClose(W.rfd);
            W.rfd_open = 0; lzw_ppath(i,W.pinc[i],p,sizeof(p));
            if (sysLv2FsOpen(p,SYS_O_RDONLY,&W.rfd,0,NULL,0)) return -1;
            W.rfd_open = 1; W.ridx = i;
        }
        if (rd_full(W.rfd,in,o,(size_t)take)) return -1;
        o += take; off += take; n -= (size_t)take;
    }
    return 0;
}
/* Source for the key search and the decrypt: only sectors the map calls READ are ever returned. */
static int lzw_src_read(uint64_t lba, uint32_t n, uint8_t *buf)
{
    uint32_t i;
    if (!W.open || lba + n > W.sectors) return -1;
    for (i = 0; i < n; ++i) if (lzw_get(lba + i) != LZW_READ) return -1;
    return lzw_rawread(lba * LZB_SECTOR,buf,(size_t)n * LZB_SECTOR);
}
/* 0 equal, 1 differs, 2 no hash recorded for the block. Only a fully READ block has a meaningful hash. */
static int lzw_block_check(uint64_t b, const uint8_t *data, size_t n)
{
    uint8_t d[32]; lz_sha256 h;
    if (!(W.hashed[b >> 3] & (1u << (b & 7)))) return 2;
    lz_sha256_init(&h); lz_sha256_update(&h,data,n); lz_sha256_final(&h,d);
    return memcmp(d,W.hash + b * 32,32) ? 1 : 0;
}

/* 1 when decrypt block b (in blk) differs from the hash taken at acquisition. A final block shorter than the
 * preserved block (the ISO volume ends before the disc capacity) cannot be compared and passes. */
static int lzw_block_bad(uint64_t b, size_t bytes)
{
    uint64_t base = b * LZW_BLK;
    size_t full = (size_t)(W.sectors - base < LZW_BLK ? W.sectors - base : LZW_BLK) * LZB_SECTOR;
    return bytes == full && lzw_block_check(b,blk,bytes) != 0;
}

/* ---------- Preserve RAW ---------- */
static void lzw_totals(void)
{
    unsigned i, d = 0;
    for (i = 0; i < W.nparts; ++i) d += lzw_pcomplete(i);
    S->raw_sectors = W.sectors; S->raw_read = W.cnt[LZW_READ]; S->raw_failed = W.cnt[LZW_FAILED];
    S->raw_uncertain = W.cnt[LZW_UNCERTAIN]; S->raw_unread = W.cnt[LZW_UNREAD];
    S->raw_parts = W.nparts; S->raw_parts_done = d;
    S->total = W.sectors * LZB_SECTOR; S->verified = W.cnt[LZW_READ] * LZB_SECTOR;
    S->raw_state = W.cnt[LZW_READ] == W.sectors ? (S->raw_readback == 1 ? LZW_RS_VERIFIED : LZW_RS_COMPLETE) : LZW_RS_INCOMPLETE;
}
static int lzw_nap(unsigned ms)
{   /* backoff in 20 ms slices so cancel is prompt; 1 when stopped */
    unsigned t;
    for (t = 0; t < ms; t += 20) { if (stopped()) return 1; sysUsleep(20000); }
    return stopped();
}
/* One run of at most 32 sectors. Healthy disc: the first read succeeds and nothing else happens (D-038). */
static int lzw_run(uint64_t lba, uint32_t n, uint8_t *out, uint8_t *rs, int confirm)
{
    unsigned a, k; uint32_t consec = 0;
    for (a = 0; a < 4; ++a) {
        if (a) { ++S->raw_retries; if (lzw_nap(20u << a)) return 1; }
        if (!lzb_read(lba,n,out)) {
            int second = confirm ? !lzb_read(lba,n,lzw_cbuf) : 1;   /* optional, off by default: no cost when off */
            for (k = 0; k < n; ++k)
                rs[k] = confirm && (!second || memcmp(out + (size_t)k * LZB_SECTOR,lzw_cbuf + (size_t)k * LZB_SECTOR,LZB_SECTOR))
                        ? LZW_UNCERTAIN : LZW_READ;
            return 0;
        }
        ++S->raw_errors;
        if (stopped()) return 1;
    }
    if (n == 1) { rs[0] = LZW_FAILED; memset(out,0,LZB_SECTOR); return 0; }
    for (k = 0; k < n; ++k) {   /* the run failed as a whole: isolate what can be read, sector by sector */
        uint8_t *o = out + (size_t)k * LZB_SECTOR; int ok = 0;
        if (consec >= LZW_SKIP) { rs[k] = LZW_FAILED; memset(o,0,LZB_SECTOR); continue; }
        for (a = 0; a < 2 && !ok; ++a) {
            if (a) { ++S->raw_retries; if (lzw_nap(20)) return 1; }
            if (!lzb_read(lba + k,1,lzw_one)) ok = 1; else { ++S->raw_errors; if (stopped()) return 1; }
        }
        if (ok) {
            memcpy(o,lzw_one,LZB_SECTOR); consec = 0;
            rs[k] = confirm && (lzb_read(lba + k,1,lzw_cbuf) || memcmp(lzw_one,lzw_cbuf,LZB_SECTOR)) ? LZW_UNCERTAIN : LZW_READ;
        } else { rs[k] = LZW_FAILED; memset(o,0,LZB_SECTOR); ++consec; }
    }
    return 0;
}
static int lzw_open_part_w(unsigned i)
{
    char p[200]; sysFSStat st;
    if (W.pfd >= 0 && W.pidx == i) return 0;
    if (W.pfd >= 0) { if (sysLv2FsFsync(W.pfd)) return -1; sysLv2FsClose(W.pfd); W.pfd = -1; }
    lzw_ppath(i,1,p,sizeof(p));
    if (sysLv2FsOpen(p,SYS_O_RDWR | SYS_O_CREAT,&W.pfd,0600,NULL,0)) { W.pfd = -1; return -1; }
    W.pidx = i; W.pinc[i] = 1;
    W.psize_cur = !sysLv2FsStat(p,&st) ? (uint64_t)st.st_size : 0;
    return 0;
}
static int lzw_ckpt(void)
{
    int rc = lzw_flush();
    if (rc) return rc;
    {   unsigned i;   /* a part whose sectors are all READ loses its .incomplete suffix (closed first) */
        for (i = 0; i < W.nparts; ++i)
            if (lzw_pcomplete(i) == !W.pinc[i]) continue;
            else {
                char a[200], b[200];
                if (W.pfd >= 0 && W.pidx == i) { sysLv2FsClose(W.pfd); W.pfd = -1; }
                if (W.rfd_open && W.ridx == i) { sysLv2FsClose(W.rfd); W.rfd_open = 0; }
                lzw_ppath(i,0,a,sizeof(a)); lzw_ppath(i,1,b,sizeof(b));
                if (lzw_pcomplete(i) ? sysLv2FsRename(b,a) : sysLv2FsRename(a,b)) return -1;
                W.pinc[i] = !lzw_pcomplete(i);
            }
    }
    return 0;
}
/* 0 done, 1 cancelled, -1 destination error */
static int lzw_block(uint64_t b, int confirm)
{
    uint64_t base = b * LZW_BLK; uint32_t n = (uint32_t)(W.sectors - base < LZW_BLK ? W.sectors - base : LZW_BLK), i, j;
    unsigned part = (unsigned)(base / W.psec); uint64_t off = (base - (uint64_t)part * W.psec) * LZB_SECTOR;
    size_t bytes = (size_t)n * LZB_SECTOR; uint8_t rs[LZW_BLK]; int any_read = 0, all, changed = 0;
    for (i = 0; i < n; ++i) { rs[i] = (uint8_t)lzw_get(base + i); if (rs[i] == LZW_READ) any_read = 1; }
    if (any_read) {   /* resume / selective retry: keep what is already on the destination */
        if (lzw_rawread(base * LZB_SECTOR,blk,bytes))
            for (i = 0; i < n; ++i) if (rs[i] == LZW_READ) rs[i] = LZW_UNREAD;
    } else memset(blk,0,bytes);
    for (i = 0; i < n; ) {
        if (rs[i] == LZW_READ) { ++i; continue; }
        for (j = i; j < n && j - i < LZW_UNIT && rs[j] != LZW_READ; ++j) {}
        if (stopped()) return 1;
        {   uint8_t out[LZW_UNIT]; uint32_t k; int64_t t = now();
            if (lzw_run(base + i,j - i,blk + (size_t)i * LZB_SECTOR,out,confirm)) return 1;
            S->raw_us += (uint64_t)(now() - t);
            for (k = 0; k < j - i; ++k) { rs[i + k] = out[k]; if (out[k] == LZW_READ) S->raw_session += LZB_SECTOR; }
        }
        i = j;
    }
    for (i = 0, all = 1; i < n; ++i) { if (rs[i] != (uint8_t)lzw_get(base + i)) changed = 1; if (rs[i] != LZW_READ) all = 0; }
    if (!changed) return 0;
    if (lzw_open_part_w(part)) return -1;
    while (W.psize_cur < off) {   /* never seek past the end: pad with zeros like the staged-file writer */
        size_t w = off - W.psize_cur < sizeof(zeros) ? (size_t)(off - W.psize_cur) : sizeof(zeros);
        if (jr_write(W.pfd,W.psize_cur,zeros,w)) return -1;
        W.psize_cur += w;
    }
    if (jr_write(W.pfd,off,blk,bytes)) return -1;
    if (off + bytes > W.psize_cur) W.psize_cur = off + bytes;
    if (all) {   /* the hash goes into the journal before the READ ranges that make it count */
        uint8_t d[32]; lz_sha256 h;
        lz_sha256_init(&h); lz_sha256_update(&h,blk,bytes); lz_sha256_final(&h,d);
        if (lzw_queue(2,0,base,0,d)) return -1;
        { struct lzw_pr r = {2,0,0,base,{0}}; memcpy(r.sha,d,32); lzw_apply(&r); }
    }
    {   uint8_t ch[LZW_BLK];
        for (i = 0; i < n; ++i) ch[i] = rs[i] != (uint8_t)lzw_get(base + i);
        for (i = 0; i < n; ) {
            if (!ch[i]) { ++i; continue; }
            for (j = i; j < n && ch[j] && rs[j] == rs[i]; ++j) {}
            if (lzw_set_range(base + i,j - i,rs[i])) return -1;
            i = j;
        }
    }
    return 0;
}
/* Reads every part back and compares each 1 MiB block with the hash taken when it was acquired.
 * 1 equal, 2 differs (first bad block named), 3 not finished (cancelled / a part unreadable). */
static int lzw_verify(void)
{
    uint64_t b; int64_t t0 = now(); unsigned bad = 0;
    S->phase = LZU_P_RAW_VERIFY; S->verified = 0; sink(1);
    W.hash_late = 0;
    for (b = 0; b < W.nblocks; ++b) {
        uint32_t n = (uint32_t)(W.sectors - b * LZW_BLK < LZW_BLK ? W.sectors - b * LZW_BLK : LZW_BLK);
        size_t bytes = (size_t)n * LZB_SECTOR; int c;
        if (stopped()) return 3;
        if (lzw_rawread(b * LZW_BLK * LZB_SECTOR,blk,bytes)) { S->raw_bad_part = (unsigned)(b * LZW_BLK / W.psec); return 3; }
        c = lzw_block_check(b,blk,bytes);
        if (c == 2) ++W.hash_late;
        else if (c == 1) {
            S->raw_bad_part = (unsigned)(b * LZW_BLK / W.psec);
            lzw_set_range(b * LZW_BLK,n,LZW_UNREAD);   /* read again on the next Preserve RAW */
            ++bad;
        }
        S->verified = (b + 1) * LZW_BLK * (uint64_t)LZB_SECTOR; sink(0);
    }
    S->phase_us[LZU_P_RAW_VERIFY] += (uint64_t)(now() - t0);
    if (bad) { lzw_ckpt(); return 2; }
    return 1;
}
static void lzw_fingerprint(void)
{   /* SHA-256 of the block hashes: a cheap identity of the preserved content, no extra pass over the data */
    lz_sha256 h; uint8_t d[32];
    lz_sha256_init(&h); lz_sha256_update(&h,W.hash,(size_t)W.nblocks * 32); lz_sha256_final(&h,d);
    hex(d,32,W.fp);
}
/* Ranges still not READ, and the files of the volume they touch (when the volume structure itself is readable). */
static void emit_raw_holes(struct wr *w)
{
    uint64_t s = 0, shown = 0, runs = 0; unsigned st;
    static const char *const nm[] = {"UNREAD","READ","FAILED","UNCERTAIN"};
    while (s < W.sectors) {
        uint64_t e;
        if ((s & 3) == 0 && s + 4 <= W.sectors && W.map[s >> 2] == 0x55) { s += 4; continue; }
        st = lzw_get(s);
        if (st == LZW_READ) { ++s; continue; }
        for (e = s; e < W.sectors && lzw_get(e) == st; ++e) {}
        ++runs;
        if (shown < 64) { wr_printf(w,"range state=%s lba=%llu sectors=%llu\n",nm[st],(unsigned long long)s,(unsigned long long)(e - s)); ++shown; }
        s = e;
    }
    if (runs > shown) wr_printf(w,"ranges_not_listed=%llu\n",(unsigned long long)(runs - shown));
}
static void emit_raw_affected(struct wr *w)
{
    struct lzi_image I = {.fd = -1, .fd_part = -1}; struct lzi_file *T = NULL; uint32_t n = 0, i, shown = 0, hit = 0;
    int was = lzw_active;
    lzw_active = 1;
    if (!(T = calloc(ISO_MAX,sizeof(*T))) || lzi_open_source(&I,"preserved raw",W.sectors * LZB_SECTOR,raw_src,NULL) ||
        lzi_tree(&I,T,ISO_MAX,&n)) {
        wr_printf(w,"affected_files=UNKNOWN (the volume structure is among the unrecovered sectors)\n");
    } else {
        for (i = 0; i < n; ++i) {
            unsigned x; int bad = 0;
            if (T[i].dir) continue;
            for (x = 0; x < T[i].extents && !bad; ++x) {
                uint64_t a = T[i].lba[x], e = a + ((uint64_t)T[i].len[x] + LZB_SECTOR - 1) / LZB_SECTOR, s;
                for (s = a; s < e && s < W.sectors; ++s) if (lzw_get(s) != LZW_READ) { bad = 1; break; }
            }
            if (!bad) continue;
            ++hit;
            if (shown < 200) { wr_printf(w,"affected_file=%s\n",rs(T[i].path)); ++shown; }
        }
        wr_printf(w,"affected_files=%u\n",hit);
    }
    lzi_close(&I); free(T); lzw_active = was;
}
static const char *lzw_state_name(int s)
{ return s == LZW_RS_VERIFIED ? "VERIFIED" : s == LZW_RS_COMPLETE ? "COMPLETE_NOT_VERIFIED" : s == LZW_RS_INCOMPLETE ? "INCOMPLETE" : "NONE"; }
static void emit_raw_manifest(struct wr *w)
{
    wr_printf(w,"LAZARUS RAW MANIFEST/1\nid=%s title=%s revision=%s\n",W.id,W.title[0] ? W.title : "unknown",W.rev[0] ? W.rev : "unknown");
    wr_printf(w,"state=%s representation=raw_on_disc_sectors_2048\n",lzw_state_name(S->raw_state));
    wr_printf(w,"sectors=%llu bytes=%llu part_bytes=%llu parts=%u parts_complete=%u\n",(unsigned long long)W.sectors,
              (unsigned long long)(W.sectors * LZB_SECTOR),(unsigned long long)W.part_bytes,W.nparts,S->raw_parts_done);
    wr_printf(w,"read=%llu failed=%llu uncertain=%llu unread=%llu\n",(unsigned long long)W.cnt[LZW_READ],
              (unsigned long long)W.cnt[LZW_FAILED],(unsigned long long)W.cnt[LZW_UNCERTAIN],(unsigned long long)W.cnt[LZW_UNREAD]);
    wr_printf(w,"block_hashes=%u/%llu readback=%s",S->raw_hash_blocks,(unsigned long long)W.nblocks,
              S->raw_readback == 1 ? "EQUAL" : S->raw_readback == 2 ? "DIFFERS" : S->raw_readback == 3 ? "NOT_FINISHED" : "NOT_RUN");
    if (S->raw_readback == 1) { lzw_fingerprint(); wr_printf(w," block_hash_fingerprint_sha256=%s",W.fp); }
    if (S->raw_readback == 2) wr_printf(w," first_differing_part=%u",S->raw_bad_part);
    wr_printf(w,"\nsecond_read_confirmation=%s\n",S->raw_confirm ? "ON" : "OFF");
    wr_printf(w,"zero_placeholders=YES (sectors that are not READ are zeros; RAW.MAP is the only authority)\n");
    wr_printf(w,"reference=NOT_TESTED playability=UNTESTED decrypted=NO\n");
    if (W.cnt[LZW_READ] != W.sectors) { emit_raw_holes(w); emit_raw_affected(w); }
}
static void emit_raw_report(struct wr *w)
{
    wr_printf(w,"LAZARUS UNIFIED REPORT/1\naction=PRESERVE_RAW outcome=%s raw_state=%s\n",lzu_outcome_name(S->outcome),lzw_state_name(S->raw_state));
    wr_printf(w,"destination=%s job=%s source=raw_sectors_no_key\n",dest,S->raw_dir);
    wr_printf(w,"sectors total=%llu read=%llu failed=%llu uncertain=%llu unread=%llu parts=%u complete=%u\n",
              (unsigned long long)S->raw_sectors,(unsigned long long)S->raw_read,(unsigned long long)S->raw_failed,
              (unsigned long long)S->raw_uncertain,(unsigned long long)S->raw_unread,S->raw_parts,S->raw_parts_done);
    wr_printf(w,"reads_this_session_ok_bytes=%llu errors=%llu retries=%llu source_us=%llu elapsed_us=%llu\n",
              (unsigned long long)S->raw_session,(unsigned long long)S->raw_errors,(unsigned long long)S->raw_retries,
              (unsigned long long)S->raw_us,(unsigned long long)S->elapsed_us);
    wr_printf(w,"readback=%s block_hashes=%u/%u resumed=%s second_read_confirmation=%s\n",
              S->raw_readback == 1 ? "EQUAL" : S->raw_readback == 2 ? "DIFFERS" : S->raw_readback == 3 ? "NOT_FINISHED" : "NOT_RUN",
              S->raw_hash_blocks,S->raw_hash_total,S->resumed ? "YES" : "NO",S->raw_confirm ? "ON" : "OFF");
    if (S->raw_readback == 2) wr_printf(w,"first_differing_part=%u (image.raw.%03u)\n",S->raw_bad_part,S->raw_bad_part);
    wr_printf(w,"space need=%llu free=%llu\neject=NOT_TRIED reference=NOT_TESTED playability=UNTESTED\nnote=%s\n",
              (unsigned long long)S->need,(unsigned long long)S->free,rs(S->note));
}
static void lzw_hash_count(void)
{
    uint64_t b; uint32_t c = 0;
    for (b = 0; b < W.nblocks; ++b) c += (W.hashed[b >> 3] >> (b & 7)) & 1u;
    S->raw_hash_blocks = c; S->raw_hash_total = (uint32_t)W.nblocks;
}
static int lzw_write_manifest(void)
{
    char p[200]; snprintf(p,sizeof(p),"%s/MANIFEST.TXT",W.dir);
    lzw_totals(); lzw_hash_count();
    return replace_text(p,emit_raw_manifest);
}

static enum lzu_outcome raw_preserve(void)
{
    uint64_t cap = 0, need = 0, freeb = 0, b; unsigned i, ok_mask = 0; char root[64], rdir[96], jdir[160]; uint8_t sbuf[LZB_SECTOR];
    int rc, confirm = H && H->raw_confirm, cancelled = 0, werr = 0; int64_t t0;
    enum lzu_outcome out;
    memset(&W,0,sizeof(W)); W.mfd = W.pfd = W.rfd = -1;
    S->phase = LZU_P_MEDIA; sink(1);
    if (lzb_open(&cap) || !cap) return blocked("No disc could be read as raw sectors. Nothing was written.");
    if (!identify()) { snprintf(W.title,sizeof(W.title),"%s",title); snprintf(W.rev,sizeof(W.rev),"%s",revision); }
    W.sectors = cap; W.part_bytes = lzw_part_part_bytes();
    for (i = 0; i < LZW_NSAMP; ++i) {
        unsigned a;
        if (lzw_samp_lba[i] >= cap) continue;
        for (a = 0; a < 2; ++a)
            if (!lzb_read(lzw_samp_lba[i],1,sbuf)) { sector_digest(sbuf,W.samp[i]); ok_mask |= 1u << i; break; }
    }
    W.mask = ok_mask;
    lzw_name(W.title,W.rev,cap,W.id,sizeof(W.id));
    snprintf(root,sizeof(root),"%s/" LZU_ROOT_DIR,dest); snprintf(rdir,sizeof(rdir),"%s/RAW",root);
    snprintf(jdir,sizeof(jdir),"%s/%s",rdir,W.id);
    snprintf(S->raw_id,sizeof(S->raw_id),"%s",W.id); snprintf(S->raw_dir,sizeof(S->raw_dir),"%s",jdir);
    S->raw_confirm = confirm;
    if (is_dir(jdir)) {
        uint32_t mask_now = W.mask; uint8_t now_s[LZW_NSAMP][32]; unsigned match = 0, differ = 0;
        uint64_t sectors_now = W.sectors;
        memcpy(now_s,W.samp,sizeof(now_s));
        rc = lzw_open_dir(jdir,0,0);
        if (rc == -2) { lzw_free(); lzb_close(); return blocked("The journal of this preserved RAW is damaged (a bad record in the middle). Nothing was changed."); }
        if (rc) { lzw_free(); lzb_close(); return blocked("A folder for this disc exists but cannot be opened (header, journal or part names). Nothing was changed."); }
        for (i = 0; i < LZW_NSAMP; ++i)
            if ((W.mask & mask_now & (1u << i))) { if (!memcmp(W.samp[i],now_s[i],32)) ++match; else ++differ; }
        if (W.sectors != sectors_now || differ || (!match && (W.mask || mask_now))) {
            lzw_free(); lzb_close();
            return blocked("The disc in the drive is not the one preserved in this folder (capacity or identity sectors differ). Nothing was changed.");
        }
        S->resumed = 1;
    } else {
        /* a new job needs the whole image plus the reserve; refuse before anything is created */
        need = cap * LZB_SECTOR + (!strcmp(dest,"/dev_hdd0") ? LZW_RESERVE_HDD : RESERVE);
        if (f_space(NULL,&freeb) || freeb < need) {
            S->need = need; S->free = freeb; lzb_close();
            return blocked("Not enough free space for the raw image on this destination. Nothing was written; choose another destination or free space.");
        }
        need = 0;
        if (ensure_dir(root) || ensure_dir(rdir)) { lzb_close(); return blocked("Cannot create the LAZARUS/RAW folder."); }
        if (ensure_dir(jdir)) { lzb_close(); return blocked("Cannot create the RAW job folder."); }
        if (lzw_open_dir(jdir,1,0)) { lzw_free(); lzb_close(); return blocked("Cannot create the RAW job files."); }
    }
    snprintf(W.id,sizeof(W.id),"%s",S->raw_id);
    lzw_totals(); lzw_hash_count(); S->raw_state = W.cnt[LZW_READ] == W.sectors ? LZW_RS_COMPLETE : LZW_RS_INCOMPLETE;
    /* space: only what is still to be written, plus the reserve the earlier raw work used */
    S->phase = LZU_P_SPACE; sink(1);
    for (i = 0; i < W.nparts; ++i) {
        char p[200]; sysFSStat st; uint64_t have = 0;
        if (lzw_pcomplete(i)) continue;
        lzw_ppath(i,1,p,sizeof(p));
        if (!sysLv2FsStat(p,&st)) have = (uint64_t)st.st_size;
        need += lzw_psize(i) - (have < lzw_psize(i) ? have : lzw_psize(i));
    }
    need += !strcmp(dest,"/dev_hdd0") ? LZW_RESERVE_HDD : RESERVE;
    if (need > (!strcmp(dest,"/dev_hdd0") ? LZW_RESERVE_HDD : RESERVE) && (f_space(NULL,&freeb) || freeb < need)) {
        S->need = need; S->free = freeb; lzw_free(); lzb_close();
        return blocked("Not enough free space for the raw image on this destination. Progress is kept; choose another destination or free space.");
    }
    S->need = need; S->free = freeb;
    S->phase = LZU_P_RAW_READ; sink(1); t0 = now();
    for (b = 0; b < W.nblocks && !cancelled && !werr; ++b) {
        uint64_t base = b * LZW_BLK; uint32_t n = (uint32_t)(W.sectors - base < LZW_BLK ? W.sectors - base : LZW_BLK);
        uint64_t k, rd = 0;
        for (k = 0; k < n; ++k) rd += lzw_get(base + k) == LZW_READ;
        if (rd == n) continue;                 /* done in an earlier session */
        rc = lzw_block(b,confirm);
        if (rc == 1) { cancelled = 1; break; }
        if (rc) { werr = 1; break; }
        lzw_totals(); lzw_hash_count(); S->raw_state = LZW_RS_INCOMPLETE;
        snprintf(S->current,sizeof(S->current),"%s",W.id);
        sink(0);
        if (b % LZW_CKPT == LZW_CKPT - 1 && lzw_ckpt()) { werr = 1; break; }
    }
    S->phase_us[LZU_P_RAW_READ] += (uint64_t)(now() - t0);
    if (lzw_ckpt()) werr = 1;
    lzw_totals(); lzw_hash_count();
    if (werr) {
        lzw_write_manifest(); lzw_free(); lzb_close();
        return blocked("Writing to the destination failed. Progress up to the last checkpoint is kept; run Preserve RAW again.");
    }
    if (cancelled) {
        lzw_write_manifest(); lzw_free(); lzb_close();
        note("Cancelled. %llu of %llu sectors are preserved; Preserve RAW resumes from the map.",
             (unsigned long long)W.cnt[LZW_READ],(unsigned long long)W.sectors);
        return LZU_O_CANCELLED;
    }
    lzb_close();   /* the disc is no longer needed: the readback below is destination-only */
    if (W.cnt[LZW_READ] == W.sectors) {
        S->raw_readback = lzw_verify();
        lzw_totals(); lzw_hash_count();
        if (W.hash_late) S->raw_readback = S->raw_readback == 1 ? 3 : S->raw_readback;
    }
    lzw_totals();
    if (S->raw_state == LZW_RS_VERIFIED) {
        out = LZU_O_COMPLETE;
        note("Raw image preserved and verified by readback (%llu sectors). Not decrypted, not playable by itself: use Create ISO from RAW with your key.",
             (unsigned long long)W.sectors);
    } else if (S->raw_state == LZW_RS_COMPLETE) {
        out = S->raw_readback == 3 && stopped() ? LZU_O_CANCELLED : LZU_O_PARTIAL;
        note("All sectors were read but the readback did not finish, so the image is not verified. Run Preserve RAW again to verify.");
    } else {
        out = LZU_O_PARTIAL;
        note("INCOMPLETE: %llu failed, %llu uncertain, %llu unread sectors. Nothing here is a whole image. Clean the disc and run Preserve RAW again: only those sectors are read.",
             (unsigned long long)W.cnt[LZW_FAILED],(unsigned long long)W.cnt[LZW_UNCERTAIN],(unsigned long long)W.cnt[LZW_UNREAD]);
    }
    S->phase = LZU_P_REPORT; sink(1);
    lzw_write_manifest();
    lzw_free();
    return out;
}

/* ---------- Create ISO from RAW ---------- */
/* The decrypted image must have the volume the RAW has, its known headers, and the RAW's PARAM.SFO. */
static int rawiso_check(void)
{
    struct lzi_image C = {.fd = -1, .fd_part = -1}; struct lzi_file *T = NULL; uint32_t n = 0, i, hdr_ok = 0, hdr_bad = 0, diff = 0, files = 0;
    char p0[200]; int z, boot_ok = 0, sfo_same = 0; uint8_t sha[32]; lz_sha256 h; static uint8_t hd[4];
    bfields_reset(); S->phase = LZU_P_BACKUP; sink(1);
    part_path_of(iso_dir,0,p0,sizeof(p0));
    if (lzi_open(&C,p0) || !(T = calloc(ISO_MAX,sizeof(*T))) || lzi_tree(&C,T,ISO_MAX,&n)) { lzi_close(&C); free(T); return S->backup = LZU_B_UNREADABLE; }
    z = lzi_param_sfo(&C,sfo_buf,sizeof(sfo_buf));
    if (z > 0) { lz_sha256_init(&h); lz_sha256_update(&h,sfo_buf,(size_t)z); lz_sha256_final(&h,sha); sfo_same = !memcmp(sha,sfo_sha,32); }
    if (n != nRF) diff = n > nRF ? n - nRF : nRF - n;
    for (i = 0; i < n; ++i) {
        const struct lzi_file *f = raw_find(T[i].path); const char *mg;
        if (!f || f->dir != T[i].dir || (!f->dir && f->size != T[i].size)) { ++diff; continue; }
        if (T[i].dir) continue;
        ++files;
        mg = expected_magic(T[i].path);
        if (!mg || T[i].size < 4 || !T[i].extents) continue;
        if (lzi_read(&C,(uint64_t)T[i].lba[0] * LZI_SECTOR,hd,4)) { ++hdr_bad; continue; }
        if (memcmp(hd,mg,4)) ++hdr_bad; else ++hdr_ok;
        if (!strcmp(T[i].path,BOOT_PATH)) boot_ok = !memcmp(hd,mg,4);
    }
    S->b_parts = C.parts; S->b_avail = C.avail; S->b_volume = C.volume; S->b_files = files; S->b_present = files;
    S->b_parts_expected = C.split && C.part_size[0] ? (unsigned)((C.volume + C.part_size[0] - 1) / C.part_size[0]) : 1;
    S->b_layout_diff = diff; S->b_hdr_ok = hdr_ok; S->b_hdr_warn = hdr_bad; S->b_sfo_identical = sfo_same; S->b_hashed = 0;
    snprintf(S->backup_path,sizeof(S->backup_path),"%s",C.path);
    lzi_close(&C); free(T);
    return S->backup = (C.volume == RAW.volume && !diff && !hdr_bad && boot_ok && sfo_same && hdr_ok) ? LZU_B_READY : LZU_B_MISMATCH;
}
enum { RI_DONE, RI_SKIP };
/* One preserved job. RI_SKIP: not usable for this run (incomplete, no matching key); *res untouched. */
static int rawiso_one(const char *dir, enum lzu_outcome *res, int *incomplete)
{
    static const char *const det_paths[] = {BOOT_PATH,"PS3_GAME/LICDIR/LIC.DAT"};
    static const char *const det_magic[] = {"SCE\0\0\0\0\2","PS3LICDA"};
    static uint8_t detbuf[LZB_SECTOR] __attribute__((aligned(128)));
    struct keyscan ks; uint32_t i; const struct lzi_file *det = NULL; uint8_t det_plain[32], iv[16]; enum lzu_outcome o; lz_sfo info; int z;
    char p0[200];
    memset(&W,0,sizeof(W)); W.mfd = W.pfd = W.rfd = -1;
    if (lzw_open_dir(dir,0,1)) { lzw_free(); return RI_SKIP; }
    lzw_hash_count();
    if (W.cnt[LZW_READ] != W.sectors || W.damaged || S->raw_hash_blocks != W.nblocks) { ++*incomplete; lzw_free(); return RI_SKIP; }
    snprintf(S->raw_dir,sizeof(S->raw_dir),"%.159s",dir);
    snprintf(S->raw_id,sizeof(S->raw_id),"%.63s",strrchr(dir,'/') ? strrchr(dir,'/') + 1 : dir);
    lzw_totals(); lzw_hash_count();
    memset(&ks,0,sizeof(ks));
    S->key = LZU_K_NOT_TRIED; S->key_files = S->keys_tested = S->key_matches = 0; S->key_raw_match = S->key_logical_match = 0;
    S->key_file[0] = S->key_label[0] = 0;
    S->phase = LZU_P_KEY; sink(1);
    lzw_active = 1;
    if (lzi_open_source(&RAW,"preserved raw",W.sectors * LZB_SECTOR,raw_src,NULL) || !RAW.regions ||
        !(RF = calloc(ISO_MAX,sizeof(*RF))) || !(RX = calloc(ISO_MAX,sizeof(*RX))) || lzi_tree(&RAW,RF,ISO_MAX,&nRF))
        { S->key = LZU_K_RAW_UNREADABLE; goto skip; }
    for (i = 0; i < nRF; ++i) RX[i] = &RF[i];
    qsort(RX,nRF,sizeof(*RX),cmp_file);
    for (i = 0; i < 2 && !det; ++i) {
        const struct lzi_file *f = raw_find(det_paths[i]);
        if (f && !f->dir && f->size >= 16 && f->extents && !lzi_plain(&RAW,f->lba[0],1)) { det = f; ks.magic = det_magic[i]; }
    }
    if (!det) { S->key = LZU_K_UNCONFIRMED; goto skip; }
    snprintf(S->key_detect,sizeof(S->key_detect),"%s@%u",det->path,det->lba[0]);
    if (raw_sectors(det->lba[0],1,detbuf)) { S->key = LZU_K_RAW_UNREADABLE; goto skip; }
    ks.det = detbuf; ks.logi_ok = 0; ks.det_lba = det->lba[0];
    scan_keys(&ks);
    if (stopped()) { lz_aes_wipe(ks.key,16); raw_free(); lzw_active = 0; lzw_free(); *res = LZU_O_CANCELLED; return RI_DONE; }
    if (S->key != LZU_K_MATCHED) { lz_aes_wipe(ks.key,16); goto skip; }
    lz_aes128_dec_init(&KD,ks.key); lz_aes_wipe(ks.key,sizeof(ks.key));
    if (!confirm_key(det)) { S->key = LZU_K_UNCONFIRMED; goto skip; }
    /* from here the key fits this RAW: the job is this run's result */
    memcpy(blk,detbuf,LZB_SECTOR); lz_ps3_sector_iv(det->lba[0],iv); lz_aes128_cbc_decrypt(&KD,iv,blk,LZB_SECTOR);
    sector_digest(blk,det_plain);
    S->key_matches = 1;
    z = lzi_param_sfo(&RAW,sfo_buf,sizeof(sfo_buf));
    memset(&info,0,sizeof(info));
    if (z <= 0 || (lz_parse_sfo(sfo_buf,(size_t)z,&info), !info.valid || strlen(info.title_id) != 9 || strlen(info.version) != 5)) {
        raw_free(); lzw_active = 0; lzw_free();
        *res = blocked("The preserved RAW matches a key but its PARAM.SFO cannot be read. Nothing was written."); return RI_DONE;
    }
    if (W.title[0] && strcmp(W.title,info.title_id)) {
        raw_free(); lzw_active = 0; lzw_free();
        *res = blocked("The preserved RAW's own volume names a different title than its header. Nothing was written."); return RI_DONE;
    }
    {   lz_sha256 h; lz_sha256_init(&h); lz_sha256_update(&h,sfo_buf,(size_t)z); lz_sha256_final(&h,sfo_sha); }
    strcpy(title,info.title_id); strcpy(revision,info.version); strcpy(S->title,title); strcpy(S->revision,revision);
    o = decrypt_image(det,det_plain);
    if (o != LZU_O_NONE) { raw_free(); lzw_active = 0; lzw_free(); *res = o; return RI_DONE; }
    S->dec_checked = 1;
    if (rawiso_check() != LZU_B_READY) {
        raw_free(); lzw_active = 0; lzw_free();
        *res = dec_stop(LZU_D_VERIFY_FAILED,LZU_O_PARTIAL,"The decrypted image did not pass the checks against the preserved RAW (see report). It was not placed in PS3ISO.");
        return RI_DONE;
    }
    o = place_image();
    raw_free(); lzw_active = 0; lzw_free();
    if (o != LZU_O_NONE) { *res = o; return RI_DONE; }
    S->backup = LZU_B_READY; snprintf(S->backup_path,sizeof(S->backup_path),"%s",S->dec_path);
    (void)p0;
    note("ISO made from the preserved RAW with your disc key (%s), no disc read. Readback matches what was written. Playability untested until launched.",S->key_label);
    *res = LZU_O_COMPLETE; return RI_DONE;
skip:
    raw_free(); lzw_active = 0; lzw_free();
    return RI_SKIP;
}
static enum lzu_outcome raw_to_iso(void)
{
    unsigned r; enum lzu_outcome res = LZU_O_NONE; int incomplete = 0, seen = 0; char dir[96];
    S->phase = LZU_P_MEDIA; sink(1);
    for (r = 0; r < NROOTS && !stopped(); ++r) {
        int fd; sysFSDirent ent; u64 n = 0;
        snprintf(dir,sizeof(dir),"%s/" LZU_ROOT_DIR "/RAW",storage_roots[r]);
        if (sysLv2FsOpenDir(dir,&fd)) continue;
        while (!sysLv2FsReadDir(fd,&ent,&n) && n && !stopped()) {
            char job[200];
            if (ent.d_type != DT_DIR || ent.d_name[0] == '.') continue;
            if (snprintf(job,sizeof(job),"%s/%s",dir,ent.d_name) >= (int)sizeof(job)) continue;
            ++seen; S->raw_jobs_seen = (uint32_t)seen;
            if (rawiso_one(job,&res,&incomplete) == RI_DONE) { sysLv2FsCloseDir(fd); return res; }
        }
        sysLv2FsCloseDir(fd);
    }
    if (stopped()) return LZU_O_CANCELLED;
    if (!seen) return blocked("No preserved RAW found in LAZARUS/RAW on the HDD or USB drives. Run Preserve RAW first.");
    if (incomplete && S->key == LZU_K_NOT_TRIED)
        return blocked("The preserved RAW is incomplete (sectors are missing). No ISO was made. Put the disc back and run Preserve RAW again to fill the gaps.");
    if (S->key == LZU_K_NO_FOLDER) return blocked("No disc key folder (LAZARUS/KEYS) on the HDD or USB drives. The RAW is kept.");
    if (S->key == LZU_K_NO_MATCH || S->key == LZU_K_NO_KEYS)
        { note("No key in LAZARUS/KEYS fits a complete preserved RAW (%u tested). The RAW is kept.",S->keys_tested); return LZU_O_BLOCKED; }
    note("No preserved RAW could be turned into an ISO (disc key: %s%s). The RAW is kept.",lzu_key_name(S->key),
         incomplete ? "; an incomplete RAW was skipped" : "");
    return LZU_O_BLOCKED;
}
