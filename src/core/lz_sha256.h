#ifndef LZ_SHA256_H
#define LZ_SHA256_H
#include <stddef.h>
#include <stdint.h>
typedef struct { uint32_t h[8]; uint64_t len; uint8_t buf[64]; size_t fill; } lz_sha256;
void lz_sha256_init(lz_sha256 *c);
void lz_sha256_update(lz_sha256 *c, const void *data, size_t n);
void lz_sha256_final(lz_sha256 *c, uint8_t out[32]);
void lz_sha256_hex(const void *data, size_t n, char hex[65]);
#endif
