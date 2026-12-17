#ifndef PJD_RENDERER_RESOURCES_INTERNAL_H
#define PJD_RENDERER_RESOURCES_INTERNAL_H

#include "renderer/resources.h"

#define MAX_BUFFERS     16384
#define MAX_TEXTURES     4096
#define MAX_MESHES       1024

bool ResourcesInitialize(const MemoryDesc& desc, size_t engineSize);
void ResourcesDestroy();

#endif // PJD_RENDERER_RESOURCES_INTERNAL_H