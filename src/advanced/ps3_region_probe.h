/* Read-only diagnostic component; deliberately not registered in the app. */
#ifndef LAZARUS_PS3_REGION_PROBE_H
#define LAZARUS_PS3_REGION_PROBE_H
#include <stdint.h>

#define AR_PROBE_MAX (64u * 1024u)
#define AR_PROBE_SKIP_MAX (4u * 1024u * 1024u)
enum ar_probe_step { AR_POLICY, AR_OPEN, AR_STAT, AR_SEEK, AR_PREFIX, AR_READ, AR_CLOSE, AR_DONE, AR_CANCEL };
struct ar_probe_report {
    enum ar_probe_step step;
    uint64_t file_size, offset, seek_position, sequential_prefix, reported, last_returned;
    uint32_t last_requested;
    uint32_t requested, rc, close_rc;
    unsigned char sha256[32];
    int seek_used, seek_position_valid, digest_present;
};
/* Sequential mode opens a new handle and discards a bounded prefix without
 * seek. Compare full, successful digests for equal offset/length across modes.
 * Code=0 on local refusal isn't a successful syscall; consult step/result. */
int ar_ps3_region_probe(const char *path, uint64_t offset, uint32_t length,
                        int sequential, void *scratch, uint32_t cap,
                        struct ar_probe_report *out);
/* The held-handle variant never closes the FD. Sequential mode requires a
 * fresh handle at byte zero. All sizes and returned positions are checked. */
int ar_ps3_probe_fd(int fd, uint64_t file_size, uint64_t offset, uint32_t length,
                    int sequential, void *scratch, uint32_t cap,
                    int (*cancel)(void *), void *ctx, struct ar_probe_report *out);
int ar_ps3_region_probe_ex(const char *path, uint64_t offset, uint32_t length,
                           int sequential, void *scratch, uint32_t cap,
                           int (*cancel)(void *), void *ctx, struct ar_probe_report *out);
#endif
