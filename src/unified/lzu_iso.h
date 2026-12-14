/* Read-only access to an owner's PS3 ISO backup (single file or split NAME.iso.0, .1, ...)
 * and its ISO 9660 / Joliet tree and sector-0 region table. Never writes. */
#ifndef LZU_ISO_H
#define LZU_ISO_H
#include <stdint.h>
#include <stddef.h>

#define LZI_SECTOR 2048u
#define LZI_MAX_PARTS 64u
#define LZI_MAX_REGIONS 32u
#define LZI_MAX_EXTENTS 8u
#define LZI_PATH 192u

struct lzi_image {
    char path[256];                 /* part 0 (or the single file) */
    unsigned parts, split;
    uint64_t part_size[LZI_MAX_PARTS];
    uint64_t avail;                 /* bytes present from offset 0, all parts */
    uint64_t volume;                /* bytes the volume descriptor advertises */
    uint32_t region[2 * LZI_MAX_REGIONS]; /* unencrypted [first,last] LBA pairs from sector 0 */
    unsigned regions;
    int fd, fd_part;                /* one cached read-only handle */
    /* optional byte source instead of files (raw disc); 0 on success */
    int (*src)(void *ctx, uint64_t off, void *buf, size_t n);
    void *ctx;
};
struct lzi_file {
    char path[LZI_PATH];
    uint64_t size;
    uint32_t lba[LZI_MAX_EXTENTS], len[LZI_MAX_EXTENTS];
    uint8_t extents, dir;
};

/* 0 when path names an ISO 9660 image (part 0 of a split set, or a single file). */
int lzi_open(struct lzi_image *, const char *path);
void lzi_close(struct lzi_image *);
/* Same as lzi_open over a byte source of `avail` bytes (e.g. raw disc sectors). */
int lzi_open_source(struct lzi_image *, const char *label, uint64_t avail,
                    int (*src)(void *, uint64_t, void *, size_t), void *ctx);
/* Reads n bytes at off across parts; -1 when any byte is beyond the parts present or unreadable. */
int lzi_read(struct lzi_image *, uint64_t off, void *buf, size_t n);
/* Whole Joliet (or primary) tree, files and directories, paths without ";1". */
int lzi_tree(struct lzi_image *, struct lzi_file *out, uint32_t max, uint32_t *count);
/* Reads PS3_GAME/PARAM.SFO (<= cap bytes) from the image. Returns its size or -1. */
int lzi_param_sfo(struct lzi_image *, uint8_t *buf, size_t cap);
/* 1 when every sector of [lba, lba+sectors) lies in an unencrypted region of the table. */
int lzi_plain(const struct lzi_image *, uint32_t lba, uint32_t sectors);
/* 1 when every byte of the file is within the parts present. */
int lzi_file_present(const struct lzi_image *, const struct lzi_file *);
#endif
