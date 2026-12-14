/* Project Lazarus - host simulation of the PS3 runtime for the real app/main.c + app/ui.c.
 * SIMULATED EVIDENCE ONLY: the drive is the scripted mock backend, the display is a memory buffer
 * dumped to PPM on every flip, and the controller is a key script. Nothing here says anything about
 * real PS3 or real optical-drive behaviour.
 *
 * Environment:
 *   LZ_SIM_RES       480 | 576 | 720 | 1080            (default 720)
 *   LZ_SIM_SCENARIO  mock scenario name                 (default healthy)
 *   LZ_SIM_SCRIPT    key script, e.g. "W5 X R S W3 O W3 O"
 *                    X/O/S/T/U/D press cross/circle/square/triangle/up/down; Wn idle n frames;
 *                    R wait until the engine thread has finished; E send the XMB "exit game" event.
 *   LZ_SIM_ROOT      host directory that stands in for "/" (dev_usb000, dev_hdd0, ...)
 *   LZ_SIM_FRAMES    directory for frame_NNN.ppm dumps (optional)
 *   LZ_SIM_HANG      rsxInit | videoConfigure | sysutil | padinit | versiontxt | sc8 : the process ends
 *                    abruptly (_exit 86) inside that call, standing in for a freeze + forced power-off
 *   LZ_SIM_FLIP_STUCK 1 : the flip status never reports completion
 *   LZ_SIM_HANG_READ N : power cut inside the Nth sector read (v0.2 app)
 *   LZ_SIM_HANG_FREAD N : power cut inside the Nth startup-file chunk (v0.3 app)
 * Define HS_NO_BACKEND to leave out the lz_ps3 replacement (startup diagnostic build).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
#if defined(LZ_RECOVERY_ACQUISITION) || defined(LZ_LAZARUS_HOST)
#include <dirent.h>
#include <sys/statvfs.h>
#endif
#include "host_stubs/rsx/rsx.h"
#include "host_stubs/sysutil/video.h"
#include "host_stubs/sysutil/sysutil.h"
#include "host_stubs/sys/thread.h"
#include "host_stubs/sys/systime.h"
#include "host_stubs/lv2/systime.h"
#include "host_stubs/sys/file.h"
#include "host_stubs/io/pad.h"
#include "host_stubs/sys/mutex.h"
#ifndef HS_NO_BACKEND
#include "../platform/ps3/lz_ps3.h"
#include "../platform/mock/lz_mock.h"
#endif

/* ---------- display ---------- */
static gcmContextData g_ctx;
static void *g_alloc[8]; static int g_nalloc;
static struct { void *p; u32 pitch, w, h; } g_disp[2];
static int g_frame;
/* frames presented while the simulated system menu (XMB) is open */
static int g_menu_open, g_overlay_frames;
#ifdef LZ_LAZARUS_HOST
static unsigned char lz_bad_fd[256], lz_src_fd[256];
static unsigned lz_bad_hits, lz_src_reads;
#endif

static void hs_maybe_hang(const char *point)
{
    const char *h = getenv("LZ_SIM_HANG");
    if (h && !strcmp(h, point)) { fprintf(stderr, "SIM: power cut inside %s\n", point); _exit(86); }
}
static int sim_res(void) { const char *r = getenv("LZ_SIM_RES"); return r ? atoi(r) : 720; }

