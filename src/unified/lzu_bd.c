/* Raw Blu-ray sector reader, see lzu_bd.h. Interface facts (syscall numbers, argument order,
 * device id, device-info layout) as already used by platform/ps3/lz_ps3.c (E-SRC evidence). */
#include "lzu_bd.h"
#include <string.h>

#ifdef LZ_LAZARUS_HOST
/* Simulator: $LZ_SIM_ROOT/dev_bdvd.raw is the disc as stored. LZ_SIM_RAW_FAIL="lba:times" makes
 * the first <times> reads that cover <lba> fail. LZ_SIM_RAW_DELAY_US paces each read like a drive. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
static FILE *g_f;
static uint64_t g_n, fail_lba = UINT64_MAX; static long fail_left;
/* LZ_SIM_RAW_BAD="lba[:count],..." sectors that never read; LZ_SIM_RAW_CRASH_AFTER=N exits like a
 * power cut after N successful reads; LZ_SIM_RAW_UNSTABLE=lba returns different bytes on odd reads. */
static int bad_sector(uint64_t lba, uint32_t n)
{
    const char *e = getenv("LZ_SIM_RAW_BAD"); unsigned long long a, c;
    while (e && *e) {
        c = 1;
        if (sscanf(e,"%llu:%llu",&a,&c) < 1) break;
        if (lba < a + c && lba + n > a) return 1;
        e = strchr(e,','); if (e) ++e;
    }
    return 0;
}
int lzb_open(uint64_t *sectors)
{
    char p[512]; const char *r = getenv("LZ_SIM_ROOT"), *f = getenv("LZ_SIM_RAW_FAIL");
    if (g_f) { *sectors = g_n; return 0; }
    if (!r || snprintf(p,sizeof(p),"%s/dev_bdvd.raw",r) >= (int)sizeof(p) || !(g_f = fopen(p,"rb"))) return -1;
    fseeko(g_f,0,SEEK_END); g_n = (uint64_t)ftello(g_f) / LZB_SECTOR;
    if (f) { unsigned long long a; long b; if (sscanf(f,"%llu:%ld",&a,&b) == 2) { fail_lba = a; fail_left = b; } }
    *sectors = g_n; return 0;
}
int lzb_read(uint64_t lba, uint32_t n, void *buf)
{
    static long reads, odd; const char *cr = getenv("LZ_SIM_RAW_CRASH_AFTER"), *un = getenv("LZ_SIM_RAW_UNSTABLE");
    if (!g_f || !n || n > LZB_MAX || lba + n > g_n) return -1;
    if (getenv("LZ_SIM_RAW_LOG")) {   /* one line per drive read: "lba count", for the read-count checks */
        static FILE *lg; if (!lg) lg = fopen(getenv("LZ_SIM_RAW_LOG"),"a");
        if (lg) { fprintf(lg,"%llu %u\n",(unsigned long long)lba,n); fflush(lg); }
    }
    if (getenv("LZ_SIM_RAW_DELAY_US")) usleep((useconds_t)atoi(getenv("LZ_SIM_RAW_DELAY_US")));
    if (fail_left > 0 && fail_lba >= lba && fail_lba < lba + n) { --fail_left; return 0x8001000a; }
    if (bad_sector(lba,n)) return 0x8001000a;
    if (fseeko(g_f,(off_t)(lba * LZB_SECTOR),SEEK_SET) || fread(buf,LZB_SECTOR,n,g_f) != n) return -1;
    if (un && (unsigned long long)lba <= strtoull(un,NULL,10) && strtoull(un,NULL,10) < lba + n && (++odd & 1))
        ((uint8_t *)buf)[(strtoull(un,NULL,10) - lba) * LZB_SECTOR] ^= 0xff;
    if (cr && ++reads > atol(cr)) _Exit(9);
    return 0;
}
void lzb_close(void) { if (g_f) fclose(g_f); g_f = NULL; }
/* Simulator: each eject appends a line to $LZ_SIM_ROOT/EJECTED (the disc stays, so later runs can
 * use it); LZ_SIM_EJECT_FAIL=<rc> makes it fail with that code. */
