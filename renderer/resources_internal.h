#ifndef PJD_RENDERER_RESOURCES_INTERNAL_H
#define PJD_RENDERER_RESOURCES_INTERNAL_H

#include "renderer/resources.h"

#define MAX_BUFFERS      16384
#define MAX_TEXTURES      4096
#define MAX_MESHES        1024
#define MAX_INPUT_LAYOUTS  256
#define MAX_SHADERS       1024
#define MAX_PIPELINES     1024
#define MAX_SAMPLERS       256

#define MAX_FRAMES_IN_FLIGHT 2

#define LIFETIME_ID_PERSISTENT 0
#define LIFETIME_ID_SCENE      1
#define LIFETIME_ID_FRAME      2
#define LIFETIME_ID_COUNT      (LIFETIME_ID_FRAME + MAX_FRAMES_IN_FLIGHT)

struct BufferView
{
    void*      Data;
    size_t     Size;
    LifetimeId AllocationType;
};

bool ResourcesInitialize(const MemoryDesc& desc, size_t engineSize);
void ResourcesDestroy();

LifetimeId ResourcesGetLifetimeId(AllocationType allocType);

uint32_t ResourcesGetReleaseCount(LifetimeId lifetime);

void ResourcesNotUse(LifetimeId, FenceValue fence);

void ResourcesBeginFrame();

bool RenderTargetResolve(RenderTargetHandle target, struct RenderTargetView* view, LifetimeId* lifetime);
bool SamplerResolve(SamplerHandle sampler, struct Sampler* state);

#endif // PJD_RENDERER_RESOURCES_INTERNAL_H