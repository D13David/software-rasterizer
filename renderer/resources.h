#ifndef PJD_RENDERER_RESOURCES_H
#define PJD_RENDERER_RESOURCES_H

#include "renderer/raster_types.h"
#include "common/arena_alloc.h"
#include "common/handle_pool.h"

Arena* ResourcesGetMemory(Lifetime lifetime);
Arena* ResourcesGetScratchMemory();
void ResourcesRelease(Lifetime lifetime);

// resource pools
PJD_DECLARE_POOL(Texture);
PJD_DECLARE_POOL(Buffer);
PJD_DECLARE_POOL(Mesh);
PJD_DECLARE_POOL(InputLayout);
PJD_DECLARE_POOL(Pipeline);
PJD_DECLARE_POOL(RenderTarget);
PJD_DECLARE_POOL(Sampler);

// buffer resource API
BufferHandle BufferCreate(Lifetime lifetime, size_t size, const void* initialData = NULL);
void* BufferGetData(BufferHandle buffer);
size_t BufferGetSize(BufferHandle buffer);
bool BufferResolve(BufferHandle buffer, struct BufferView* view);

// input layout API
InputLayoutHandle InputLayoutCreate(Lifetime lifetime, const InputElementDescriptor* elements, int numElements);
const struct InputLayout* InputLayoutResolve(InputLayoutHandle layout);

// pipeline API
PipelineHandle PipelineCreate(Lifetime lifetime, const PipelineDesc& desc);
const struct Pipeline* PipelineResolve(PipelineHandle pipeline, LifetimeId* lifetime);

// rendertarget API
RenderTargetHandle RenderTargetCreate(Lifetime lifetime, const RenderTargetDesc& desc);
bool RenderTargetGetSize(RenderTargetHandle renderTarget, uint32_t* width, uint32_t* height);

// samper API
SamplerHandle SamplerCreate(Lifetime lifetime, const SamplerDesc& desc);

#endif // PJD_RENDERER_RESOURCES_H