#ifndef PJD_RENDERER_RASTER_H
#define PJD_RENDERER_RASTER_H

#include "common/common.h"
#include "renderer/raster_common.h"
#include "renderer/input_stream.h"
#include "renderer/resources.h"
#include "math/mathlib.h"

void RasterizerInitialize(const RasterizerInitDesc& init);
void RasterizerDestroy();

void GetSwapchainSize(uint32_t* width, uint32_t* height);

void BeginFrame();
const void* PresentBegin();
void PresentEnd();

void FlushDraws();

void SaveScreenshot(const char* filename);

/*----------------------------------------------------------------------------
    Shader API
----------------------------------------------------------------------------*/
rgba8 SampleTextureLod(int sx, int sy, float u, float v, float mipLevel);

#endif // PJD_RENDERER_RASTER_H