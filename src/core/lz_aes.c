/* AES-128 decryption, see lz_aes.h. Tables are derived at first use from FIPS-197 §5.1.1
 * (multiplicative inverse in GF(2^8) followed by the affine transformation). */
#include "lz_aes.h"
#include <string.h>

static uint8_t sbox[256], inv[256];
static uint32_t td[4][256];
static int ready;

static uint8_t xt(uint8_t a) { return (uint8_t)(a << 1 ^ (a & 0x80 ? 0x1b : 0)); }
static uint8_t mul(uint8_t a, uint8_t b)
{
    uint8_t r = 0;
    while (b) { if (b & 1) r ^= a; a = xt(a); b >>= 1; }
    return r;
}
static uint8_t rotl8(uint8_t x, int s) { return (uint8_t)(x << s | x >> (8 - s)); }

static void tables(void)
{
    unsigned i;
    /* p walks GF(2^8)* by powers of 3, q by powers of 3^-1, so q = p^-1 at each step */
    uint8_t p = 1, q = 1;
    do {
        uint8_t x;
        p = (uint8_t)(p ^ xt(p));
        q ^= (uint8_t)(q << 1); q ^= (uint8_t)(q << 2); q ^= (uint8_t)(q << 4);
        if (q & 0x80) q ^= 0x09;
        x = (uint8_t)(q ^ rotl8(q,1) ^ rotl8(q,2) ^ rotl8(q,3) ^ rotl8(q,4) ^ 0x63);
        sbox[p] = x;
    } while (p != 1);
    sbox[0] = 0x63;
    for (i = 0; i < 256; ++i) inv[sbox[i]] = (uint8_t)i;
    for (i = 0; i < 256; ++i) {
        uint8_t s = inv[i];
        uint32_t w = (uint32_t)mul(s,14) << 24 | (uint32_t)mul(s,9) << 16 | (uint32_t)mul(s,13) << 8 | mul(s,11);
        td[0][i] = w;
        td[1][i] = w >> 8 | w << 24;
        td[2][i] = w >> 16 | w << 16;
        td[3][i] = w >> 24 | w << 8;
    }
    ready = 1;
}

static uint32_t be(const uint8_t *p) { return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3]; }
static void put(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v>>24); p[1] = (uint8_t)(v>>16); p[2] = (uint8_t)(v>>8); p[3] = (uint8_t)v; }
static uint32_t sub(uint32_t w)
{ return (uint32_t)sbox[w>>24]<<24 | (uint32_t)sbox[(w>>16)&255]<<16 | (uint32_t)sbox[(w>>8)&255]<<8 | sbox[w&255]; }

void lz_aes_wipe(void *p, size_t n)
{
    volatile uint8_t *v = p;
    while (n--) *v++ = 0;
}

void lz_aes128_dec_init(lz_aes128_dec *c, const uint8_t key[16])
{
    uint32_t ek[44], rcon = 1; unsigned i, r;
    if (!ready) tables();
    for (i = 0; i < 4; ++i) ek[i] = be(key + 4*i);
    for (i = 4; i < 44; ++i) {
        uint32_t t = ek[i-1];
        if (!(i % 4)) { t = sub(t << 8 | t >> 24) ^ rcon << 24; rcon = xt((uint8_t)rcon); }
        ek[i] = ek[i-4] ^ t;
    }
    /* equivalent inverse cipher: reversed round keys, InvMixColumns on the inner ones */
    for (r = 0; r <= 10; ++r)
        for (i = 0; i < 4; ++i) {
            uint32_t w = ek[4*(10-r) + i];
            if (r && r < 10)
                w = td[0][sbox[w>>24]] ^ td[1][sbox[(w>>16)&255]] ^ td[2][sbox[(w>>8)&255]] ^ td[3][sbox[w&255]];
            c->rk[4*r + i] = w;
        }
    lz_aes_wipe(ek,sizeof(ek));
}

void lz_aes128_decrypt_block(const lz_aes128_dec *c, const uint8_t in[16], uint8_t out[16])
{
    const uint32_t *k = c->rk;
    uint32_t s0 = be(in) ^ k[0], s1 = be(in+4) ^ k[1], s2 = be(in+8) ^ k[2], s3 = be(in+12) ^ k[3], t0, t1, t2, t3;
    unsigned r;
    for (r = 1; r < 10; ++r) {
        k += 4;
        t0 = td[0][s0>>24] ^ td[1][(s3>>16)&255] ^ td[2][(s2>>8)&255] ^ td[3][s1&255] ^ k[0];
        t1 = td[0][s1>>24] ^ td[1][(s0>>16)&255] ^ td[2][(s3>>8)&255] ^ td[3][s2&255] ^ k[1];
        t2 = td[0][s2>>24] ^ td[1][(s1>>16)&255] ^ td[2][(s0>>8)&255] ^ td[3][s3&255] ^ k[2];
        t3 = td[0][s3>>24] ^ td[1][(s2>>16)&255] ^ td[2][(s1>>8)&255] ^ td[3][s0&255] ^ k[3];
        s0 = t0; s1 = t1; s2 = t2; s3 = t3;
    }
    k += 4;
    put(out,    ((uint32_t)inv[s0>>24]<<24 | (uint32_t)inv[(s3>>16)&255]<<16 | (uint32_t)inv[(s2>>8)&255]<<8 | inv[s1&255]) ^ k[0]);
    put(out+4,  ((uint32_t)inv[s1>>24]<<24 | (uint32_t)inv[(s0>>16)&255]<<16 | (uint32_t)inv[(s3>>8)&255]<<8 | inv[s2&255]) ^ k[1]);
    put(out+8,  ((uint32_t)inv[s2>>24]<<24 | (uint32_t)inv[(s1>>16)&255]<<16 | (uint32_t)inv[(s0>>8)&255]<<8 | inv[s3&255]) ^ k[2]);
    put(out+12, ((uint32_t)inv[s3>>24]<<24 | (uint32_t)inv[(s2>>16)&255]<<16 | (uint32_t)inv[(s1>>8)&255]<<8 | inv[s0&255]) ^ k[3]);
}

void lz_aes128_cbc_decrypt(const lz_aes128_dec *c, const uint8_t iv[16], uint8_t *buf, size_t n)
{
    uint8_t prev[16], cur[16], out[16]; size_t i; unsigned j;
    memcpy(prev,iv,16);
    for (i = 0; i + 16 <= n; i += 16) {
        memcpy(cur,buf + i,16);
        lz_aes128_decrypt_block(c,cur,out);
        for (j = 0; j < 16; ++j) buf[i + j] = (uint8_t)(out[j] ^ prev[j]);
        memcpy(prev,cur,16);
    }
}

void lz_ps3_sector_iv(uint64_t sector, uint8_t iv[16])
{
    int i;
    memset(iv,0,8);
    for (i = 15; i > 7; --i) { iv[i] = (uint8_t)sector; sector >>= 8; }
}
