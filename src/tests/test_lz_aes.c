/* Host harness: each stdin line "KEYHEX IVHEX DATAHEX" -> decrypted DATAHEX (AES-128-CBC, lz_aes). */
#include "../core/lz_aes.h"
#include <stdio.h>
#include <string.h>
static int unhex(const char *s, unsigned char *o, size_t cap, size_t *n)
{
    size_t i, l = strlen(s);
    if (l % 2 || l / 2 > cap) return -1;
    for (i = 0; i < l / 2; ++i) { unsigned v; if (sscanf(s + 2*i,"%2x",&v) != 1) return -1; o[i] = (unsigned char)v; }
    *n = l / 2; return 0;
}
int main(void)
{
    static char k[64], v[64], d[20000]; static unsigned char key[16], iv[16], buf[10000];
    while (scanf("%63s %63s %19999s",k,v,d) == 3) {
        size_t a, b, n, i; lz_aes128_dec c;
        if (unhex(k,key,16,&a) || a != 16 || unhex(v,iv,16,&b) || b != 16 || unhex(d,buf,sizeof(buf),&n) || n % 16) return 2;
        if (!strcmp(v,"sector")) return 2;
        lz_aes128_dec_init(&c,key);
        lz_aes128_cbc_decrypt(&c,iv,buf,n);
        lz_aes_wipe(&c,sizeof(c));
        for (i = 0; i < n; ++i) printf("%02x",buf[i]);
        printf("\n");
    }
    { unsigned char s[16]; lz_ps3_sector_iv(0x0102030405060708ull,s); for (int i = 0; i < 16; ++i) printf("%02x",s[i]); printf("\n"); }
    return 0;
}
