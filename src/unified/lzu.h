/* Lazarus unified disc recovery (LZU/1): one job per disc identity, one NARM/2
 * direct journal per file, staged JB folder written in place. */
#ifndef LZU_H
#define LZU_H
#include "../advanced/narm.h"

#define LZU_MAX_ENTRIES 8192u
#define LZU_PATH 192u
#define LZU_DESTS 3u
#define LZU_ROOT_DIR "LAZARUS"

enum lzu_action { LZU_A_RECOVER, LZU_A_VERIFY, LZU_A_PUBLISH, LZU_A_INSPECT,
                  LZU_A_PRESERVE_RAW, LZU_A_RAW_TO_ISO };
enum lzu_phase { LZU_P_IDLE, LZU_P_MEDIA, LZU_P_INVENTORY, LZU_P_SPACE, LZU_P_ACQUIRE,
                 LZU_P_RECOVER, LZU_P_VERIFY, LZU_P_PUBLISH, LZU_P_REPORT,
                 LZU_P_PROBE, LZU_P_BACKUP, LZU_P_WAIT, LZU_P_KEY, LZU_P_DECRYPT, LZU_P_DONE,
                 LZU_P_RAW_READ, LZU_P_RAW_VERIFY /* after DONE: earlier numbers stay as they were */ };
/* What the console returns for the disc's game-data area (USRDIR), judged from the
 * headers of files with a known format. Title-independent. */
enum lzu_rep { LZU_R_UNKNOWN, LZU_R_DECRYPTED, LZU_R_UNDECRYPTED, LZU_R_MIXED };
/* Owner's ISO backup found in a PS3ISO folder for the same title/revision (optional source). */
enum lzu_backup { LZU_B_NONE, LZU_B_READY, LZU_B_INCOMPLETE, LZU_B_MISMATCH, LZU_B_UNREADABLE, LZU_B_CANCELLED };
/* D-036: disc key from the owner's LAZARUS/KEYS folder (never shipped, downloaded or logged). */
enum lzu_key { LZU_K_NOT_TRIED, LZU_K_NO_FOLDER, LZU_K_NO_KEYS, LZU_K_NO_MATCH, LZU_K_AMBIGUOUS,
               LZU_K_UNCONFIRMED, LZU_K_RAW_UNAVAILABLE, LZU_K_RAW_UNREADABLE, LZU_K_MATCHED };
enum lzu_dec { LZU_D_NONE, LZU_D_PLACED, LZU_D_STAGED, LZU_D_READ_ERROR, LZU_D_READBACK_MISMATCH,
               LZU_D_VERIFY_FAILED, LZU_D_EARLIER_DIFFERS, LZU_D_CANCELLED, LZU_D_NO_SPACE, LZU_D_WRITE_ERROR,
               LZU_D_TARGET_EXISTS, LZU_D_COMPARE_INCOMPLETE, LZU_D_PLACE_INTERRUPTED };
enum lzu_outcome { LZU_O_NONE, LZU_O_COMPLETE, LZU_O_PARTIAL, LZU_O_CANCELLED, LZU_O_BLOCKED };
enum lzu_fstate { LZU_F_PENDING, LZU_F_COMPLETE, LZU_F_PARTIAL, LZU_F_ERROR };
enum lzu_struct { LZU_S_NA, LZU_S_MATCH, LZU_S_MISMATCH, LZU_S_UNREADABLE };