static const void *volatile g_io_area;   /* the real RSX keeps the I/O area mapped for the process lifetime */
s32 rsxInit(gcmContextData **c, u32 a, u32 b, const void *d) { hs_maybe_hang("rsxInit"); g_io_area = d; *c = &g_ctx; return 0; }
void *rsxMemalign(u32 al, u32 size) { void *p = NULL; if (posix_memalign(&p, al, size)) return NULL; g_alloc[g_nalloc++] = p; return p; }
s32 rsxAddressToOffset(const void *ptr, u32 *off) { int i; for (i = 0; i < g_nalloc; i++) if (g_alloc[i] == ptr) { *off = (u32)i; return 0; } return -1; }
void rsxFlushBuffer(gcmContextData *c) {}
void rsxFinish(gcmContextData *c, u32 r) {}
u32 gcmGetFlipStatus(void) { const char *f = getenv("LZ_SIM_FLIP_STUCK"); return f && *f == '1'; }
void gcmResetFlipStatus(void) {}
void gcmSetFlipMode(const u32 m) {}
void gcmSetWaitFlip(gcmContextData *c) {}
s32 gcmSetDisplayBuffer(const u8 id, const u32 off, const u32 pitch, const u32 w, const u32 h)
{ g_disp[id].p = g_alloc[off]; g_disp[id].pitch = pitch; g_disp[id].w = w; g_disp[id].h = h; return 0; }
s32 gcmSetFlip(gcmContextData *c, const u8 id)
{
    const char *dir = getenv("LZ_SIM_FRAMES");
    char path[512];
    FILE *f;
    u32 x, y;
    g_frame++;
    if (g_menu_open) g_overlay_frames++;
    {
        const char *count = getenv("LZ_SIM_FLIP_COUNT");
        FILE *cf = count ? fopen(count, "w") : NULL;
        if (cf) { fprintf(cf, "frames=%d overlay_frames=%d\n", g_frame, g_overlay_frames); fclose(cf); }
    }
    if (!dir) return 0;
    snprintf(path, sizeof(path), "%s/frame_%03d.ppm", dir, g_frame);
    if (!(f = fopen(path, "wb"))) return 0;
    fprintf(f, "P6\n%u %u\n255\n", g_disp[id].w, g_disp[id].h);
    for (y = 0; y < g_disp[id].h; y++) {
        const u32 *row = (const u32 *)((const u8 *)g_disp[id].p + (size_t)y * g_disp[id].pitch);
        for (x = 0; x < g_disp[id].w; x++) { u8 px[3] = { (u8)(row[x] >> 16), (u8)(row[x] >> 8), (u8)row[x] }; fwrite(px, 1, 3, f); }
    }
    fclose(f);
    return 0;
}
s32 videoGetState(s32 o, s32 d, videoState *s)
{
    int r = sim_res();
    memset(s, 0, sizeof(*s));
    s->displayMode.resolution = r == 1080 ? 1 : r == 480 ? 4 : r == 576 ? 5 : 2;
    return 0;
}
s32 videoGetResolution(s32 id, videoResolution *res)
{
    switch (id) {
    case 1: res->width = 1920; res->height = 1080; break;
    case 4: res->width = 720; res->height = 480; break;
    case 5: res->width = 720; res->height = 576; break;
    default: res->width = 1280; res->height = 720; break;
    }
    return 0;
}
s32 videoConfigure(s32 o, videoConfiguration *c, void *opt, s32 b) { hs_maybe_hang("videoConfigure"); return 0; }

/* ---------- threads / time ---------- */
static volatile int g_threads_running;
typedef struct { void (*entry)(void *); void *arg; } tramp;
static void *thread_tramp(void *p) { tramp t = *(tramp *)p; free(p); t.entry(t.arg); __sync_fetch_and_sub(&g_threads_running, 1); return NULL; }
s32 sysThreadCreate(sys_ppu_thread_t *id, void (*entry)(void *), void *arg, s32 prio, u64 stack, u64 flags, char *name)
{
    pthread_t t;
    tramp *tp = malloc(sizeof(*tp));
    tp->entry = entry; tp->arg = arg;
    __sync_fetch_and_add(&g_threads_running, 1);
    if (pthread_create(&t, NULL, thread_tramp, tp)) { __sync_fetch_and_sub(&g_threads_running, 1); free(tp); return -1; }
    *id = (sys_ppu_thread_t)t;
    return 0;
}
s32 sysThreadJoin(sys_ppu_thread_t id, u64 *rv) { if (rv) *rv = 0; return pthread_join((pthread_t)id, NULL); }
void sysThreadExit(u64 ret) { __sync_fetch_and_sub(&g_threads_running, 1); pthread_exit(NULL); }
s32 sysUsleep(u32 us) { usleep(us / 8 + 1); return 0; }
s64 sysGetSystemTime(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (s64)ts.tv_sec * 1000000 + ts.tv_nsec / 1000; }
s32 sysGetCurrentTime(u64 *sec, u64 *nsec) { *sec = 1796731200ull; /* 2026-12-08T12:00:00Z, fixed for reproducibility */ *nsec = 0; return 0; }

