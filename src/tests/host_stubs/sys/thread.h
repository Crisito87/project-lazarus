#ifndef HS_THREAD_H
#define HS_THREAD_H
#include "../ppu-types.h"
#define THREAD_JOINABLE 1
typedef u64 sys_ppu_thread_t;
s32 sysThreadCreate(sys_ppu_thread_t *threadid, void (*entry)(void *), void *arg, s32 priority, u64 stacksize, u64 flags, char *threadname);
s32 sysThreadJoin(sys_ppu_thread_t threadid, u64 *retval);
void sysThreadExit(u64 ret);
#endif
