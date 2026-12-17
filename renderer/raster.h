#ifndef PJD_RENDERER_RASTER_H
#define PJD_RENDERER_RASTER_H

#include "common/common.h"
#include "renderer/raster_common.h"
#include "renderer/input_stream.h"
#include "renderer/resources.h"
#include "math/mathlib.h"

typedef rgba8 (*PS)(float mipLevel, const Interpolants* interp, bool* discard);

void RasterizerInitialize(const RasterizerDesc& init);
void RasterizerDestroy();

void SetTextureFilter(TextureFilter filter);
void SetTexture(TextureHandle texture);
void SetDrawMode(DrawMode drawMode);
void SetDepthWrite(bool enabled);
void SetPixelShader(PS shader, bool canDiscard = false);

void GetViewport(uint32_t* width, uint32_t* height);

void BeginFrame();

void Clear(rgba8 color);
void DrawTriangleList(BufferHandle vertexBuffer, BufferHandle indexBuffer, const InputElementDescriptor* elements, int numInputElements, int numPrimitives, mat4 proj, bool parallel);

void FlushDraws();

void ResolveFrameBuffer();

void SaveScreenshot(const char* filename);

/*----------------------------------------------------------------------------
    Shader API
----------------------------------------------------------------------------*/
rgba8 SampleTextureLod(int sx, int sy, float u, float v, float mipLevel);

#endif // PJD_RENDERER_RASTER_H