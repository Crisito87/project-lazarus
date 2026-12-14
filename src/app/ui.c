/* Project Lazarus - minimal text UI. Written from the PSL1GHT API documentation (rsx.h, gcm_sys.h,
 * video.h); no sample code is reused. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <malloc.h>
#include <unistd.h>
#include <rsx/rsx.h>
#include <rsx/gcm_sys.h>
#include <sysutil/video.h>
#include <sys/systime.h>
#include <lv2/systime.h>
#include "ui.h"
#include "font/lz_font.h"

#define HOST_SIZE  (1024 * 1024)
#define CB_SIZE    0x80000

static gcmContextData *ctx;
static void *host_mem;
static uint32_t *fb[2];
static uint32_t fb_off[2];
static int W, H, PITCH, cur, flip_pending;
static int gw, gh, gbpr, mx, my, cols, rows;
static const unsigned char *glyphs;
static uint32_t bg = COL_BG;

static void wait_flip(void)
{
    if (!flip_pending) return;
    while (gcmGetFlipStatus() != 0) sysUsleep(200);
    gcmResetFlipStatus();
    flip_pending = 0;
}

/* Initialisation is split into stages so the startup diagnostic can log each one before and after
 * it runs. ui_init() runs them all in the same order as v0.1. */
static videoState g_vst;

const char *ui_init_stage_name(int stage)
{
    switch (stage) {
    case UI_STAGE_RSX:        return "rsx_init";
    case UI_STAGE_VIDEO_STATE: return "video_state";
    case UI_STAGE_VIDEO_CFG:  return "video_configure";
    case UI_STAGE_BUFFERS:    return "framebuffers";
    default:                  return "?";
    }
}

int ui_init_stage(int stage)
{
    videoConfiguration vc;
    videoResolution res;
    int i;

    switch (stage) {
    case UI_STAGE_RSX:
        host_mem = memalign(1024 * 1024, HOST_SIZE);
        if (!host_mem) return -1;
        if (rsxInit(&ctx, CB_SIZE, HOST_SIZE, host_mem) != 0 || !ctx) return -2;
        return 0;
    case UI_STAGE_VIDEO_STATE:
        if (videoGetState(0, 0, &g_vst) != 0) return -3;
        if (videoGetResolution(g_vst.displayMode.resolution, &res) != 0) return -4;
        W = res.width; H = res.height; PITCH = W * 4;
        return 0;
    case UI_STAGE_VIDEO_CFG:
        memset(&vc, 0, sizeof(vc));
        vc.resolution = g_vst.displayMode.resolution;
        vc.format = VIDEO_BUFFER_FORMAT_XRGB;
        vc.aspect = g_vst.displayMode.aspect;
        vc.pitch = PITCH;
        if (videoConfigure(0, &vc, NULL, 0) != 0) return -5;
        return 0;
    case UI_STAGE_BUFFERS:
        gcmSetFlipMode(GCM_FLIP_VSYNC);
        for (i = 0; i < 2; i++) {
            fb[i] = (uint32_t *)rsxMemalign(64, (uint32_t)(PITCH * H));
            if (!fb[i]) return -6;
            if (rsxAddressToOffset(fb[i], &fb_off[i]) != 0) return -7;
            gcmSetDisplayBuffer((u8)i, fb_off[i], (u32)PITCH, (u32)W, (u32)H);
        }
        gcmResetFlipStatus();
        flip_pending = 0;
        cur = 0;
        if (H >= 720) { gw = LZ_FONT_LARGE_W; gh = LZ_FONT_LARGE_H; gbpr = LZ_FONT_LARGE_BPR; glyphs = &lz_font_large[0][0]; }
        else          { gw = LZ_FONT_SMALL_W; gh = LZ_FONT_SMALL_H; gbpr = LZ_FONT_SMALL_BPR; glyphs = &lz_font_small[0][0]; }
        mx = W / 20; my = H / 20;                      /* 5% overscan-safe margins */
        cols = (W - 2 * mx) / gw;
        rows = (H - 2 * my) / gh;
        return 0;
    default:
        return -100;
    }
}

int ui_init(void)
{
    int s, rc;
    for (s = 0; s < UI_STAGE__N; s++)
        if ((rc = ui_init_stage(s)) != 0) return rc;
    return 0;
}

void ui_mode(int *w, int *h) { *w = W; *h = H; }

/* Polls the flip status (a read of RSX-reported state, not a blocking system call) for at most
 * max_us. Returns 0 when no flip is pending, -1 if the flip has still not completed. */
