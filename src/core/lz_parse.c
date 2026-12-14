/* Project Lazarus - metadata parsers. */
#include <string.h>
#include "lz_parse.h"

uint16_t lz_be16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
uint32_t lz_be32(const uint8_t *p)
{ return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
uint32_t lz_le32(const uint8_t *p)
{ return ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0]; }

/* Length of a well-formed UTF-8 sequence starting at p (2-4), or 0. */
static size_t utf8_len(const uint8_t *p, size_t avail)
{
    size_t k, len = p[0] >= 0xC2 && p[0] <= 0xDF ? 2 : p[0] >= 0xE0 && p[0] <= 0xEF ? 3 : p[0] >= 0xF0 && p[0] <= 0xF4 ? 4 : 0;
    if (!len || len > avail) return 0;
    for (k = 1; k < len; k++) if ((p[k] & 0xC0) != 0x80) return 0;
    return len;
}

size_t lz_ascii_copy(char *dst, size_t cap, const uint8_t *src, size_t n)
{
    size_t i, o = 0, replaced = 0;
    if (!dst || cap == 0) return 0;
    for (i = 0; i < n && o + 1 < cap; i++) {
        uint8_t c = src[i];
        size_t u;
        if (c == 0) break;
        if (c >= 0x20 && c < 0x7F && c != '"' && c != '\\') { dst[o++] = (char)c; continue; }
        dst[o++] = '?';                       /* one '?' per character, also for a multi-byte UTF-8 one */
        replaced++;
        if ((u = utf8_len(src + i, n - i)) != 0) i += u - 1;
    }
    while (o > 0 && dst[o - 1] == ' ') o--;
    dst[o] = 0;
    return replaced;
}

int lz_parse_sysver(const char *s)
{
    int major = 0, minor = 0, nd = 0;
    if (!s || !*s) return -1;
    while (*s == ' ') s++;
    if (*s < '0' || *s > '9') return -1;
    while (*s >= '0' && *s <= '9') major = major * 10 + (*s++ - '0');
    if (*s != '.') return -1;
    s++;
    while (nd < 2 && *s >= '0' && *s <= '9') { minor = minor * 10 + (*s++ - '0'); nd++; }
    if (nd == 0 || major > 99) return -1;
    if (nd == 1) minor *= 10;
    return major * 100 + minor;
}

void lz_parse_regions(const uint8_t s[2048], uint64_t cap, lz_regions *out)
{
    uint32_t i, prev_end = 0;
    memset(out, 0, sizeof(*out));
    out->count = lz_be32(s);
    out->unknown_word = lz_be32(s + 4);
    if (out->count == 0 || out->count > LZ_MAX_REGIONS) { out->reject_reason = "region count out of range"; return; }
    for (i = 0; i < out->count; i++) {
        uint32_t a = lz_be32(s + 8 + i * 8), b = lz_be32(s + 12 + i * 8);
        out->start[i] = a; out->end[i] = b;
        if (b < a)                     { out->reject_reason = "range end before start"; return; }
        if (i > 0 && a <= prev_end)    { out->reject_reason = "ranges not increasing"; return; }
        if (cap && (uint64_t)b >= cap) { out->reject_reason = "range beyond disc capacity"; return; }
        prev_end = b;
    }
    if (out->start[0] != 0) { out->reject_reason = "first range does not start at sector 0"; return; }
    out->plausible = 1;
}

void lz_parse_pvd(const uint8_t s[2048], lz_pvd *out)
{
    memset(out, 0, sizeof(*out));
    if (s[0] != 0x01 || memcmp(s + 1, "CD001", 5) != 0 || s[6] != 0x01) return;
    out->valid = 1;
    lz_ascii_copy(out->system_id, sizeof(out->system_id), s + 8, 32);
    lz_ascii_copy(out->volume_id, sizeof(out->volume_id), s + 40, 32);
    out->volume_space_size = lz_be32(s + 84);   /* bytes 80-83 LE, 84-87 BE */
    out->logical_block_size = lz_be16(s + 130); /* bytes 128-129 LE, 130-131 BE */
    out->root_lba = lz_be32(s + 156 + 6);
    out->root_size = lz_be32(s + 156 + 14);
}

size_t lz_parse_isorec(const uint8_t *p, size_t avail, lz_isorec *out)
{
    size_t len, nl, i;
    memset(out, 0, sizeof(*out));
    if (avail < 34 || p[0] < 34 || p[0] > avail) return 0;
    len = p[0];
    nl = p[32];
    if (33 + nl > len) return 0;
    out->lba = lz_be32(p + 6);
    out->size = lz_be32(p + 14);
    out->is_dir = (p[25] & 0x02) != 0;
    out->multi_extent = (p[25] & 0x80) != 0;
    for (i = 0; i < nl && i + 1 < sizeof(out->name); i++) {   /* ISO names: drop the ";1" version suffix */
        char c = (char)p[33 + i];
        if (c == ';') break;
        out->name[i] = (c >= 0x20 && c < 0x7F) ? c : '?';
    }
    out->name[i] = 0;
    if (nl == 1 && (p[33] == 0 || p[33] == 1)) out->name[0] = 0;  /* "." and ".." */
    return len;
}

