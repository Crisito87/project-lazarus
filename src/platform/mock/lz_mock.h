/* Project Lazarus - scripted mock backend for host unit tests and emulator UI runs.
 * All disc data is synthetic: no game content is used anywhere in the tests. */
#ifndef LZ_MOCK_H
#define LZ_MOCK_H

#include "../../core/lz_backend.h"

typedef enum {
    MOCK_HEALTHY = 0, MOCK_NO_DISC, MOCK_IDENT_UNAVAILABLE, MOCK_FS_UNAVAILABLE, MOCK_INTERMITTENT,
    MOCK_PERSISTENT, MOCK_UNSUPPORTED, MOCK_DRIVE_UNAVAILABLE, MOCK_READ_REFUSED, MOCK_SILENT_NO_DATA,
    MOCK_CANCEL, MOCK_BECOMING_READY, MOCK_DVD, MOCK_NO_PAYLOAD,
    MOCK_BOOT_BAD, MOCK_BOOT_GARBAGE, MOCK_SYSVER_HIGH,
    MOCK_FS_SMALL,      /* healthy, small capacity: exercises a quick exhaustive Full Disc Scan */
    MOCK_FS_BADBLOCK,   /* small capacity with a localized unreadable range */
    MOCK__COUNT
} mock_scenario;

#define MOCK_FS_CAPACITY   24000ull      /* ~47 MB: small enough to scan+hash in a unit test */
#define MOCK_FS_BAD_START  10000ull      /* MOCK_FS_BADBLOCK: first unreadable sector */
#define MOCK_FS_BAD_END    10050ull      /* one past the last unreadable sector */

const char *mock_scenario_name(mock_scenario s);

typedef struct {
    mock_scenario sc;
    uint64_t clock_us;
    uint32_t reads;              /* read_sectors calls */
    uint32_t atapi_calls;
    uint32_t opcode_seen[256];
    uint32_t cancel_after_reads; /* MOCK_CANCEL */
    uint32_t tur_calls;
    uint32_t fail_counter[64];   /* per-LBA-bucket attempts for MOCK_INTERMITTENT */
    int      opened;
    uint8_t  last_sense_key, last_asc, last_ascq;
    char     name[32];
    int      fopen_count, fopen_live;   /* F2: files opened, still open */
    uint32_t file_reads;
    const char *inject_ref;             /* R1 test: served verbatim for any *.lzref read_file path */
} lz_mock;

void lz_mock_init(lz_mock *m, lz_backend *be, mock_scenario sc);

#define MOCK_CAPACITY      12219392ull   /* ~25 GB single-layer BD in 2048-byte sectors */
#define MOCK_SECRET_MARKER "SYNTHETIC-CONTENT-MUST-NOT-LEAK"

#endif