struct lzu_status {
    enum lzu_action action;
    enum lzu_phase phase;
    enum lzu_outcome outcome;
    enum na_status last;
    char title[16], revision[16], dest[16], current[LZU_PATH], note[160], report[160];
    char games_path[200];   /* set once published: the real GAMES folder path, for display only */
    uint32_t files, dirs, complete, partial, pending, errors, struct_ok, struct_warn, index;
    uint32_t mismatch; /* files/dirs that failed the last fresh staged-content verification */
    uint64_t total, verified, unread, failed, conflict, uncertain;
    uint64_t reads_ok, read_errors, retries, retry_recovered, attempts;
    uint64_t source_us, sync_us, verify_us, elapsed_us, session_verified, need, free;
    uint64_t phase_us[LZU_P_RAW_VERIFY + 1];
    int resumed, published, verified_all, adaptive;
    /* representation gate */
    enum lzu_rep rep;
    uint32_t rep_top_ok, rep_top_checked, rep_data_ok, rep_data_checked, reinserts;
    int eboot_sce;
    /* owner backup */
    enum lzu_backup backup;
    char backup_path[256];
    uint32_t b_parts, b_parts_expected, b_files, b_present, b_layout_diff, b_plain_equal, b_plain_diff,
             b_hdr_ok, b_hdr_warn, b_ref_match, b_ref_diff, b_read_errors, b_hashed;
    uint64_t b_avail, b_volume, b_missing_bytes;
    int b_sfo_identical, b_iso_only_update;
    /* earlier owner backup, kept when the decrypted image is checked with the same fields */
    enum lzu_backup ob_state;
    char ob_path[256];
    uint32_t ob_parts, ob_parts_expected, ob_present, ob_files;
    int ob_sfo_identical, ob_consistent;
    /* D-036 disc key and decrypted image */
    enum lzu_key key;
    uint32_t key_files, keys_tested, key_matches;
    int key_raw_match, key_logical_match;
    char key_file[208], key_label[64], key_detect[LZU_PATH + 16];
    enum lzu_dec dec;
    char dec_path[256];
    uint64_t dec_total, dec_done, dec_read_errors, dec_retries, dec_resume_from, dec_bad_lba, dec_session;
    uint64_t dec_us; /* time spent in the read-decrypt-write loop this session: speed and ETA */
    int ejected; uint32_t eject_rc; /* D-037: 0 not tried, 1 ejected, 2 eject failed (eject_rc) */
    uint64_t cmp_bytes, cmp_diff_sectors, cmp_first_diff;
    int cmp_state; /* 0 not compared, 1 equal, 2 different, 3 unreadable */
    int dec_checked; /* the backup fields describe the decrypted image */
    int dec_readback; /* 0 not run, 1 equal to the write journal, 2 differs, 3 incomplete */
    struct na_progress file; /* current file, including the 32-bin map */
    /* Preserve RAW / Create ISO from RAW (sector counts are 2048-byte sectors) */
    int raw_state;     /* 0 none, 1 INCOMPLETE, 2 COMPLETE (not verified), 3 VERIFIED */
    int raw_readback;  /* 0 not run, 1 equal to the acquisition hashes, 2 differs, 3 not finished */
    int raw_confirm;   /* second confirming read was on */
    uint64_t raw_sectors, raw_read, raw_failed, raw_uncertain, raw_unread, raw_us, raw_session,
             raw_retries, raw_errors;
    uint32_t raw_parts, raw_parts_done, raw_hash_blocks, raw_hash_total, raw_bad_part, raw_jobs_seen;
    char raw_id[64], raw_dir[160];
    int ask;           /* the run waits for the owner: X continue, O cancel (a copy that cannot be playable) */
    int ask_confirmed; /* the owner chose to continue anyway */
};

struct lzu_host {
    int (*stop)(void *);
    void (*sink)(void *, const struct lzu_status *); /* throttled snapshot for the UI */
    void *user;
    int raw_confirm; /* Preserve RAW: read every block twice and compare (default off) */
    int (*ask)(void *); /* nonzero once the owner pressed X while the run waits (S->ask) */
    int no_eject; /* D-037's automatic eject after Recover Disc ends COMPLETE (default on: leave 0) */
};

const char *lzu_dest_name(unsigned dest);        /* "/dev_hdd0", "/dev_usb000", ... */
const char *lzu_phase_name(enum lzu_phase);
const char *lzu_outcome_name(enum lzu_outcome);
const char *lzu_backup_name(enum lzu_backup);
const char *lzu_key_name(enum lzu_key);
const char *lzu_dec_name(enum lzu_dec);
/* Runs one action to completion on the calling thread. Never writes to the disc,
 * never overwrites a job, never publishes an incomplete or structurally anomalous set. */
enum lzu_outcome lzu_run(enum lzu_action, unsigned dest, const struct lzu_host *, struct lzu_status *);
#endif
