#ifndef LAZARUS_NARM_H
#define LAZARUS_NARM_H
#include <stddef.h>
#include <stdint.h>

#define NA_IO_MAX 65536u
#define NA_MAX_CELLS 262144u
#define NA_HDR 384u
#define NA_REC 128u
#define NA_PATH 192u
#define NA_DIGEST 32u
#define NA_REP_LOGICAL 1u
#define NA_MODE_PACK 0u   /* NARM/1 layout: append-only pack, export copies to output */
#define NA_MODE_DIRECT 1u /* NARM/2: verified bytes live at their natural offset in the
                           * staged output (NA_PACK); evidence variants append past EOF */
#define NA_BATCH 512u     /* NARM/2 grouped commit: records per journal batch */

enum na_state { NA_UNREAD, NA_ACQUIRED, NA_VERIFIED, NA_FAILED, NA_UNCERTAIN, NA_CONFLICT };
enum na_status { NA_OK, NA_PARTIAL, NA_CANCEL, NA_LIMIT, NA_CORRUPT, NA_IDENTITY,
                 NA_STORAGE, NA_SYNC, NA_SPACE, NA_OUTPUT, NA_INVALID, NA_SOURCE_STOP };
enum na_read_status { NA_READ_OK, NA_READ_SHORT, NA_EOF, NA_SEEK_ERROR, NA_WRONG_SEEK,
                      NA_SOURCE_ERROR, NA_REOPEN_ERROR, NA_SOURCE_CANCEL };
enum na_file { NA_MAP, NA_PACK, NA_OUT };
#define NA_ABSENT (-1) /* size() only; distinct from an ordinary I/O failure */

struct na_identity {
    char title[16], revision[16], path[NA_PATH];
    uint64_t size, stamp;
    uint32_t representation;
    uint8_t fingerprint[NA_DIGEST];
};
struct na_policy {
    uint32_t block, quantum, granule, passes, per_cell, total;
    uint64_t pack_limit, reserve;
    uint32_t mode;   /* NA_MODE_*; nonzero mode or commit selects the NARM/2 journal */
    uint32_t commit; /* NARM/2: admitted source bytes between durable checkpoints */
};
struct na_read {
    uint64_t landed;
    uint32_t got, raw;
    enum na_read_status status;
    int landed_known;
};
struct na_ref {
    uint64_t at;
    uint32_t len;
    uint8_t sha[NA_DIGEST];
};
struct na_cell {
    struct na_ref ref, alternate;
    uint16_t attempts;
    uint8_t state, pass, damaged, hold;
};
struct na_progress {
    uint64_t expected, verified, conflict, current, pack, map, output, source_io, dest_read, dest_write, attempts;
    unsigned pass, finalized;
    uint64_t unread, failed, uncertain, reads_ok, read_errors, retries, retry_recovered;
    uint64_t commits, uncommitted, source_us, sync_us, verify_us;
    uint8_t sectors[32]; /* aggregate display bins, not on-disc sectors */
};
struct na_ops {
    void *ctx;
    int (*identity)(void *, struct na_identity *);
    struct na_read (*source)(void *, uint64_t, void *, uint32_t, int reopen);
    int (*size)(void *, enum na_file, uint64_t *);
    int (*read)(void *, enum na_file, uint64_t, void *, size_t, size_t *);
    int (*write)(void *, enum na_file, uint64_t, const void *, size_t, size_t *);
    int (*sync)(void *, enum na_file);
    int (*trim_map)(void *, uint64_t); /* only last incomplete journal record */
    int (*create_out)(void *); /* exclusive; never truncates */
    int (*reopen_out)(void *); /* read/write handle from same private directory */
    int (*free_bytes)(void *, uint64_t *);
    int (*cancel)(void *);
    void (*progress)(void *);
    uint64_t (*clock)(void *); /* optional monotonic microseconds, telemetry only */
};
struct na_job {
    struct na_ops ops;
    struct na_identity id;
    struct na_policy policy;
    struct na_cell *cells;
    uint32_t count, pass, cursor, pending, tried, admitted, attempts;
    unsigned pass_open, started, audit, observed, exporting, sealed, poisoned, reopen_next;
    unsigned faulted;
    uint64_t acquisition, session, map_end, pack_end, pack_size, out_size, requested, visited;
    uint64_t verified, conflict, source_io, dest_read, dest_write, last_landed;
    uint32_t last_raw, last_count;
    enum na_read_status last_status;
    enum na_status error;
    int raw_io;
    uint8_t previous[NA_DIGEST], final_sha[NA_DIGEST];
    uint8_t *buffer, *check;
    uint32_t capacity;
    /* NARM/2 */
    unsigned version, direct;
    uint8_t *batch;
    uint32_t batched;
    uint64_t map_durable, since_commit, commits;
    uint64_t reads_ok, read_errors, retries, retry_recovered, t_source, t_sync, t_verify;
    unsigned rounds;     /* journaled retry rounds (NARM/2): attempt quotas scale with rounds+1 */
    unsigned pass_cap;   /* caller: stop (NA_LIMIT) before opening a pass above this; 0 = none */
    unsigned want_md5;   /* caller: also MD5 the direct readback (IRD-style comparison) */
    uint8_t final_md5[16];
};

/* Caller owns isolated job files and supplies scratch (two spans of capacity).
 * No optical mutation, allocation based on unchecked map fields or publish
 * rename. Call na_close on every opened/failed job before reusing the object. */
enum na_status na_open(struct na_job *, const struct na_ops *, const struct na_policy *,
                       uint64_t acquisition, uint64_t session, int create,
                       void *buffer, void *check, uint32_t capacity);
void na_close(struct na_job *);
enum na_status na_recover(struct na_job *, uint32_t invocation_ops);
enum na_status na_audit(struct na_job *, uint32_t index);
/* NARM/2: open a new bounded retry round for unresolved cells once passes are exhausted.
 * Verified and conflicting cells are untouched; history is kept. */
enum na_status na_round(struct na_job *);
int na_exhausted(const struct na_job *);
enum na_status na_export(struct na_job *);
enum na_status na_verify_output(struct na_job *);
void na_snapshot(const struct na_job *, struct na_progress *, int map_bins);
const char *na_status_name(enum na_status);
const char *na_read_name(enum na_read_status);
int na_same_identity(const struct na_identity *, const struct na_identity *);
#endif