/* ---------- mutex (one or a few, enough for the log lock) ---------- */
static pthread_mutex_t g_mx[4]; static int g_nmx;
s32 sysMutexCreate(sys_mutex_t *m, const sys_mutex_attr_t *a) { if (g_nmx >= 4) return -1; pthread_mutex_init(&g_mx[g_nmx], NULL); *m = (sys_mutex_t)g_nmx++; return 0; }
s32 sysMutexLock(sys_mutex_t m, u64 to)
{
    struct timespec ts;
    if (!to) return pthread_mutex_lock(&g_mx[m]);
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += (time_t)(to / 1000000); ts.tv_nsec += (long)(to % 1000000) * 1000;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    return pthread_mutex_timedlock(&g_mx[m], &ts) ? (s32)0x8001000B : 0;
}
s32 sysMutexUnlock(sys_mutex_t m) { return pthread_mutex_unlock(&g_mx[m]); }

/* ---------- sysutil ---------- */
static sysutilCallback g_cb; static void *g_cb_user; static volatile int g_exit_event, g_menu_event;
s32 sysUtilRegisterCallback(s32 slot, sysutilCallback cb, void *u) { hs_maybe_hang("sysutil"); g_cb = cb; g_cb_user = u; return 0; }
s32 sysUtilUnregisterCallback(s32 slot) { (void)slot; g_cb = NULL; return 0; }
s32 sysUtilCheckCallback(void) {
    if (g_menu_event && g_cb) {
        int event = g_menu_event; g_menu_event = 0;
        g_cb(event == 1 ? SYSUTIL_DRAW_BEGIN : SYSUTIL_DRAW_END, 0, g_cb_user);
        g_cb(event == 1 ? SYSUTIL_MENU_OPEN : SYSUTIL_MENU_CLOSE, 0, g_cb_user);
        g_menu_open = event == 1;
    }
    if (g_exit_event == 1 && g_cb) { g_exit_event = 2; g_cb(SYSUTIL_EXIT_GAME, 0, g_cb_user); }
    return 0;
}

