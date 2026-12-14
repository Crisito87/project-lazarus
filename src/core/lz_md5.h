#ifndef LZ_MD5_H
#define LZ_MD5_H
#include <stddef.h>
#include <stdint.h>
typedef struct { uint32_t s[4]; uint64_t n; uint8_t buf[64]; } lz_md5;
void lz_md5_init(lz_md5 *);
void lz_md5_update(lz_md5 *, const void *, size_t);
void lz_md5_final(lz_md5 *, uint8_t out[16]);
#endif
