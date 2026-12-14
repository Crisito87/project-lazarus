#include "ps3_region_probe.h"
#include "../core/lz_sha256.h"
#include <string.h>
#include <sys/file.h>

static int optical_path(const char *path)
{
    const char *p;
    unsigned i, start = 0;
    if (!path || strncmp(path, "/dev_bdvd/", 10)) return 0;
    p = path + 10;
    for (i = 0; i < 1024; ++i) {
        unsigned char c = (unsigned char)p[i];
        if (!c || c == '/') {
            unsigned n = i - start;
            if (!n || (n <= 2 && p[start] == '.' && (n == 1 || p[start+1] == '.'))) return 0;
            if (!c) return 1;
            start = i + 1;
        } else if (c < 32 || c == 127 || c == '\\' || c == ':') return 0;
    }
    return 0;
}

int ar_ps3_probe_fd(int fd, uint64_t file_size, uint64_t offset, uint32_t length,
                    int sequential, void *scratch, uint32_t cap,
                    int (*cancel)(void *), void *ctx, struct ar_probe_report *out)
{
    u64 n = 0, pos = 0;
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    out->step = AR_POLICY;
    out->offset = offset; out->requested = length; out->file_size = file_size;
    if (!scratch || !length || length > cap || length > AR_PROBE_MAX ||
        offset > file_size || length > file_size - offset ||
        (sequential && offset > AR_PROBE_SKIP_MAX))
        return -1;
    if (cancel && cancel(ctx)) { out->step = AR_CANCEL; return -1; }
    if (sequential) {
        out->step = AR_PREFIX;
        while (out->sequential_prefix < offset) {
            u64 remain = offset - out->sequential_prefix;
            u64 want = remain < length ? remain : length;
            if (cancel && cancel(ctx)) { out->step = AR_CANCEL; return -1; }
            n = 0;
            out->rc = (uint32_t)sysLv2FsRead(fd, scratch, want, &n);
            out->last_requested = (uint32_t)want; out->last_returned = n;
            if (out->rc || !n || n > want) { out->reported = n; return -1; }
            out->sequential_prefix += n;
        }
    } else {
        out->step = AR_SEEK;
        out->seek_used = 1;
        out->rc = (uint32_t)sysLv2FsLSeek64(fd, offset, 0, &pos);
        out->seek_position = pos;
        out->seek_position_valid = !out->rc;
        if (out->rc || pos != offset) return -1;
    }
    if (cancel && cancel(ctx)) { out->step = AR_CANCEL; return -1; }
    out->step = AR_READ;
    n = 0;
    out->rc = (uint32_t)sysLv2FsRead(fd, scratch, length, &n);
    out->reported = n;
    out->last_requested = length; out->last_returned = n;
    if (!out->rc && n && n <= length) {
        lz_sha256 h;
        lz_sha256_init(&h);
        lz_sha256_update(&h, scratch, (size_t)n);
        lz_sha256_final(&h, out->sha256);
        out->digest_present = 1; /* positive short data can be observed, not claimed full */
        if (n == length) { out->step = AR_DONE; return 0; }
    }
    return -1;
}

int ar_ps3_region_probe_ex(const char *path, uint64_t offset, uint32_t length,
                           int sequential, void *scratch, uint32_t cap,
                           int (*cancel)(void *), void *ctx, struct ar_probe_report *out)
{
    sysFSStat st;
    s32 fd = -1;
    int result = -1;
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    out->step = AR_POLICY; out->offset = offset; out->requested = length;
    if (!optical_path(path) ||
        !scratch || !length || length > cap || length > AR_PROBE_MAX ||
        (sequential && offset > AR_PROBE_SKIP_MAX))
        return -1;
    if (cancel && cancel(ctx)) { out->step = AR_CANCEL; return -1; }
    out->step = AR_OPEN;
    out->rc = (uint32_t)sysLv2FsOpen(path, SYS_O_RDONLY, &fd, 0, NULL, 0);
    if (out->rc) return -1;
    out->step = AR_STAT;
    out->rc = (uint32_t)sysLv2FsFStat(fd, &st);
    if (!out->rc && (st.st_mode & 0170000) == 0100000)
        result = ar_ps3_probe_fd(fd, st.st_size, offset, length, sequential, scratch,
                                 cap, cancel, ctx, out);
    out->close_rc = (uint32_t)sysLv2FsClose(fd);
    if (!result && out->close_rc) { out->step = AR_CLOSE; out->digest_present = 0; }
    return out->close_rc ? -1 : result;
}

int ar_ps3_region_probe(const char *path, uint64_t offset, uint32_t length,
                        int sequential, void *scratch, uint32_t cap,
                        struct ar_probe_report *out)
{ return ar_ps3_region_probe_ex(path, offset, length, sequential, scratch, cap, NULL, NULL, out); }
