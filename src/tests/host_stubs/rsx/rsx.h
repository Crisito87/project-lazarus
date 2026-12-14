#ifndef HS_RSX_H
#define HS_RSX_H
#include "../ppu-types.h"
#include "gcm_sys.h"
s32 rsxInit(gcmContextData **context, u32 cmdSize, u32 ioSize, const void *ioAddress);
void *rsxMemalign(u32 alignment, u32 size);
s32 rsxAddressToOffset(const void *ptr, u32 *offset);
void rsxFlushBuffer(gcmContextData *context);
void rsxFinish(gcmContextData *context, u32 ref);
#endif
