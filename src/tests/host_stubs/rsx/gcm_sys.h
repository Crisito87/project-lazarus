#ifndef HS_GCM_H
#define HS_GCM_H
#include "../ppu-types.h"
#define GCM_FLIP_VSYNC 2
typedef struct { int dummy; } gcmContextData;
u32 gcmGetFlipStatus(void);
void gcmResetFlipStatus(void);
s32 gcmSetFlip(gcmContextData *context, const u8 bufferId);
s32 gcmSetDisplayBuffer(const u8 bufferId, const u32 offset, const u32 pitch, const u32 width, const u32 height);
void gcmSetFlipMode(const u32 mode);
void gcmSetWaitFlip(gcmContextData *context);
#endif
