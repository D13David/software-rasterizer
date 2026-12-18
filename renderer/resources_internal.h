#ifndef PJD_RENDERER_RESOURCES_INTERNAL_H
#define PJD_RENDERER_RESOURCES_INTERNAL_H

#include "renderer/resources.h"

#define MAX_BUFFERS      16384
#define MAX_TEXTURES      4096
#define MAX_MESHES        1024
#define MAX_INPUT_LAYOUTS  256
#define MAX_PIPELINES     1024

struct BufferView
{
    void*    Data;
    size_t   Size;
    Lifetime Lifetime;
};

bool ResourcesInitialize(const MemoryDesc& desc, size_t engineSize);
void ResourcesDestroy();
uint32_t ResourcesGetReleaseCount(Lifetime lifetime);

#endif // PJD_RENDERER_RESOURCES_INTERNAL_H