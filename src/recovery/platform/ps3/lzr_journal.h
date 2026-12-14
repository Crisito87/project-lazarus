#ifndef LZR_PS3_JOURNAL_H
#define LZR_PS3_JOURNAL_H
#include "../../core/lzr.h"

/* All calls, including directory enumeration, must be serialized against every
 * writer and namespace mutation. The job must be a trusted, private directory,
 * not contain symlinks, and be selected by the existing destination adapter.
 * Validator must check the entire payload, schema, job identity and semantics.
 * CRC is accidental-corruption detection, not authentication.
 */
typedef int (*lzr_journal_validator)(void *, lzr_meta_kind, const char *,
                                     const uint8_t *, size_t);
enum { LZR_J_OK = 0, LZR_J_NONE = 1, LZR_J_BAD = 2, LZR_J_IO = 3,
       LZR_J_LIMIT = 4, LZR_J_UNCONFIRMED = 5 };
#define LZR_J_MAX_GENERATIONS 99999u
#define LZR_J_HEADER 88u
#define LZR_J_SCRATCH (LZR_J_HEADER + LZR_REPORT_MAX)

/* A valid visible record returns UNCONFIRMED, NEVER OK: file contents cannot
 * establish whether the writer's marker sync/close succeeded. Generation,
 * length and scratch+HEADER contain inspection data only, not a committed or
 * durable completion claim. Invalid markers fail closed. NONE is not legacy.
 * scratch must be LZR_J_SCRATCH bytes. */
int lzr_journal_resolve(const char *job, const char *token, lzr_meta_kind,
                        lzr_journal_validator, void *, uint8_t *scratch,
                        uint32_t *generation, size_t *length);
/* Payload must not overlap scratch. Only creates a first generation in a
 * fresh legacy-free directory; any visible prior marker is UNCONFIRMED and
 * blocks this stateless operation. After ANY failure do not infer commitment. */
int lzr_journal_commit(const char *job, const char *token, lzr_meta_kind,
                       lzr_journal_validator, void *, const uint8_t *, size_t,
                       uint8_t *scratch, uint32_t *generation);
/* Fast append only for a freshly exclusively created job with serialized access.
 * previous is the last successful generation in this session. Never call again
 * after any error; resolve is required and the session must remain poisoned. */
int lzr_journal_append(const char *job, const char *token, lzr_meta_kind,
                       lzr_journal_validator, void *, const uint8_t *, size_t,
                       uint8_t *scratch, uint32_t previous, uint32_t *generation);
#endif
