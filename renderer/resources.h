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

// buffer resource API
BufferHandle BufferCreate(Lifetime lifetime, size_t size, const void* initialData = NULL);
void* BufferGetData(BufferHandle buffer);
size_t BufferGetSize(BufferHandle buffer);


#endif // PJD_RENDERER_RESOURCES_H