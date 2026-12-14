/* Project Lazarus - parsers for read-only metadata. All parsing uses explicit big-endian helpers so
 * the same code runs on the PPU (big-endian) and on the host test machine (little-endian). */
#ifndef LZ_PARSE_H
#define LZ_PARSE_H

#include "lz_types.h"

uint16_t lz_be16(const uint8_t *p);
uint32_t lz_be32(const uint8_t *p);
uint32_t lz_le32(const uint8_t *p);

/* Copy at most n bytes of printable ASCII into dst (cap includes NUL), trimming trailing spaces.
 * Non-printable bytes become '?'. Used for every string that ends up in a report. */
/* Printable ASCII only; any other character (a whole UTF-8 sequence counts as one) becomes '?'.
 * Returns how many characters were replaced. */
size_t lz_ascii_copy(char *dst, size_t cap, const uint8_t *src, size_t n);
/* "04.8400" or "4.84" -> 484; -1 if not a version. */
int lz_parse_sysver(const char *s);

/* Sector 0 of a PS3 disc: u32 count, u32 unknown, count x (u32 start, u32 end) unencrypted ranges
 * (E-SRC-20). Plausibility checks keep us from inventing a table on non-PS3 media. */
#define LZ_MAX_REGIONS 32
typedef struct {
    int      plausible;          /* 1 if the sector looks like a PS3 region table */
    uint32_t count;
    uint32_t unknown_word;
    uint32_t start[LZ_MAX_REGIONS];
    uint32_t end[LZ_MAX_REGIONS];
    const char *reject_reason;   /* why plausible == 0 */
} lz_regions;
void lz_parse_regions(const uint8_t sector[2048], uint64_t capacity_sectors, lz_regions *out);

/* ISO 9660 Primary Volume Descriptor (sector 16). */
typedef struct {
    int      valid;
    char     system_id[33];
    char     volume_id[33];
    uint32_t volume_space_size;  /* logical blocks (big-endian half of the both-endian field) */
    uint16_t logical_block_size;
    uint32_t root_lba, root_size; /* root directory record (offset 156), big-endian halves */
} lz_pvd;
/* One ISO 9660 directory record. Returns its length (0 = end of records in this sector). */
typedef struct { uint32_t lba, size; int is_dir, multi_extent; char name[64]; } lz_isorec;
size_t lz_parse_isorec(const uint8_t *p, size_t avail, lz_isorec *out);
void lz_parse_pvd(const uint8_t sector[2048], lz_pvd *out);

/* PARAM.SFO: only a fixed whitelist of keys is ever extracted. */
typedef struct {
    int  valid;
    char title_id[16];
    char title[128];
    char category[8];
    char version[16];
    char app_ver[16];
    char ps3_system_ver[16];
    int  title_replaced;    /* characters of TITLE shown as '?' (non-ASCII) */
} lz_sfo;
void lz_parse_sfo(const uint8_t *buf, size_t len, lz_sfo *out);

/* /dev_flash/vsh/etc/version.txt: "release:04.9300:" and "target:...:CEX" lines. */
typedef struct {
    int  valid;
    char release[16];      /* e.g. "4.93" */
    char target[8];        /* "CEX", "DEX", "DECR" or "" */
} lz_fwver;
void lz_parse_version_txt(const char *txt, size_t len, lz_fwver *out);

/* Standard INQUIRY data: only bytes 0..35 (type, vendor, product, revision) are used. Vendor-
 * specific bytes 36+ are ignored on purpose (they may carry serial numbers). */
typedef struct {
    int     valid;
    uint8_t peripheral_type;
    char    vendor[9];
    char    product[17];
    char    revision[5];
} lz_inquiry;
void lz_parse_inquiry(const uint8_t *buf, uint32_t len, lz_inquiry *out);

#endif