/* ---------- filesystem (mapped under LZ_SIM_ROOT) ---------- */
static void map(const char *p, char *out, size_t n) { const char *r = getenv("LZ_SIM_ROOT"); snprintf(out, n, "%s%s", r ? r : "/nonexistent", p); }
#if defined(LZ_TARGETED_HOST) || defined(LZ_NARM_HOST)
static int td_fdtype[256], td_seeked[256], td_sfo_opens, td_held = -1;
static int td_injected, td_bad_seek, td_cancel_pending, td_cancel_sent;
uint32_t lzr_fs_raw_free_pair(const char *path, uint64_t *first, uint64_t *second)
{
    struct statvfs st;
    char mapped[1024];
    map(path, mapped, sizeof(mapped));
    *first = *second = 0;
    if (getenv("LZ_TD_LOW_SPACE")) return 0;
    if (statvfs(mapped, &st)) return 0x8001002B;
    *first = (uint64_t)st.f_bfree * st.f_frsize;
    *second = (uint64_t)st.f_bavail * st.f_frsize;
    return 0;
}
#endif
#ifdef LZ_RECOVERY_ACQUISITION
static int logical_meta(const char *path)
{
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    return !strncmp(base, "LAZARUS_", 8);
}
static int g_json_payload_fd = -1, g_complete_marker_fd = -1, g_payload_complete, g_image_fd = -1;
static int g_logical_fd = -1, g_logical_read_fd = -1, g_logical_corrupted;
static int g_logical_open_injected, g_logical_old_candidate;
static unsigned g_logical_writes;
static volatile int g_logical_cancel_pending, g_logical_cancel_sent;
static unsigned g_image_writes, g_space_queries;
#endif
s32 sysLv2FsOpen(const char *path, s32 fl, s32 *fd, u32 mode, const void *a, u64 as)
{
    char p[1024]; int f, o = 0;
    if (strstr(path, "version.txt")) hs_maybe_hang("versiontxt");
#ifdef LZ_RECOVERY_ACQUISITION
    if (getenv("LZ_SIM_LOGICAL_OPEN_BUSY_ONCE") && !(fl & SYS_O_WRONLY) &&
        strstr(path, "/LAZARUS_RIP/") && !logical_meta(path) && !g_logical_open_injected++) {
        return (s32)0x8001000A;
    }
    if (getenv("LZ_SIM_FAIL_LOGICAL_SOURCE") && strstr(path, "/dev_bdvd/") &&
        strstr(path, "/failed_") && !(fl & SYS_O_WRONLY))
        return (s32)0x8001002B;
    if (getenv("LZ_SIM_FAIL_IMAGE") && strstr(path, "/image.raw.") && (fl & SYS_O_WRONLY))
        return (s32)0x8001002B;
    if (getenv("LZ_SIM_TRACE_LOGICAL") && strstr(path, "/LAZARUS_RIP/") &&
        !logical_meta(path) && (fl & SYS_O_CREAT))
        fprintf(stderr, "SIM logical output %s\n", path);
#endif
    map(path, p, sizeof(p));
    if (fl & SYS_O_RDWR) o |= O_RDWR;
    else if (fl & SYS_O_WRONLY) o |= O_WRONLY;
    if (fl & SYS_O_APPEND) o |= O_APPEND;
    if (fl & SYS_O_CREAT) o |= O_CREAT;
    if (fl & SYS_O_EXCL) o |= O_EXCL;
    if (fl & SYS_O_TRUNC) o |= O_TRUNC;
    f = open(p, o, mode);
    if (f < 0) return (s32)0x80010006;
#ifdef LZ_RECOVERY_ACQUISITION
    if ((fl & SYS_O_WRONLY) && strstr(path, "/lzr-j-") && strstr(path, ".p")) {
        g_json_payload_fd = f; g_payload_complete = 0;
    }
    if ((fl & SYS_O_WRONLY) && strstr(path, "/lzr-j-") && strstr(path, ".m") && g_payload_complete)
        g_complete_marker_fd = f;
    if ((fl & SYS_O_WRONLY) && strstr(path, "/image.raw.")) g_image_fd = f;
    if ((fl & SYS_O_WRONLY) && strstr(path, "/LAZARUS_RIP/") &&
        !logical_meta(path))
        g_logical_fd = f;
    if (!(fl & SYS_O_WRONLY) && strstr(path, "/LAZARUS_RIP/") &&
        !logical_meta(path)) {
        const char *corrupt = getenv("LZ_SIM_CORRUPT_LOGICAL_READBACK");
        g_logical_read_fd = f;
        g_logical_old_candidate = !strstr(path, ".attempts/");
        if (corrupt && (!strcmp(corrupt, "always") || !strcmp(corrupt, "until-recopy")))
            g_logical_corrupted = 0;
    }
#endif
#if defined(LZ_TARGETED_HOST) || defined(LZ_NARM_HOST)
    if (f < 256) {
        td_fdtype[f] = strstr(path, "/dev_bdvd/PS3_GAME/USRDIR/EBOOT.BIN") ? 1 :
                       strstr(path, "/dev_bdvd/PS3_GAME/PARAM.SFO") ? 2 :
                       strstr(path, "/dev_bdvd/PS3_DISC.SFB") ? 3 : 0;
        td_seeked[f] = 0;
        if (td_fdtype[f] == 1 && td_held < 0) td_held = f;
        if (td_fdtype[f] == 2) ++td_sfo_opens;
    }
#endif
#ifdef LZ_LAZARUS_HOST
    if (f < 256) {
        const char *bad = getenv("LZ_SIM_BAD_FILE");
        lz_src_fd[f] = strstr(path, "/dev_bdvd/") && !strstr(path, "PARAM.SFO") && !(fl & (SYS_O_WRONLY|SYS_O_RDWR));
        lz_bad_fd[f] = lz_src_fd[f] && bad && strstr(path, bad);
    }
#endif
    *fd = f; return 0;
}
s32 sysLv2FsClose(s32 fd) {
    int rc = close(fd);
#ifdef LZ_RECOVERY_ACQUISITION
    const char *failure = getenv("LZ_SIM_COMPLETE_MARKER_FAILURE");
    if (fd == g_json_payload_fd) g_json_payload_fd = -1;
    if (fd == g_image_fd) g_image_fd = -1;
    if (fd == g_logical_fd) g_logical_fd = -1;
    if (fd == g_logical_read_fd) g_logical_read_fd = -1;
    if (fd == g_complete_marker_fd) {
        g_complete_marker_fd = -1;
        if (failure && !strcmp(failure, "close")) return (s32)0x8001002B;
    }
#endif
    return rc;
}
s32 sysLv2FsRead(s32 fd, void *b, u64 l, u64 *r) {
#ifdef LZ_NARM_HOST
    if (fd >= 0 && fd < 256 && td_fdtype[fd] == 3 && getenv("LZ_NARM_CANCEL") &&
        !__atomic_exchange_n(&td_cancel_sent, 1, __ATOMIC_RELAXED)) {
        __atomic_store_n(&td_cancel_pending, 1, __ATOMIC_RELEASE);
        usleep(70000);
    }
    (void)td_injected; (void)td_bad_seek;
#endif
#ifdef LZ_TARGETED_HOST
    if (fd >= 0 && fd < 256 && td_fdtype[fd] == 1) {
        if (getenv("LZ_TD_CANCEL") && !__atomic_exchange_n(&td_cancel_sent, 1, __ATOMIC_RELAXED)) {
            __atomic_store_n(&td_cancel_pending, 1, __ATOMIC_RELEASE);
            usleep(70000);
        }
        if (td_seeked[fd] && !td_injected && getenv("LZ_TD_ERROR_ONCE")) {
            td_injected = 1; *r = 12; return (s32)0x8001002B;
        }
        if (td_seeked[fd] && !td_injected && l > 1 && getenv("LZ_TD_SHORT_ONCE")) {
            td_injected = 1; l /= 2;
        }
    }
#endif
#ifdef LZ_LAZARUS_HOST
    /* LZ_SIM_BAD_FILE/OFF/LEN/TIMES: reads overlapping the region fail (TIMES=0: always).
     * LZ_SIM_CANCEL_AFTER_READS=N: the pad presses O after N payload reads. */
    if (fd >= 0 && fd < 256 && lz_src_fd[fd]) {
        const char *after = getenv("LZ_SIM_CANCEL_AFTER_READS");
        if (after && ++lz_src_reads == (unsigned)strtoul(after, NULL, 10)) {
            __atomic_store_n(&td_cancel_pending, 1, __ATOMIC_RELEASE);
            usleep(70000);
        }
        if (lz_bad_fd[fd]) {
            off_t at = lseek(fd, 0, SEEK_CUR);
            unsigned long long o = strtoull(getenv("LZ_SIM_BAD_OFF") ? getenv("LZ_SIM_BAD_OFF") : "0", NULL, 10);
            unsigned long long z = strtoull(getenv("LZ_SIM_BAD_LEN") ? getenv("LZ_SIM_BAD_LEN") : "0", NULL, 10);
            unsigned times = (unsigned)strtoul(getenv("LZ_SIM_BAD_TIMES") ? getenv("LZ_SIM_BAD_TIMES") : "0", NULL, 10);
            if (at >= 0 && (unsigned long long)at < o + z && (unsigned long long)at + l > o &&
                (!times || lz_bad_hits < times)) { ++lz_bad_hits; *r = 0; return (s32)0x8001002B; }
        }
    }
#endif
    ssize_t n = read(fd, b, l); if (n < 0) return (s32)0x8001002B; *r = (u64)n;
#ifdef LZ_TARGETED_HOST
    if (n > 0 && fd >= 0 && fd < 256) {
        if (td_fdtype[fd] == 1 && td_seeked[fd] && fd == td_held && getenv("LZ_TD_MISMATCH"))
            ((unsigned char *)b)[0] ^= 1;
        if (td_fdtype[fd] == 2 && td_sfo_opens > 1 && getenv("LZ_TD_MEDIA_CHANGE"))
            ((unsigned char *)b)[n-1] ^= 1;
    }
#endif
#ifdef LZ_RECOVERY_ACQUISITION
    const char *corrupt = getenv("LZ_SIM_CORRUPT_LOGICAL_READBACK");
    if (fd == g_logical_read_fd && n > 0 && corrupt && !g_logical_corrupted &&
        (strcmp(corrupt, "until-recopy") || g_logical_old_candidate)) {
        ((unsigned char *)b)[0] ^= 1; g_logical_corrupted = 1;
    }
#endif
    return 0;
}
s32 sysLv2FsWrite(s32 fd, const void *b, u64 l, u64 *w) {
#ifdef LZ_RECOVERY_ACQUISITION
    const char needle[] = "\"status\":\"COMPLETE\"";
    u64 i;
    const char *fail_write = getenv("LZ_SIM_IMAGE_WRITE_FAIL_AFTER");
    const char *fail_logical = getenv("LZ_SIM_LOGICAL_WRITE_FAIL_AFTER");
    if (fd == g_image_fd && fail_write && g_image_writes++ >= (unsigned)strtoul(fail_write, NULL, 10)) {
        *w = 0; return (s32)0x8001002B;
    }
    if (fd == g_logical_fd && fail_logical && g_logical_writes++ >= (unsigned)strtoul(fail_logical, NULL, 10)) {
        *w = 0; return (s32)0x8001002B;
    }
    if (fd == g_json_payload_fd)
        for (i = 0; i + sizeof(needle) - 1 <= l; ++i)
            if (!memcmp((const char *)b + i, needle, sizeof(needle) - 1)) g_payload_complete = 1;
#endif
    { ssize_t n = write(fd, b, l); if (n < 0) return (s32)0x8001002B; *w = (u64)n;
#ifdef LZ_RECOVERY_ACQUISITION
      if (fd == g_logical_fd && getenv("LZ_SIM_CANCEL_LOGICAL_WRITE") &&
          !__atomic_load_n(&g_logical_cancel_sent, __ATOMIC_ACQUIRE)) {
          __atomic_store_n(&g_logical_cancel_pending, 1, __ATOMIC_RELEASE);
          usleep(50000);
      }
#endif
      return 0; }
}
s32 sysLv2FsStat(const char *path, sysFSStat *st) { char p[1024]; struct stat s; map(path, p, sizeof(p)); if (stat(p, &s)) return (s32)0x80010006; memset(st, 0, sizeof(*st)); st->st_mode = S_ISDIR(s.st_mode) ? 0040000 : 0100000; st->st_size = (u64)s.st_size; st->st_mtime_ = s.st_mtime; return 0; }
s32 sysLv2FsFStat(s32 fd, sysFSStat *st) { struct stat s; if (fstat(fd, &s)) return (s32)0x80010006; memset(st, 0, sizeof(*st)); st->st_mode = S_ISDIR(s.st_mode) ? 0040000 : 0100000; st->st_size = (u64)s.st_size; st->st_mtime_ = s.st_mtime; return 0; }
s32 sysLv2FsMkdir(const char *path, s32 mode) { char p[1024]; map(path, p, sizeof(p)); return mkdir(p, (mode_t)mode) ? (s32)0x80010006 : 0; }
s32 sysLv2FsRmdir(const char *path) { char p[1024]; map(path, p, sizeof(p)); return rmdir(p) ? (s32)0x80010006 : 0; }
s32 sysLv2FsRename(const char *a, const char *b) {
    char p[1024], q[1024];
#ifdef LZ_RECOVERY_ACQUISITION
    if (getenv("LZ_SIM_FAIL_LOGICAL_RENAME") && strstr(b, "/GAMES/")) {
        fprintf(stderr, "SIM logical finalize rename failure\n");
        return (s32)0x8001002B;
    }
#endif
    map(a, p, sizeof(p)); map(b, q, sizeof(q)); return rename(p, q) ? (s32)0x80010006 : 0;
}
s32 sysLv2FsUnlink(const char *a) {
    char p[1024];
#ifdef LZ_RECOVERY_ACQUISITION
    if (getenv("LZ_SIM_FAIL_LOCK_UNLINK") && strstr(a, "/.lazarus-recovery.lock")) {
        fprintf(stderr, "SIM lock unlink failure\n");
        return (s32)0x8001002B;
    }
    if (getenv("LZ_SIM_FAIL_LOGICAL_FINALIZE") && strstr(a, "/LAZARUS_INCOMPLETE.txt")) {
        fprintf(stderr, "SIM logical final marker unlink failure\n");
        return (s32)0x8001002B;
    }
#endif
    map(a, p, sizeof(p)); return unlink(p) ? (s32)0x80010006 : 0;
}
s32 sysLv2FsFsync(s32 fd) {
#ifdef LZ_RECOVERY_ACQUISITION
    const char *failure = getenv("LZ_SIM_COMPLETE_MARKER_FAILURE");
    if (fd == g_image_fd && getenv("LZ_SIM_FAIL_IMAGE_SYNC")) return (s32)0x8001002B;
    if (fd == g_complete_marker_fd && failure && !strcmp(failure, "sync"))
        return (s32)0x8001002B;
#endif
    return fsync(fd) ? (s32)0x8001002B : 0;
}
#ifdef LZ_NARM_HOST
s32 sysLv2FsFtruncate(s32 fd, u64 size) { return ftruncate(fd,(off_t)size) ? (s32)0x8001002B : 0; }
#endif
s32 sysLv2FsLSeek64(s32 fd, u64 off, s32 whence, u64 *pos)
{
    off_t r = lseek(fd, (off_t)off, whence);
    if (r < 0) return (s32)0x8001002B;
    *pos = (u64)r;
#ifdef LZ_TARGETED_HOST
    if (fd >= 0 && fd < 256 && td_fdtype[fd] == 1) {
        td_seeked[fd] = 1;
        if (!td_bad_seek && getenv("LZ_TD_WRONG_SEEK")) { td_bad_seek = 1; ++*pos; }
    }
#endif
    return 0;
}
#if defined(LZ_RECOVERY_ACQUISITION) || defined(LZ_LAZARUS_HOST)
static DIR *g_dirs[32];
s32 sysFsOpendir(const char *path, s32 *fd)
{
    char p[1024]; int i; DIR *d;
    map(path, p, sizeof(p)); d = opendir(p); if (!d) return (s32)0x80010006;
    for (i = 0; i < 32; ++i) if (!g_dirs[i]) { g_dirs[i] = d; *fd = i; return 0; }
    closedir(d); return (s32)0x8001002B;
}
s32 sysFsReaddir(s32 fd, sysFSDirent *out, u64 *n)
{
    struct dirent *d;
    if (fd < 0 || fd >= 32 || !g_dirs[fd]) return (s32)0x8001002B;
    d = readdir(g_dirs[fd]); *n = d ? 1 : 0;
    if (d) { snprintf(out->d_name, sizeof(out->d_name), "%s", d->d_name); out->d_type = d->d_type; out->d_namlen = (unsigned char)strlen(d->d_name); }
    return 0;
}
s32 sysFsClosedir(s32 fd)
{
    int rc;
    if (fd < 0 || fd >= 32 || !g_dirs[fd]) return (s32)0x8001002B;
    rc = closedir(g_dirs[fd]); g_dirs[fd] = NULL; return rc;
}
s32 sysLv2FsOpenDir(const char *path, s32 *fd) { return sysFsOpendir(path, fd); }
s32 sysLv2FsReadDir(s32 fd, sysFSDirent *out, u64 *n) { return sysFsReaddir(fd, out, n); }
s32 sysLv2FsCloseDir(s32 fd) { return sysFsClosedir(fd); }
#endif
#ifdef LZ_RECOVERY_ACQUISITION
s32 sysFsGetFreeSize(const char *path, u32 *block, u64 *freeblocks)
{
    char p[1024]; struct statvfs st;
    const char *drop = getenv("LZ_SIM_SPACE_DROP_AFTER");
    if (getenv("LZ_SIM_FAIL_SPACE")) return (s32)0x8001002B;
    if (drop && g_space_queries++ >= (unsigned)strtoul(drop, NULL, 10)) {
        *block = 1; *freeblocks = 0; return 0;
    }
    map(path, p, sizeof(p));
    if (statvfs(p, &st)) return (s32)0x80010006;
    *block = (u32)st.f_frsize; *freeblocks = st.f_bavail; return 0;
}
uint32_t lzr_fs_raw_free_pair(const char *path, uint64_t *first, uint64_t *second)
{
    u32 block = 0; u64 blocks = 0; s32 rc = sysFsGetFreeSize(path, &block, &blocks);
    *first = 0; *second = rc ? 0 : (uint64_t)block * blocks;
    return (uint32_t)rc;
}
#endif

