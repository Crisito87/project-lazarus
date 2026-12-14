#ifndef HS_VIDEO_H
#define HS_VIDEO_H
#include "../ppu-types.h"
#define VIDEO_BUFFER_FORMAT_XRGB 0
typedef struct { u16 width, height; } videoResolution;
typedef struct { u8 resolution, scanMode, conversion, aspect, padding[2]; u16 refreshRates; } videoDisplayMode;
typedef struct { u8 state, colorSpace, padding[6]; videoDisplayMode displayMode; } videoState;
typedef struct { u8 resolution, format, aspect, padding[9]; u32 pitch; } videoConfiguration;
s32 videoGetState(s32 videoOut, s32 deviceIndex, videoState *state);
s32 videoGetResolution(s32 resolutionId, videoResolution *resolution);
s32 videoConfigure(s32 videoOut, videoConfiguration *config, void *option, s32 blocking);
#endif