int lzb_eject(void)
{
    char p[512]; const char *r = getenv("LZ_SIM_ROOT"), *f = getenv("LZ_SIM_EJECT_FAIL"); FILE *o;
    lzb_close();
    if (f) return (int)strtoul(f,NULL,0);
    if (!r || snprintf(p,sizeof(p),"%s/EJECTED",r) >= (int)sizeof(p) || !(o = fopen(p,"a"))) return -1;
    fputs("START STOP UNIT 1b 01 00 00 02 00\n",o); fclose(o);
    return 0;
}
#else
#include <ppu-lv2.h>
#include <ppu-types.h>
#include <malloc.h>
#define BD_DEVICE_ID 0x0101000000000006ULL
static u32 g_fd; static int g_open; static u8 *g_xfer, *g_info;
static inline s32 st_open(u64 dev, u32 *fd)
{ lv2syscall4(600, dev, 0, (u64)(uintptr_t)fd, 0); return_to_user_prog(s32); }
static inline s32 st_close(u32 fd)
{ lv2syscall1(601, fd); return_to_user_prog(s32); }
static inline s32 st_read(u32 fd, u64 start, u32 count, void *buf, u32 *nread)
{ lv2syscall7(602, fd, 0, start, count, (u64)(uintptr_t)buf, (u64)(uintptr_t)nread, 0); return_to_user_prog(s32); }
static inline s32 st_exec(u32 fd, u32 cmd, void *blk, u32 blklen, void *data, u32 datalen, u32 *status)
{ lv2syscall7(616, fd, cmd, (u64)(uintptr_t)blk, blklen, (u64)(uintptr_t)data, datalen, (u64)(uintptr_t)status); return_to_user_prog(s32); }
static inline s32 st_info(u64 dev, void *info)
{ lv2syscall2(609, dev, (u64)(uintptr_t)info); return_to_user_prog(s32); }
int lzb_open(uint64_t *sectors)
{
    s32 rc; u64 cnt; u32 sz;
    if (!g_xfer) g_xfer = memalign(128, LZB_MAX * LZB_SECTOR);
    if (!g_info) g_info = memalign(128, 0x100);
    if (!g_xfer || !g_info) return -1;
    memset(g_info,0,0x100);
    if ((rc = st_info(BD_DEVICE_ID,g_info))) return rc;
    memcpy(&cnt,g_info + 0x28,8); memcpy(&sz,g_info + 0x30,4);   /* big-endian host */
    if (sz != LZB_SECTOR || !cnt) return -1;
    if (!g_open) { if ((rc = st_open(BD_DEVICE_ID,&g_fd))) return rc; g_open = 1; }
    *sectors = cnt; return 0;
}
static int all(const u8 *p, size_t n, u8 v) { while (n--) if (*p++ != v) return 0; return 1; }
static s32 once(uint64_t lba, uint32_t n, u8 fill)
{
    s32 rc; u32 got = 0;
    memset(g_xfer,fill,(size_t)n * LZB_SECTOR);   /* sentinel: a "successful" read that moved no data */
    rc = st_read(g_fd,lba,n,g_xfer,&got);
    if (rc) return rc;
    return got == n ? 0 : -1;
}
int lzb_read(uint64_t lba, uint32_t n, void *buf)
{
    s32 rc; size_t bytes = (size_t)n * LZB_SECTOR;
    if (!g_open || !n || n > LZB_MAX) return -1;
    if ((rc = once(lba,n,0xa5))) return rc;
    if (all(g_xfer,bytes,0xa5) && ((rc = once(lba,n,0x5a)) || all(g_xfer,bytes,0x5a))) return rc ? rc : -2;
    memcpy(buf,g_xfer,bytes);
    return 0;
}
void lzb_close(void) { if (g_open) st_close(g_fd); g_open = 0; }
/* D-037 (owner, 2026-12-14): the only drive command besides reads. Packet layout as used by the
 * hardware-verified ATAPI path of platform/ps3/lz_ps3.c (616, command 1, non-data). */
int lzb_eject(void)
{
    struct { u8 pkt[32]; u32 pktlen, blocks, block_size, proto, in_out, unknown; } __attribute__((packed)) blk;
    static u8 none[128] __attribute__((aligned(128)));
    u32 fd = 0, status = 0; s32 rc;
    lzb_close();
    if ((rc = st_open(BD_DEVICE_ID,&fd))) return rc;
    memset(&blk,0,sizeof(blk));
    blk.pkt[0] = 0x1b;    /* START STOP UNIT */
    blk.pkt[1] = 0x01;    /* IMMED: return without waiting for the tray */
    blk.pkt[4] = 0x02;    /* LoEj=1, Start=0: eject */
    blk.pktlen = 12;      /* blocks, block_size, proto, in_out = 0: no data phase */
    rc = st_exec(fd,1,&blk,sizeof(blk),none,0,&status);
    st_close(fd);
    return rc;
}
#endif
