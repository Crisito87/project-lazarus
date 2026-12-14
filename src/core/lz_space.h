#ifndef LZ_SPACE_H
#define LZ_SPACE_H
#include <stdint.h>

#define LZ_SPACE_BAD_UNIT UINT32_C(0xEA040201)
#define LZ_SPACE_OVERFLOW UINT32_C(0xEA040202)
#define LZ_SPACE_BAD_PAIR UINT32_C(0xEA040203)

static inline uint32_t lz_space_bytes(uint32_t unit, uint64_t count, uint64_t *bytes)
{
    if (!unit) return LZ_SPACE_BAD_UNIT;
    if (count > UINT64_MAX / unit) return LZ_SPACE_OVERFLOW;
    *bytes = count * unit;
    return 0;
}

/* The first LV2 field has competing interpretations. Zero may mean it
 * was not populated; never use it as capacity or add it to availability. */
static inline uint32_t lz_space_pair(uint64_t first, uint64_t second)
{
    return first && second > first ? LZ_SPACE_BAD_PAIR : 0;
}
#endif
