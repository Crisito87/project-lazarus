/* Host-simulation stub (NOT PSL1GHT): LV2 mutex API over pthreads (implemented in hostsim_ps3.c). */
#ifndef HS_MUTEX_H
#define HS_MUTEX_H
#include "../ppu-types.h"
typedef u32 sys_mutex_t;
typedef struct { u32 attr_protocol, attr_recursive, attr_pshared, attr_adaptive; u64 key; s32 flags; u32 _pad; char name[8]; } sys_mutex_attr_t;
#define sysMutexAttrInitialize(x) do { memset(&(x), 0, sizeof(x)); } while (0)
s32 sysMutexCreate(sys_mutex_t *m, const sys_mutex_attr_t *a);
s32 sysMutexLock(sys_mutex_t m, u64 timeout_usec);
s32 sysMutexUnlock(sys_mutex_t m);
#endif
