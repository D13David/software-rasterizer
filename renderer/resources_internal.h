#ifndef PJD_RENDERER_RESOURCES_INTERNAL_H
#define PJD_RENDERER_RESOURCES_INTERNAL_H

#include "renderer/resources.h"

bool ResourcesInitialize(const MemoryDesc& desc, size_t engineSize);
void ResourcesDestroy();

#endif // PJD_RENDERER_RESOURCES_INTERNAL_H