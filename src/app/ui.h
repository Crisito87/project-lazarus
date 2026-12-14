/* Project Lazarus - minimal text UI on the RSX framebuffer (CPU-rendered, double-buffered). */
#ifndef LZ_UI_H
#define LZ_UI_H

#include <stdint.h>

#define COL_BG      0x00020704u
#define COL_TEXT    0x00B9E8C2u
#define COL_DIM     0x007BAB86u
#define COL_TITLE   0x00D4FFDDu
#define COL_ACCENT  0x005BFF89u
#define COL_PASS    0x0050D070u
#define COL_FAIL    0x00F05050u
#define COL_UNKNOWN 0x00F0D040u
#define COL_UNSUP   0x00A6BBAAu
#define COL_SEL     0x00183B25u
#define COL_WARN    0x00F0A040u

enum { UI_STAGE_RSX, UI_STAGE_VIDEO_STATE, UI_STAGE_VIDEO_CFG, UI_STAGE_BUFFERS, UI_STAGE__N };
int  ui_init(void);         /* 0 on success; runs every stage in order */
int  ui_init_stage(int stage);              /* one stage; 0 on success, negative step code otherwise */
const char *ui_init_stage_name(int stage);
void ui_mode(int *w, int *h);               /* framebuffer size after UI_STAGE_VIDEO_STATE */
int  ui_flip_wait_bounded(unsigned max_us); /* 0 flip done / none pending, -1 still pending */
void ui_shutdown(void);
void ui_set_background(uint32_t color);   /* default COL_BG */
int  ui_cols(void);
int  ui_rows(void);
void ui_begin(void);        /* wait for the previous flip, clear the back buffer */
void ui_end(void);          /* queue a flip */
void ui_fill_row(int row, int col, int width, uint32_t color);
void ui_hline(int row, uint32_t color);   /* thin rule across the middle of a text row */
void ui_text(int col, int row, uint32_t color, const char *s);
void ui_textf(int col, int row, uint32_t color, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
/* Word-wraps s into width columns starting at (col,row), at most max_rows lines. Returns lines used. */
int  ui_wrap(int col, int row, int width, int max_rows, uint32_t color, const char *s);
void ui_bar(int col, int row, int width, uint32_t done, uint32_t total, uint32_t color);

#endif
