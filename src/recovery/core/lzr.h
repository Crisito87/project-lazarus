/*
 * Lazarus Recovery v0.1 - portable C99 public contract.
 * Owner-authorized original code; licensing remains pending owner approval.
 *
 * No PS3 headers, optical writes, authentication, keys or Cobra-origin probes.
 * UI/platform and portable engine share this header; lz_backend stays read-only.
 */
#ifndef LZR_H
#define LZR_H

#include <stddef.h>
#include <stdint.h>
#include "lz_backend.h"

/* One compile-time application identity is shared by serializer, validator and
 * platform reference lookup. The standalone default remains unchanged. */
#ifdef LZ_RECOVERY_ACQUISITION
#define LZR_APP_VERSION       "0.2-exp"
#define LZR_TITLE_ID          "LAZR00004"
#else
#define LZR_APP_VERSION       "0.1-experimental-r1"
#define LZR_TITLE_ID          "LAZR00003"
#endif
#define LZR_REPORT_SCHEMA     "lazarus-recovery/1"
#define LZR_REFERENCE_HEADER  "# lazarus-reference/2"
#define LZR_RAW_REPRESENTATION "raw_on_disc_sectors_2048"
#define LZR_SECTOR_BYTES      2048u
#define LZR_READ_SECTORS      32u
#define LZR_BUFFER_BYTES      65536u
#define LZR_PART_BYTES        UINT64_C(1073741824)
#define LZR_HDD_RESERVE_BYTES UINT64_C(1073741824)
#define LZR_USB_RESERVE_BYTES UINT64_C(67108864)
#define LZR_CHECKPOINT_BYTES  UINT64_C(8388608)
#define LZR_CHECKPOINT_BUDGET_DEFAULT 256u
#define LZR_CHECKPOINT_BUDGET_MAX     512u
#define LZR_MAX_RETRIES       3u
#define LZR_JOB_TOKEN_CAP     64u
#define LZR_REFERENCE_MAX     16384u
#define LZR_REPORT_MAX        16384u

#define LZR_E_CAPACITY        UINT32_C(0xEA010001)
#define LZR_E_SOURCE_CHANGED  UINT32_C(0xEA010002)
#define LZR_E_SPACE           UINT32_C(0xEA010003)
#define LZR_E_OVERFLOW        UINT32_C(0xEA010004)
#define LZR_E_SHORT_READ      UINT32_C(0xEA010005)
#define LZR_E_BAD_TRANSFER    UINT32_C(0xEA010006)
#define LZR_E_REFERENCE       UINT32_C(0xEA010007)
#define LZR_E_BUFFER          UINT32_C(0xEA010008)
#define LZR_E_READBACK        UINT32_C(0xEA010009)

typedef uintptr_t lzr_handle; /* Opaque; zero is not an invalid-handle sentinel. */

typedef struct {
    uint64_t lba;
    uint32_t count;           /* Zero means no range; otherwise at most 32. */
} lzr_range;

typedef struct {
    uint64_t sector_count;   /* Agreed capacity, sector size must be 2048. */
    uint32_t sector_size;
    int devinfo_valid;
    uint64_t devinfo_sectors;
    int read_capacity_valid;
    uint64_t read_capacity_sectors;
    int title_id_known;
    int revision_known;
    char title_id[16];
    char revision[16];       /* SFO DISC_VERSION, not APP_VER; no invented default. */
    char title[128];
} lzr_identity;

typedef enum {
    LZR_PHASE_IDLE = 0,
    LZR_PHASE_REVALIDATE,
    LZR_PHASE_PREFLIGHT,
    LZR_PHASE_INITIAL_METADATA,
    LZR_PHASE_READ,
    LZR_PHASE_BACKOFF,
    LZR_PHASE_WRITE,
    LZR_PHASE_CHECKPOINT,
    LZR_PHASE_FINALIZE,
    LZR_PHASE_READBACK,
    LZR_PHASE_DONE
} lzr_phase;

/* Most recently entered synchronous operation, published immediately before
 * the call. It is not a heartbeat or proof that the operation is blocked.
 * The UI must copy snapshots under its existing synchronization. */
typedef enum {
    LZR_STAGE_NONE = 0,
    LZR_STAGE_SOURCE_OPEN,
    LZR_STAGE_SOURCE_IDENTIFY,
    LZR_STAGE_SPACE,
    LZR_STAGE_JOB_CREATE,
    LZR_STAGE_METADATA,
    LZR_STAGE_READ,
    LZR_STAGE_PART_OPEN,
    LZR_STAGE_WRITE,
    LZR_STAGE_SYNC,
    LZR_STAGE_CLOSE,
    LZR_STAGE_JOB_CLOSE,
    LZR_STAGE_SOURCE_CLOSE
} lzr_stage;

