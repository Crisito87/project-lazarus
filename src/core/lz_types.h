/* Project Lazarus - Optical Media Diagnostics
 * Copyright (c) 2026 Project Lazarus contributors. Licence: see src/LICENSE (pending Cris, D-005).
 *
 * Shared types for the portable diagnostic core. No PS3 headers here: the core is compiled and
 * unit-tested on the Linux host against a mock backend, and on the PS3 against the lv2 backend.
 */
#ifndef LZ_TYPES_H
#define LZ_TYPES_H

#include <stddef.h>
#include <stdint.h>

#define LZ_APP_NAME     "LAZARUS - Optical Media Diagnostics"
#define LZ_APP_VERSION  "1.0.0-rc5"
#define LZ_REPORT_SCHEMA "lazarus-report/5"
#define LZ_REFERENCE_SCHEMA "lazarus-reference/2"

/* Per-test status. Rules (PHASE1_REPORT.md / docs/DIAGNOSTIC_INTERFACE.md):
 *  PASS        the check ran and observed the expected/healthy condition
 *  FAIL        the check ran, the interface worked, and the condition was NOT observed
 *  UNKNOWN     the check ran but the evidence does not allow a PASS/FAIL decision
 *  UNSUPPORTED the interface needed for the check is not available in this environment
 *  SKIPPED     not run because a prerequisite was not met (e.g. no disc)
 *  CANCELLED   stopped by the user before it completed
 * An unavailable signal is never reported as FAIL. */
typedef enum {
    LZ_ST_NOT_RUN = 0,
    LZ_ST_PASS,
    LZ_ST_FAIL,
    LZ_ST_UNKNOWN,
    LZ_ST_UNSUPPORTED,
    LZ_ST_SKIPPED,
    LZ_ST_CANCELLED
} lz_status;

const char *lz_status_name(lz_status s);

/* lv2 error codes (CELL_E*), verified against RPCS3 rpcs3/Emu/Cell/ErrorCodes.h @ b42e424. */
#define LZ_OK            0
#define LZ_CELL_EINVAL   0x80010002u
#define LZ_CELL_ENOSYS   0x80010003u
#define LZ_CELL_ENOMEM   0x80010004u
#define LZ_CELL_ESRCH    0x80010005u
#define LZ_CELL_ENOENT   0x80010006u
#define LZ_CELL_EPERM    0x80010009u
#define LZ_CELL_EBUSY    0x8001000Au
#define LZ_CELL_ETIMEDOUT 0x8001000Bu
#define LZ_CELL_EFAULT   0x8001000Du
#define LZ_CELL_EACCES   0x80010029u
#define LZ_CELL_EIO      0x8001002Bu
#define LZ_CELL_ENODEV   0x8001002Du
#define LZ_CELL_ENXIO    0x8001002Fu
#define LZ_CELL_ENOTSUP  0x80010037u
#define LZ_CELL_ENOTMOUNTED 0x8001003Au

/* Lazarus-internal codes (never produced by the console). */
#define LZ_E_REFUSED     0xEA000001u  /* command blocked by the Lazarus allow-list */
#define LZ_E_CANCELLED   0xEA000002u
#define LZ_E_NO_DATA     0xEA000003u  /* call returned success but no data was transferred */
#define LZ_E_BAD_ARG     0xEA000004u
#define LZ_E_NOT_IMPL    0xEA000005u  /* backend does not implement this interface */
#define LZ_E_WITHHELD    0xEA000006u  /* unexpected reply: the raw value is deliberately not kept (D-023) */

typedef enum {
    LZ_ERRCLASS_NONE = 0,
    LZ_ERRCLASS_UNSUPPORTED,   /* interface absent: ENOSYS, ENOTSUP, LZ_E_NOT_IMPL */
    LZ_ERRCLASS_REFUSED,       /* access policy: EPERM, EACCES, LZ_E_REFUSED */
    LZ_ERRCLASS_NO_DEVICE,     /* ENODEV */
    LZ_ERRCLASS_IO,            /* EIO, ETIMEDOUT: candidate medium/drive read error */
    LZ_ERRCLASS_BUSY,          /* EBUSY */
    LZ_ERRCLASS_NO_DATA,       /* silent success without data */
    LZ_ERRCLASS_OTHER          /* anything else, including ENXIO (meaning on BD path unverified) */
} lz_errclass;

lz_errclass lz_classify_error(uint32_t rc);
const char *lz_errclass_name(lz_errclass c);
const char *lz_error_name(uint32_t rc);   /* "CELL_EIO", "LZ_E_REFUSED", or "unknown" */

#endif