int ui_flip_wait_bounded(unsigned max_us)
{
    u64 t0;
    if (!flip_pending) return 0;
    t0 = (u64)sysGetSystemTime();
    while (gcmGetFlipStatus() != 0) {
        if ((u64)sysGetSystemTime() - t0 > max_us) return -1;
        sysUsleep(200);
    }
    gcmResetFlipStatus();
    flip_pending = 0;
    return 0;
}

void ui_shutdown(void)
{
    wait_flip();
    if (ctx) rsxFinish(ctx, 1);
}

void ui_set_background(uint32_t color) { bg = color; }
int ui_cols(void) { return cols; }
int ui_rows(void) { return rows; }

void ui_begin(void)
{
    uint32_t *p;
    int n;
    wait_flip();
    p = fb[cur];
    for (n = (PITCH / 4) * H; n > 0; n--) *p++ = bg;
}

void ui_end(void)
{
    gcmSetFlip(ctx, (u8)cur);
    rsxFlushBuffer(ctx);
    gcmSetWaitFlip(ctx);
    flip_pending = 1;
    cur ^= 1;
}

void ui_fill_row(int row, int col, int width, uint32_t color)
{
    int y, x, x0 = mx + col * gw, y0 = my + row * gh, x1 = x0 + width * gw;
    if (row < 0 || row >= rows) return;
    if (x1 > W - mx) x1 = W - mx;
    for (y = y0; y < y0 + gh; y++) {
        uint32_t *line = fb[cur] + y * (PITCH / 4);
        for (x = x0; x < x1; x++) line[x] = color;
    }
}

void ui_hline(int row, uint32_t color)
{
    int y, x, t = gh / 10 ? gh / 10 : 1, y0 = my + row * gh + gh / 2 - t / 2;
    if (row < 0 || row >= rows) return;
    for (y = y0; y < y0 + t; y++) {
        uint32_t *line = fb[cur] + y * (PITCH / 4);
        for (x = mx; x < W - mx; x++) line[x] = color;
    }
}

static void glyph(int px, int py, unsigned char c, uint32_t color)
{
    const unsigned char *g;
    int y, x;
    if (c < 0x20 || c > 0x7E) c = '?';
    g = glyphs + (size_t)(c - 0x20) * gbpr * gh;
    for (y = 0; y < gh; y++) {
        uint32_t *line = fb[cur] + (py + y) * (PITCH / 4) + px;
        for (x = 0; x < gw; x++)
            if (g[y * gbpr + (x >> 3)] & (0x80 >> (x & 7))) line[x] = color;
    }
}

#ifdef LZ_UNIFIED_HOST
#include <stdlib.h>
/* Host simulator only (never in a PS3 build): LZ_SIM_TEXT=<file> records each text line drawn as
 * "row|text", so tests can check what the screen said. */
static void sim_text(int row, const char *s)
{
    static FILE *f; static int tried;
    if (!tried) { const char *p = getenv("LZ_SIM_TEXT"); tried = 1; if (p) f = fopen(p, "a"); }
    if (f) { fprintf(f, "%d|%s\n", row, s); fflush(f); }
}
#endif

void ui_text(int col, int row, uint32_t color, const char *s)
{
    if (row < 0 || row >= rows) return;
#ifdef LZ_UNIFIED_HOST
    sim_text(row, s);
#endif
    for (; *s && col < cols; s++, col++)
        if (col >= 0) glyph(mx + col * gw, my + row * gh, (unsigned char)*s, color);
}

void ui_textf(int col, int row, uint32_t color, const char *fmt, ...)
{
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    ui_text(col, row, color, b);
}

int ui_wrap(int col, int row, int width, int max_rows, uint32_t color, const char *s)
{
    char line[256];
    int used = 0;
    if (width > (int)sizeof(line) - 1) width = sizeof(line) - 1;
    while (*s && used < max_rows) {
        int n = 0, brk = -1;
        while (*s == ' ') s++;
        while (s[n] && s[n] != '\n' && n < width) { if (s[n] == ' ') brk = n; n++; }
        if (s[n] && s[n] != '\n' && s[n] != ' ' && brk > 0) n = brk;
        memcpy(line, s, n); line[n] = 0;
        ui_text(col, row + used, color, line);
        used++;
        s += n;
        if (*s == '\n') s++;
    }
    return used;
}

void ui_bar(int col, int row, int width, uint32_t done, uint32_t total, uint32_t color)
{
    int fill = total ? (int)((uint64_t)done * width / total) : 0;
    ui_fill_row(row, col, width, COL_SEL);
    if (fill > 0) ui_fill_row(row, col, fill, color);
}
