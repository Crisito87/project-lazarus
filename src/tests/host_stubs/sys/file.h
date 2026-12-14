#ifndef HS_FILE_H
#define HS_FILE_H
#include "../ppu-types.h"
#include "../lv2/sysfs.h"
#define SYS_O_RDONLY 000000
#define SYS_O_WRONLY 000001
#define SYS_O_RDWR   000002
#define SYS_O_CREAT  000100
#define SYS_O_EXCL   000200
#define SYS_O_TRUNC  001000
#define SYS_O_APPEND 002000
s32 sysLv2FsOpen(const char *path, s32 oflags, s32 *fd, u32 mode, const void *arg, u64 argsize);
s32 sysLv2FsClose(s32 fd);
s32 sysLv2FsRead(s32 fd, void *ptr, u64 len, u64 *read);
s32 sysLv2FsWrite(s32 fd, const void *ptr, u64 len, u64 *written);
s32 sysLv2FsStat(const char *path, sysFSStat *stat);
s32 sysLv2FsFStat(s32 fd, sysFSStat *stat);
s32 sysLv2FsOpenDir(const char *path, s32 *fd);
s32 sysLv2FsReadDir(s32 fd, sysFSDirent *entry, u64 *nread);
s32 sysLv2FsCloseDir(s32 fd);
s32 sysLv2FsMkdir(const char *path, s32 mode);
s32 sysLv2FsRmdir(const char *path);
s32 sysLv2FsRename(const char *path, const char *newpath);
s32 sysLv2FsUnlink(const char *path);
s32 sysLv2FsFsync(s32 fd);
s32 sysLv2FsFtruncate(s32 fd, u64 size);
s32 sysLv2FsLSeek64(s32 fd, u64 offset, s32 dir, u64 *pos);
#endif
