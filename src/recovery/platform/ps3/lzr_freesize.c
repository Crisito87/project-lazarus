/* Compatibility implementation, renamed in the unified PS3 build so it can
 * coexist with the SDK's libsysfs import stub.
 * Original compatibility implementation; read-only disk-free query, not storage I/O.
 * Public ABI: RPCS3 Emu/Cell/lv2/{lv2.cpp,sys_fs.h,sys_fs.cpp},
 * inspected 2026-12-09: syscall 840(path,u64 *total_free,u64 *avail_free).
 * Use byte units (blockSize=1), not an invented physical allocation block size.
 * No emulator free-space policy or implementation is reused.
 */
#include <ppu-lv2.h>
#include <stdint.h>
#include <lv2/sysfs.h>
#include "../../../core/lz_space.h"
static s32 disk_free(const char *path, u64 *total, u64 *available)
{
    lv2syscall3(840, (u64)(uintptr_t)path, (u64)(uintptr_t)total, (u64)(uintptr_t)available);
    return_to_user_prog(s32);
}
uint32_t lzr_fs_raw_free_pair(const char *path, uint64_t *first, uint64_t *second)
{
    u64 a = 0, b = 0; s32 rc;
    if (!path || !first || !second) return UINT32_C(0xEA000004); /* LZ_E_BAD_ARG */
    *first = *second = 0;
    rc = disk_free(path, &a, &b);
    *first = a; *second = b; /* observed values; invalid when rc != 0 */
    return (uint32_t)rc;
}
s32 sysFsGetFreeSize(const char *path, u32 *blockSize, u64 *freeBlocks)
{
    u64 total = 0, available = 0; s32 rc;
    *blockSize = 0; *freeBlocks = 0;
    rc = disk_free(path, &total, &available);
    if (!rc) rc = (s32)lz_space_pair(total, available);
    if (!rc) { *blockSize = 1; *freeBlocks = available; }
    return rc;
}
