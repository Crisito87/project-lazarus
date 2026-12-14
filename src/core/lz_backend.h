/* Project Lazarus - backend interface.
 *
 * The backend is the ONLY place that touches the console. It exposes read-only operations and has,
 * by construction, no write, eject, authentication, key or firmware entry points. ATAPI packets are
 * always routed through lz_atapi_exec() (lz_atapi.c), which enforces the opcode allow-list before
 * calling backend->atapi.
 *
 * Every function returns 0 on success or an lv2/Lazarus error code (lz_types.h).
 * A backend may leave any pointer NULL: the core then reports the test as UNSUPPORTED.
 */
#ifndef LZ_BACKEND_H
#define LZ_BACKEND_H

#include "lz_types.h"

typedef enum { LZ_DIR_NONE = 0, LZ_DIR_IN = 1 } lz_dir;  /* there is deliberately no OUT direction */

typedef struct {
    uint64_t sector_count;
    uint32_t sector_size;
} lz_devinfo;

/* Homebrew payload, from syscall 8 opcode 0x7000 ONLY (D-023). Opcodes 0x7FFF, 0x1337 and 0x1339 are
 * never issued: on Cobra/Mamba an unimplemented opcode becomes an LV1 memory peek. */
typedef struct {
    int      answered;          /* rc 0 with a non-zero version word */
    uint32_t version_word;      /* only when answered */
    uint8_t  payload_version;   /* low byte of the word */
    uint16_t kernel_build;      /* bits 8-23, e.g. 0x0482 (layout per Mamba MAKE_VERSION, [SRC]) */
    uint32_t query_rc;          /* 0, CELL_ENOSYS, LZ_E_NO_DATA or LZ_E_WITHHELD: never another raw value */
} lz_hbenv;

/* Classifies the raw reply of syscall 8 / 0x7000. A reply other than 0 or ENOSYS may be memory content
 * returned by a payload's fallback path, so it is replaced by LZ_E_WITHHELD and never stored. */
void lz_hb_from_reply(int32_t rc, uint32_t version_word, lz_hbenv *out);

typedef struct lz_backend {
    const char *name;   /* "ps3-lv2" or "mock:<scenario>" */

    /* Environment (read-only queries). */
    uint32_t (*read_text_file)(void *self, const char *path, char *buf, size_t cap, size_t *len);
    uint32_t (*homebrew_env)(void *self, lz_hbenv *out);

    /* BD drive: storage device 0x101000000000006 only. */
    uint32_t (*drive_open)(void *self);
    void     (*drive_close)(void *self);
    uint32_t (*drive_info)(void *self, lz_devinfo *out);
    uint32_t (*device_type)(void *self, uint32_t *type);                       /* 604 / 0x11 */
    uint32_t (*cobra_disc_type)(void *self, uint32_t *real, uint32_t *eff, uint32_t *fake);
    uint32_t (*atapi)(void *self, const uint8_t cdb[12], uint8_t *buf, uint32_t len, lz_dir dir);
    uint32_t (*read_sectors)(void *self, uint64_t lba, uint32_t count, uint8_t *buf, uint32_t *nread);
    uint32_t max_read_sectors; /* 0 = no extra backend limit; otherwise per-command transfer cap */

    /* Native filesystem view. */
    uint32_t (*path_exists)(void *self, const char *path, int *is_dir);
    uint32_t (*read_file)(void *self, const char *path, uint8_t *buf, size_t cap, size_t *len);
    /* Read-only streaming of one file at a time (F2 startup files). The data passes through the
     * console's own filesystem path, is checked and hashed in memory, and is never stored. */
    uint32_t (*file_open)(void *self, const char *path, int32_t *h, uint64_t *size);
    uint32_t (*file_read)(void *self, int32_t h, uint64_t off, uint8_t *buf, uint32_t len, uint32_t *got);
    void     (*file_close)(void *self, int32_t h);

    /* Services. */
    uint64_t (*now_us)(void *self);
    void     (*sleep_ms)(void *self, uint32_t ms);
    int      (*cancel_requested)(void *self);     /* polled between every operation */
    /* Optional synchronous notification: aggregate logging only during a sequential sweep.
     * No new I/O transport, thread or cancellation semantics. */
    void     (*stream_mode)(void *self, int active);

    void *self;
} lz_backend;

#endif
