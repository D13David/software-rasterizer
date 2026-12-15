#ifndef PJD_RENDERER_RASTER_TYPES_H
#define PJD_RENDERER_RASTER_TYPES_H

#include "common/common.h"

struct ModeDesc
{
    uint32_t    Width;
    uint32_t    Height;
};

enum class Lifetime : uint8_t
{
    PERSISTENT,
    SCENE,
    FRAME,
    COUNT
};

struct MemoryDesc
{
    size_t PersistentSize;
    size_t SceneSize;
    size_t FrameSize;
    size_t ScratchSize;
};

struct RasterizerDesc
{
    ModeDesc    BufferDesc;
    void*       FrameBufferPtr;
    MemoryDesc  Memory;
};

enum class InputElementFormat
{
    FLOAT2,
    FLOAT3,
    FLOAT4,
    UINT8_4,
};

enum class InputElementType
{
    POSITION,
    TEXCOORD,
    NORMAL,
    COLOR,
};

struct InputElementDescriptor
{
    InputElementType   Type;
    uint32_t           TypeIndex;
    InputElementFormat Format;
    uint32_t           StreamIndex;
    uint32_t           Offset;
};

static const uint32_t APPEND_ALIGNED_ELEMENT = uint32_t(-1);

enum class TextureFilter
{
    NEAREST,
    UNREAL
};

struct TextureView
{
    int         Width;
    int         Height;
    uint32_t    MipLevels;
    void*       Data;
    size_t*     MipOffsets;
};

enum class DrawMode
{
    SOLID,
    WIREFRAME
};

struct Interpolants
{
    uint16_t px, py;
    float    z, u, v; 
    float    nx, ny, nz;
    float    r, g, b;
};

#endif // PJD_RENDERER_RASTER_TYPES_H