typedef enum {
    LZR_STOP_NONE = 0,
    LZR_STOP_COMPLETE,
    LZR_STOP_CANCELLED,
    LZR_STOP_SOURCE_CHANGED,
    LZR_STOP_PREFLIGHT,
    LZR_STOP_READ_ERROR,
    LZR_STOP_WRITE_ERROR,
    LZR_STOP_METADATA_ERROR,
    LZR_STOP_FINALIZE_ERROR,
    LZR_STOP_READ_UNAVAILABLE
} lzr_stop;

typedef enum {
    LZR_READBACK_NOT_REQUESTED = 0,
    LZR_READBACK_UNSUPPORTED,
    LZR_READBACK_RUNNING,
    LZR_READBACK_EQUAL,
    LZR_READBACK_MISMATCH,
    LZR_READBACK_FAILED,
    LZR_READBACK_CANCELLED
} lzr_readback_status;

typedef enum {
    LZR_REF_ABSENT = 0,
    LZR_REF_INVALID,
    LZR_REF_INCOMPATIBLE,
    LZR_REF_NOT_COMPARED,
    LZR_REF_EQUAL,
    LZR_REF_DIFFERENT
} lzr_reference_status;

typedef struct {
    int valid;
    char title_id[16];
    char revision[16];
    uint64_t capacity_sectors;
    uint64_t raw_sectors;    /* Must equal capacity_sectors; full coverage, LBA 0. */
    char raw_sha256[65];
    char provenance[24];    /* Descriptive only, NEVER independent trust. */
    /* No trusted/verified flag: self-declarations cannot establish trust. */
} lzr_reference;

typedef struct {
    lzr_phase phase;
    lzr_stage stage;
    lzr_stop stop;
    uint64_t total_sectors;
    uint64_t total_bytes;
    uint64_t sectors_attempted; /* Unique sectors, not retry-expanded. */
    uint64_t sectors_resolved;  /* Complete successful optical requests. */
    uint64_t sectors_failed;    /* Exhausted block range, not exact bad sectors. */
    uint64_t sectors_unscanned; /* total - attempted. */
    lzr_range unresolved;      /* Attempted but not resolved/exhausted, e.g. cancel. */
    lzr_range failed;
    uint64_t bytes_read;       /* Accepted complete successful read requests. */
    uint64_t bytes_written;    /* Exact acknowledged sequential destination bytes. */
    uint64_t durable_bytes;    /* Last successful data-sync + metadata checkpoint. */
    uint64_t current_lba;
    lzr_range last_attempt;
    uint64_t read_calls;
    uint64_t read_errors;     /* Rejected logical attempts, not retry-expanded sectors. */
    uint64_t retries;
    uint64_t retry_resolved_blocks;
    uint32_t last_error;       /* Last nonzero error, including recovered errors. */
    uint32_t terminal_error;
    uint32_t part_index;
    uint64_t part_bytes;
    uint64_t elapsed_us;
    uint64_t read_us;
    uint64_t write_us;
    uint64_t sync_metadata_us;
    uint64_t hash_us;
    uint64_t backoff_us;
    uint64_t readback_bytes;
    uint64_t readback_us;
    lzr_readback_status readback_status;
    lzr_reference_status reference_status;
    int image_complete;
} lzr_progress;

typedef struct {
    void *self;
    /*
     * Worker-thread synchronous callbacks. publish() receives a temporary
     * snapshot: copy it before returning. No reentry into this job.
     * Platform must synchronize publication/UI snapshots (including uint64_t);
     * volatile alone is NOT C99 thread synchronization.
     */
    void (*publish)(void *, const lzr_progress *);
    int (*cancel_requested)(void *); /* Also used by standalone readback. */
    uint64_t (*now_us)(void *);      /* Optional readback monotonic clock. */
} lzr_observer;

typedef struct {
    char job_token[LZR_JOB_TOKEN_CAP]; /* Generated [A-Za-z0-9_-]+, not a path. */
    int destination_confirmed;
    uint64_t reserve_bytes;    /* Frontend selects HDD 1 GiB or USB 64 MiB. */
    uint32_t max_retries;      /* Additional attempts, 0..LZR_MAX_RETRIES. */
    uint32_t retry_backoff_ms; /* 0..1000; cancellation-polled slices <=50 ms. */
    uint32_t checkpoint_budget; /* 1..512 periodic checkpoints; default 256. */
    /*
     * Zero means production 1 GiB. Nonzero accepted ONLY in LZR_HOST_TEST
     * engine builds: sector-aligned, >=2048 and <=LZR_PART_BYTES.
     * Field always present so frontend/test builds share one record layout.
     */
    uint64_t test_part_bytes;
} lzr_options;