/* ---------- pad script ---------- */
static const char *g_script; static int g_idle, g_release, g_wait_engine, g_done_frames;
s32 ioPadInit(u32 m) { hs_maybe_hang("padinit"); g_script = getenv("LZ_SIM_SCRIPT"); if (!g_script) g_script = ""; return 0; }
s32 ioPadEnd(void) { return 0; }
s32 ioPadGetInfo(padInfo *i) { memset(i, 0, sizeof(*i)); i->max = 7; i->connected = 1; i->status[0] = 1; return 0; }
s32 ioPadGetData(u32 port, padData *d)
{
    memset(d, 0, sizeof(*d));
    d->len = 8;
#if defined(LZ_TARGETED_HOST) || defined(LZ_NARM_HOST)
    if (__atomic_exchange_n(&td_cancel_pending, 0, __ATOMIC_ACQ_REL)) {
        d->BTN_CIRCLE = 1; g_release = 1; return 0;
    }
#endif
#ifdef LZ_RECOVERY_ACQUISITION
    if (__atomic_exchange_n(&g_logical_cancel_pending, 0, __ATOMIC_ACQ_REL) &&
        !__atomic_load_n(&g_logical_cancel_sent, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&g_logical_cancel_sent, 1, __ATOMIC_RELEASE);
        d->BTN_CIRCLE = 1; g_release = 1; return 0;
    }
#endif
    if (g_release) { g_release = 0; return 0; }
    if (g_idle > 0) { g_idle--; return 0; }
    if (g_wait_engine) { if (g_threads_running > 0) return 0; g_wait_engine = 0; g_idle = 2; return 0; }
    while (*g_script == ' ') g_script++;
    if (!*g_script) {                       /* script exhausted: ask the app to quit via the XMB event */
        if (++g_done_frames == 60 && !g_exit_event) g_exit_event = 1;
        return 0;
    }
    switch (*g_script++) {
    case 'X': d->BTN_CROSS = 1; g_release = 1; break;
    case 'O': d->BTN_CIRCLE = 1; g_release = 1; break;
    case 'S': d->BTN_SQUARE = 1; g_release = 1; break;
    case 'T': d->BTN_TRIANGLE = 1; g_release = 1; break;
    case 'B': d->BTN_START = 1; g_release = 1; break;
    case 'U': d->BTN_UP = 1; g_release = 1; break;
    case 'D': d->BTN_DOWN = 1; g_release = 1; break;
#ifdef LZ_NARM_HOST
    case 'L': d->BTN_LEFT = 1; g_release = 1; break;
    case 'G': d->BTN_RIGHT = 1; g_release = 1; break;
#endif
    case 'R': g_wait_engine = 1; break;
    case 'E': if (!g_exit_event) g_exit_event = 1; break;
    case 'M': g_menu_event = 1; break;
    case 'N': g_menu_event = 2; break;
    case 'W': g_idle = (int)strtol(g_script, (char **)&g_script, 10); break;
    default: break;
    }
    return 0;
}

