#ifndef PJD_RENDERER_RESOURCES_H
#define PJD_RENDERER_RESOURCES_H

#include "renderer/raster_types.h"
#include "common/arena_alloc.h"

Arena* ResourcesGetMemory(Lifetime lifetiem);
Arena* ResourcesGetScratchMemory();
void ResourcesRelease(Lifetime lifetime);

#endif // PJD_RENDERER_RESOURCES_H