#ifndef LZR_FS_H
#define LZR_FS_H
#include "../../core/lzr.h"
#include "lzr_journal.h"
typedef struct {
    char root[64], mount[16], token[LZR_JOB_TOKEN_CAP], job[144], lock_path[96];
    uint32_t journal_generation[2];
    uint8_t journal_scratch[LZR_J_SCRATCH];
    int confirmed, created, journal_poisoned, inspection_only, lock_state;
} lzr_fs;
#define LZR_E_DESTINATION_LOCK UINT32_C(0xEA020003)
/* Selection is read-only. Confirmation is required again before creation. */
uint32_t lzr_fs_init(lzr_fs *, lzr_destination *, unsigned selection, int confirmed);
/* Read-only point-in-time query; does not acquire a lock or reserve space. */
uint32_t lzr_fs_query_free(unsigned selection, uint64_t *bytes,
                           uint32_t *unit, uint64_t *blocks);
/* Both raw syscall-840 outputs; interpretation is not physical proof. */
uint32_t lzr_fs_raw_free_pair(const char *mount, uint64_t *first, uint64_t *second);
/* Call only after every acquisition, metadata and readback operation has stopped.
 * Never call on a copied/reinitialized context or concurrently with an operation.
 * A failed/ambiguous acquisition or release is never automatically cleaned up. */
uint32_t lzr_fs_release(lzr_fs *);
uint32_t lzr_fs_reference(lzr_fs *, const lzr_identity *, lzr_reference *);
/* Opens a job for read-only journal inspection after restart. Requires an unused
 * context and a trusted, non-symlink, quiescent destination. Creates nothing. */
uint32_t lzr_fs_inspection_open(lzr_fs *, unsigned selection, const char *token);
/* Only a live, unpoisoned writer can return OK, meaning its metadata syscalls
 * succeeded, not power-loss durability. Inspection after restart and any
 * writer error return UNCONFIRMED with empty outputs; never fallback to legacy.
 * Consumers must not infer COMPLETE from an unconfirmed candidate. */
int lzr_fs_resolve_metadata(lzr_fs *, lzr_meta_kind, char *, size_t,
                            uint32_t *, size_t *);
#endif