typedef struct {
    lzr_identity identity;    /* Fresh identity used for imaging. */
    lzr_progress progress;
    char job_token[LZR_JOB_TOKEN_CAP];
    int job_created;
    uint64_t part_limit_bytes;
    uint64_t reserve_bytes;
    uint64_t checkpoint_interval_bytes; /* Target; zero if not planned. */
    uint64_t checkpoint_window_bytes; /* Target + at most one read block - 1. */
    uint64_t available_before_bytes;
    uint64_t available_last_bytes;
    uint32_t part_count;     /* Includes a created empty/partial terminal part. */
    uint64_t prefix_bytes;   /* Hash covers exactly acknowledged bytes_written. */
    uint64_t whole_sector_prefix_bytes; /* Floor(prefix_bytes / 2048) * 2048. */
    char prefix_sha256[65];
    int full_sha256_valid;   /* Only after all data and required finalization. */
    char full_sha256[65];
    char readback_sha256[65];
    uint32_t readback_error;
    uint32_t metadata_error; /* Failure updating metadata, separate from data. */
    int final_json_committed;
    /*
     * No retained handles/pointers. Destination context and job token suffice
     * to reopen this job for same-session optional readback after run returns.
     */
} lzr_result;

typedef enum { LZR_META_JSON = 0, LZR_META_TXT } lzr_meta_kind;

typedef struct {
    void *self;
    /*
     * Context is bound to one explicitly selected/confirmed root:
     * /dev_hdd0/LAZARUS_RECOVERY or /dev_usb00N/LAZARUS_RECOVERY only.
     * PS3 platform validates allowlist, token, fixed filenames and confinement.
     * No /dev_bdvd, flash, arbitrary roots, overwrite or resume.
     *
     * All callbacks return uint32_t status (zero success), initialize output
     * counts even on failure, and are synchronous. No callback cancellation
     * or power-cut guarantees are implied.
     */
    uint32_t (*space)(void *, uint64_t *available_bytes);
    uint32_t (*job_create_exclusive)(
        void *, const char *token, lzr_handle *job);
    uint32_t (*part_open_exclusive)(
        void *, lzr_handle job, uint32_t index, lzr_handle *file);
    /*
     * Fixed image.raw.%03u names; minimum width, no truncation above 999.
     * write may report acknowledged bytes AND error: account/hash that prefix
     * then stop. Success with a short count is continued; zero progress fails.
     * Counts above requested fail; never zero-fill, skip, pad or retry an
     * errored write. An incomplete terminal fragment may be unaligned.
     */
    uint32_t (*write)(
        void *, lzr_handle file, const uint8_t *, uint32_t requested,
        uint32_t *written);
    uint32_t (*sync)(void *, lzr_handle file);
    uint32_t (*close)(void *, lzr_handle file);
    /*
     * Append an immutable, validated metadata generation for this job.
     * JSON is authoritative; text is a non-authoritative explanatory note.
     * Failed or ambiguous commits must not overwrite prior generations.
     * Takes the job token, not an open job handle: remains callable after
     * job_close so final JSON is committed only after critical closes succeed.
     * The platform validates that this token belongs to this session's job.
     * Success means these operations succeeded, NOT demonstrated namespace
     * power-loss durability/atomicity on PS3. No directory-fsync requirement.
     */
    uint32_t (*metadata_replace)(
        void *, const char *token, lzr_meta_kind, const char *, size_t length);
    uint32_t (*job_close)(void *, lzr_handle job);
    /*
     * Optional readback group: all three required for readback support.
     * job_open_existing creates nothing; allows reading fixed existing parts
     * and updating this job's metadata, never data-part modification.
     * Existing context remains alive through verify_output(). Read handles
     * are closed with close(); job handles with job_close().
     */
    uint32_t (*job_open_existing)(
        void *, const char *token, lzr_handle *job);
    uint32_t (*part_open_read)(
        void *, lzr_handle job, uint32_t index, lzr_handle *file,
        uint64_t *length);
    uint32_t (*read)(
        void *, lzr_handle file, uint64_t offset, uint8_t *,
        uint32_t requested, uint32_t *received);
} lzr_destination;

/* Initializes safe defaults; caller must supply token, confirmation and reserve. */
void lzr_options_init(lzr_options *);
/* Byte-only policy; zero/overflow inputs fail. The window is an ordinary
 * between-successful-checkpoints bound, not a power-loss durability claim. */
uint32_t lzr_checkpoint_plan(uint64_t total_bytes, uint32_t budget,
                             uint64_t *interval, uint64_t *window);
int lzr_checkpoint_due(uint64_t written, uint64_t previous, uint64_t interval);

