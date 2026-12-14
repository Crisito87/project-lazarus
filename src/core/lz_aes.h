/* AES-128 decryption (FIPS-197) and PS3 disc-sector CBC decryption.
 * Original code. The S-box and round tables are computed at first use from the FIPS-197
 * definition (GF(2^8) inverse + affine map); no key material of any kind is embedded.
 * Used only under DECISIONS.md D-036 with a key the owner supplies. */
#ifndef LZ_AES_H
#define LZ_AES_H
#include <stdint.h>
#include <stddef.h>

typedef struct { uint32_t rk[44]; } lz_aes128_dec;

/* Prepares decryption round keys. The caller wipes the context when done (lz_aes_wipe). */
void lz_aes128_dec_init(lz_aes128_dec *, const uint8_t key[16]);
void lz_aes128_decrypt_block(const lz_aes128_dec *, const uint8_t in[16], uint8_t out[16]);
/* In-place AES-128-CBC decryption of n bytes (multiple of 16) with the given IV. */
void lz_aes128_cbc_decrypt(const lz_aes128_dec *, const uint8_t iv[16], uint8_t *buf, size_t n);
/* PS3 disc sector IV: 16 bytes, the sector number big-endian in the last 8. */
void lz_ps3_sector_iv(uint64_t sector, uint8_t iv[16]);
void lz_aes_wipe(void *p, size_t n);
#endif
