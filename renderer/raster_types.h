#ifndef PJD_RENDERER_RASTER_TYPES_H
#define PJD_RENDERER_RASTER_TYPES_H

#include "common/common.h"
#include "common/handle_pool.h"
#include "math/mathlib_types.h"

PJD_DEFINE_HANDLE(Texture)
PJD_DEFINE_HANDLE(Buffer)
PJD_DEFINE_HANDLE(Mesh)
PJD_DEFINE_HANDLE(InputLayout);
PJD_DEFINE_HANDLE(Pipeline);
PJD_DEFINE_HANDLE(RenderTarget);

#define MAX_INPUT_ELEMENTS          8

#define MAX_RENDER_TARGET_WIDTH     1920
#define MAX_RENDER_TARGET_HEIGHT    1080

#define MAX_SWAPCHAIN_BUFFERS       3

#define MAX_DRAW_CONSTANTS          256

typedef uint8_t LifetimeId;

typedef uint64_t FenceValue;

struct SwapChainDesc
{
    uint32_t    Width;
    uint32_t    Height;
    uint32_t    BufferCount;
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
    SwapChainDesc SwapChain;
    MemoryDesc    Memory;
};

struct RenderTargetDesc
{
    uint32_t Width;
    uint32_t Height;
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

typedef rgba8(*PS)(float mipLevel, const Interpolants* interp, const void* constants, bool* discard);

struct PipelineDesc
{
    PS                PixelShader = NULL;
    bool              ShaderCanDiscard = false;
    InputLayoutHandle Layout = {};
    TextureFilter     Filter = TextureFilter::NEAREST;
    DrawMode          Mode = DrawMode::SOLID;
    bool              DepthWrite = false;
};

#endif // PJD_RENDERER_RASTER_TYPES_H