#ifndef HS_NO_BACKEND
/* ---------- lz_ps3 replacement over the mock backend ---------- */
static lz_mock g_mock;
static volatile int g_cancel;
static int (*g_mock_cancel)(void *);
static int sim_cancel(void *self) { return g_cancel || (g_mock_cancel && g_mock_cancel(self)); }
static u32 (*g_mock_read)(void *, u64, u32, u8 *, u32 *);
/* Real-time pacing so the UI sees a run in progress (2 ms per read; the mock clock stays virtual). */
static uint32_t (*g_mock_fread)(void *, int32_t, uint64_t, uint8_t *, uint32_t, uint32_t *);
static uint32_t sim_fread(void *self, int32_t h, uint64_t off, uint8_t *buf, uint32_t len, uint32_t *got)
{
    static int count;
    const char *hang = getenv("LZ_SIM_HANG_FREAD");   /* power cut inside the Nth startup-file chunk */
    if (hang && ++count == atoi(hang)) { fprintf(stderr, "SIM: power cut inside file chunk %d\n", count); _exit(86); }
    usleep(300);
    return g_mock_fread(self, h, off, buf, len, got);
}

static u32 sim_read(void *self, u64 lba, u32 n, u8 *buf, u32 *got)
{
    static int count;
    const char *h = getenv("LZ_SIM_HANG_READ");   /* power cut inside the Nth sector read */
    if (h && ++count == atoi(h)) { fprintf(stderr, "SIM: power cut inside read %d\n", count); _exit(86); }
    usleep(2000);
    return g_mock_read(self, lba, n, buf, got);
}
void lz_ps3_init(lz_backend *be)
{
    const char *s = getenv("LZ_SIM_SCENARIO");
    int i, sc = MOCK_HEALTHY;
    for (i = 0; s && i < MOCK__COUNT; i++) if (!strcmp(s, mock_scenario_name((mock_scenario)i))) sc = i;
    lz_mock_init(&g_mock, be, (mock_scenario)sc);
    be->max_read_sectors = 32; /* Match the real PS3 backend's implemented 64-KiB cap. */
    g_mock_cancel = be->cancel_requested;
    be->cancel_requested = sim_cancel;
    g_mock_read = be->read_sectors;
    if (be->read_sectors) be->read_sectors = sim_read;
    g_mock_fread = be->file_read;
    if (be->file_read) be->file_read = sim_fread;
}
void lz_ps3_set_cancel(int on) { g_cancel = on; }
const char *lz_ps3_atapi_transport(void) { return "host-sim"; }
int lz_ps3_bdvd_mounted(void)
{
    lz_backend be; lz_mock m; int d = 0;
    lz_mock_init(&m, &be, g_mock.sc);
    return be.path_exists(be.self, "/dev_bdvd/PS3_GAME", &d) == 0;
}
#endif /* HS_NO_BACKEND */
