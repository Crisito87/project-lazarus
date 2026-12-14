#ifndef HS_SYSFS_H
#define HS_SYSFS_H
#include "../ppu-types.h"
typedef struct { s32 st_mode, st_uid, st_gid; s64 st_atime_, st_mtime_, st_ctime_; u64 st_size, st_blksize; } sysFSStat;
typedef struct { unsigned char d_type, d_namlen; char d_name[1025]; } sysFSDirent;
s32 sysFsOpendir(const char *, s32 *);
s32 sysFsReaddir(s32, sysFSDirent *, u64 *);
s32 sysFsClosedir(s32);
s32 sysFsGetFreeSize(const char *, u32 *, u64 *);
#endif
