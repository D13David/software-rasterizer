#ifndef PJD_RENDERER_RESOURCES_H
#define PJD_RENDERER_RESOURCES_H

#include "renderer/raster_types.h"
#include "common/arena_alloc.h"
#include "common/handle_pool.h"

Arena* ResourcesGetMemory(AllocationType allocType);
Arena* ResourcesGetScratchMemory();
void ResourcesRelease(AllocationType allocType);

// resource pools
PJD_DECLARE_POOL(Texture);
PJD_DECLARE_POOL(Buffer);
PJD_DECLARE_POOL(Mesh);
PJD_DECLARE_POOL(InputLayout);
PJD_DECLARE_POOL(Shader);
PJD_DECLARE_POOL(Pipeline);
PJD_DECLARE_POOL(RenderTarget);
PJD_DECLARE_POOL(Sampler);

// buffer resource API
BufferHandle BufferCreate(size_t size, const void* initialData = NULL, AllocationType allocType = AllocationType::SCENE);
BufferHandle BufferCreate(const BufferDesc& desc, AllocationType allocType = AllocationType::SCENE);
void* BufferGetData(BufferHandle buffer);
size_t BufferGetSize(BufferHandle buffer);
BufferType BufferGetType(BufferHandle buffer);
BufferFlags BufferGetFlags(BufferHandle buffer);
bool BufferResolve(BufferHandle buffer, struct BufferView* view);

// input layout API
InputLayoutHandle InputLayoutCreate(const InputElementDescriptor* elements, int numElements, AllocationType allocType = AllocationType::SCENE);
const struct InputLayout* InputLayoutResolve(InputLayoutHandle layout);

// shader API
ShaderHandle ShaderCreate(const ShaderDesc& desc, AllocationType allocType = AllocationType::SCENE);

// pipeline API
PipelineHandle PipelineCreate(const PipelineDesc& desc, AllocationType allocType = AllocationType::SCENE);
const struct Pipeline* PipelineResolve(PipelineHandle pipeline, LifetimeId* lifetime);

// rendertarget API
RenderTargetHandle RenderTargetCreate(const RenderTargetDesc& desc, AllocationType allocType = AllocationType::SCENE);
bool RenderTargetGetSize(RenderTargetHandle renderTarget, uint32_t* width, uint32_t* height);

// samper API
SamplerHandle SamplerCreate(const SamplerDesc& desc, AllocationType allocType = AllocationType::SCENE);

#endif // PJD_RENDERER_RESOURCES_H