/*
 * Invoke after first UI frame, never during UI initialization.
 * Opens/closes the BD backend itself on every invocation; caller must not have
 * it open or use it concurrently. Permitted devinfo/read-capacity/SFO only.
 * Require >= one valid capacity; refuse disagreement or non-2048 sector size.
 * Missing title/revision remain unknown, not fabricated. Buffer >=64 KiB.
 * This identifies observable media, NOT authenticated physical original origin.
 */
uint32_t lzr_identify(
    const lz_backend *, uint8_t *buffer, size_t buffer_size, lzr_identity *);

/*
 * Parses complete bounded text, exact "# lazarus-reference/2" header.
 * Accept RC5 export directives/file entries; validate entire input before use.
 * Require raw_representation raw_on_disc_sectors_2048 and raw_sha256 HASH COUNT,
 * capacity_sectors == COUNT, exact title_id and disc_version. Existing format
 * implies sectors=2048, start=0/full coverage: no new start directive required.
 * Reject malformed/duplicate/unknown directives, embedded NUL, oversized input,
 * unsupported representation and contradictory metadata. Ignore trust claims
 * semantically (validate syntax); startup/file fingerprints never replace raw.
 */
uint32_t lzr_reference_parse(const char *, size_t, lzr_reference *);
lzr_reference_status lzr_reference_compare(
    const lzr_reference *, const lzr_result *);

/*
 * Blocking worker call, never UI thread. Buffer >=64 KiB, no concurrent use of
 * backend/destination/buffer. Opens/closes source and every output handle.
 * Before ANY output creation, freshly identifies source and compares confirmed
 * capacity/sector size and every previously known title/revision. Missing fresh
 * evidence for a known field also refuses with SOURCE_CHANGED. Retain the
 * revalidated source handle through imaging (no identify-close/reopen gap).
 *
 * Checked full image + reserve space preflight; periodic remaining+reserve
 * checks at byte checkpoints and part rollover. Initial INCOMPLETE JSON must
 * succeed before any data write. Max optical count=min(32, backend cap when
 * nonzero, remaining). Accept only rc=0 AND exact nread. Retry same range only;
 * exhausted range <=32 is uncertain, not exact bad-sector attribution.
 *
 * Checkpoint interval is max(8 MiB, ceil(total/budget)), rounded up to a 64 KiB
 * read block; no timer checkpoints. Sync data before checkpoint metadata;
 * split every destination at 1 GiB. Stop on first error/cancel, preserve exact
 * contiguous prefix. Progress since last successful checkpoint can be lost or
 * uncertain after interruption; neither interval nor fsync proves durability.
 * No full hash validity until all data sync/close and critical metadata succeed.
 * Prepare TXT before final JSON; JSON alone is authoritative. TXT must say any
 * completeness claim requires agreement with JSON. COMPLETE JSON is last.
 * Cleanup error never overwrites the first terminal cause; metadata_error is
 * separate. Best-effort incomplete checkpoint on failure, never destroy parts.
 *
 * Cancel via backend OR observer, between operations/short writes/backoff.
 * Neither cancellation nor timeout can interrupt a blocked synchronous call.
 * Operator must insert original media and not change it during imaging.
 */
uint32_t lzr_run(
    const lz_backend *, const lzr_destination *, const lzr_identity *confirmed,
    const lzr_options *, const lzr_reference *optional_reference,
    const lzr_observer *optional_observer,
    uint8_t *buffer, size_t buffer_size, lzr_result *);

/*
 * Optional separate same-session pass, only on completed/final-JSON jobs.
 * Reopens job by result.job_token; closes every acquired handle before return.
 * Exact expected part sizes/order plus streamed concatenation SHA-256 compared
 * with full_sha256. Same bounded buffer, no optical operations.
 * Cancellation uses observer.cancel_requested (NULL means no cancel source).
 * Updates readback fields, never clears image_complete/full_sha256_valid merely
 * for readback error/mismatch/cancel. Metadata update failure recorded separately.
 * Equality is storage readback consistency, NOT independent content trust.
 */
uint32_t lzr_verify_output(
    const lzr_destination *, const lzr_observer *optional_observer,
    uint8_t *buffer, size_t buffer_size, lzr_result *);

/*
 * Bounded serializers: output includes NUL on success; length excludes it.
 * On overflow return LZR_E_BUFFER; caller MUST NOT commit truncated output.
 * No proprietary content, absolute source paths, keys or payload bytes emitted.
 * Representation explicitly raw concatenation, NOT loader-ready ISO/decrypted,
 * independent integrity proof, repair or demonstrated playable backup.
 */
uint32_t lzr_report_json(
    const lzr_result *, char *output, size_t capacity, size_t *length);
uint32_t lzr_report_text(
    const lzr_result *, char *output, size_t capacity, size_t *length);

#endif
