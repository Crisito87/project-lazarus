#ifndef HS_SYSUTIL_H
#define HS_SYSUTIL_H
#include "../ppu-types.h"
#define SYSUTIL_EVENT_SLOT0 0
#define SYSUTIL_EXIT_GAME 0x0101
#define SYSUTIL_DRAW_BEGIN 0x0121
#define SYSUTIL_DRAW_END 0x0122
#define SYSUTIL_MENU_OPEN 0x0131
#define SYSUTIL_MENU_CLOSE 0x0132
typedef void (*sysutilCallback)(u64 status, u64 param, void *usrdata);
s32 sysUtilRegisterCallback(s32 slot, sysutilCallback cb, void *usrdata);
s32 sysUtilCheckCallback(void);
s32 sysUtilUnregisterCallback(s32 slot);
#endif