/* PARAM.SFO is little-endian: magic "\0PSF", version, key table offset, data table offset, count;
 * index entries of 16 bytes (key_off u16, fmt u16, len u32, max_len u32, data_off u32). */
void lz_parse_sfo(const uint8_t *b, size_t len, lz_sfo *out)
{
    uint32_t keys, data, n, i;
    memset(out, 0, sizeof(*out));
    if (!b || len < 20 || memcmp(b, "\0PSF", 4) != 0) return;
    keys = lz_le32(b + 8); data = lz_le32(b + 12); n = lz_le32(b + 16);
    if (keys >= len || data > len || n > 256 || 20 + (size_t)n * 16 > len) return;
    for (i = 0; i < n; i++) {
        const uint8_t *e = b + 20 + i * 16;
        uint32_t koff = (uint32_t)(e[0] | (e[1] << 8));
        uint16_t fmt = (uint16_t)(e[2] | (e[3] << 8));
        uint32_t dlen = lz_le32(e + 4), doff = lz_le32(e + 12);
        const char *key;
        char *dst = NULL; size_t cap = 0;
        if ((size_t)keys + koff >= len || (size_t)data + doff + dlen > len) continue;
        key = (const char *)(b + keys + koff);
        if (memchr(key, 0, len - keys - koff) == NULL) continue;
        if (fmt != 0x0204 && fmt != 0x0004) continue;   /* UTF-8 strings only */
        if      (!strcmp(key, "TITLE_ID"))       { dst = out->title_id; cap = sizeof(out->title_id); }
        else if (!strcmp(key, "TITLE"))          { dst = out->title; cap = sizeof(out->title); }
        else if (!strcmp(key, "CATEGORY"))       { dst = out->category; cap = sizeof(out->category); }
        else if (!strcmp(key, "VERSION"))        { dst = out->version; cap = sizeof(out->version); }
        else if (!strcmp(key, "APP_VER"))        { dst = out->app_ver; cap = sizeof(out->app_ver); }
        else if (!strcmp(key, "PS3_SYSTEM_VER")) { dst = out->ps3_system_ver; cap = sizeof(out->ps3_system_ver); }
        if (dst) {
            size_t rep = lz_ascii_copy(dst, cap, b + data + doff, dlen);
            if (dst == out->title) out->title_replaced = (int)rep;
        }
    }
    out->valid = out->title_id[0] != 0;
}

static void copy_field(char *dst, size_t cap, const char *p, const char *stop)
{
    size_t n = 0;
    while (p < stop && *p != ':' && *p != '\n' && *p != '\r' && n + 1 < cap) dst[n++] = *p++;
    dst[n] = 0;
}

void lz_parse_version_txt(const char *t, size_t len, lz_fwver *out)
{
    const char *end = t + len, *p;
    memset(out, 0, sizeof(*out));
    if (!t) return;
    for (p = t; p < end; ) {
        const char *eol = memchr(p, '\n', (size_t)(end - p));
        const char *le = eol ? eol : end;
        if (le - p > 8 && !memcmp(p, "release:", 8)) {
            char raw[16];   /* "04.9300" -> "4.93" */
            copy_field(raw, sizeof(raw), p + 8, le);
            if (strlen(raw) >= 5 && raw[2] == '.') {
                const char *s = raw[0] == '0' ? raw + 1 : raw;
                size_t keep = (size_t)(strchr(s, '.') - s) + 3;
                if (keep < sizeof(out->release)) { memcpy(out->release, s, keep); out->release[keep] = 0; }
                out->valid = 1;
            }
        } else if (le - p > 7 && !memcmp(p, "target:", 7)) {
            const char *last = NULL, *q;
            for (q = p + 7; q < le; q++) if (*q == ':' && q + 1 < le) last = q + 1;
            if (last) {
                char tgt[16];
                copy_field(tgt, sizeof(tgt), last, le);
                if (!strcmp(tgt, "CEX") || !strcmp(tgt, "DEX") || !strcmp(tgt, "DECR"))
                    strcpy(out->target, tgt);
            }
        }
        p = le + 1;
    }
}

void lz_parse_inquiry(const uint8_t *b, uint32_t len, lz_inquiry *out)
{
    memset(out, 0, sizeof(*out));
    if (!b || len < 36) return;
    out->valid = 1;
    out->peripheral_type = b[0] & 0x1F;
    lz_ascii_copy(out->vendor, sizeof(out->vendor), b + 8, 8);
    lz_ascii_copy(out->product, sizeof(out->product), b + 16, 16);
    lz_ascii_copy(out->revision, sizeof(out->revision), b + 32, 4);
}
