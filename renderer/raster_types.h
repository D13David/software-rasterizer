#ifndef PJD_RENDERER_RASTER_TYPES_H
#define PJD_RENDERER_RASTER_TYPES_H

#include "common/common.h"
#include "common/handle_pool.h"
#include "math/mathlib_types.h"

PJD_DEFINE_HANDLE(Texture)
PJD_DEFINE_HANDLE(Buffer)
PJD_DEFINE_HANDLE(Mesh)
PJD_DEFINE_HANDLE(InputLayout);
PJD_DEFINE_HANDLE(Shader);
PJD_DEFINE_HANDLE(Pipeline);
PJD_DEFINE_HANDLE(RenderTarget);
PJD_DEFINE_HANDLE(Sampler);

#define MAX_INPUT_ELEMENTS          8

#define MAX_RENDER_TARGET_WIDTH     1920
#define MAX_RENDER_TARGET_HEIGHT    1080

#define MAX_SWAPCHAIN_BUFFERS       3

#define MAX_DRAW_CONSTANTS          256

#define MAX_TEXTURE_SLOTS           4

#define SAMPLER_LOD_MAX 1000.0f

typedef uint8_t LifetimeId;

typedef uint64_t FenceValue;

struct SwapChainDesc
{
    uint32_t    Width;
    uint32_t    Height;
    uint32_t    BufferCount;
};

enum class AllocationType : uint8_t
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

struct RasterizerInitDesc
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

enum class SamplerFilter : uint8_t
{
    POINT,
    BILINEAR,
    TRILINEAR,
    UNREAL
};

enum class TextureAddressMode : uint8_t
{
    WRAP,
    MIRROR,
    CLAMP,
    BORDER,
    MIRROR_ONCE
};

struct SamplerDesc
{
    SamplerFilter      Filter = SamplerFilter::POINT;
    TextureAddressMode AddressU = TextureAddressMode::WRAP;
    TextureAddressMode AddressV = TextureAddressMode::WRAP;
    float              MipLODBias = 0.0f;
    float              BorderColor[4] = { 0.0f,0.0f,0.0f,0.0f };
    float              MinLOD = 0.0f;
    float              MaxLOD = SAMPLER_LOD_MAX;
};

struct Interpolants
{
    uint16_t px, py;
    float    z, u, v; 
    float    nx, ny, nz;
    float    r, g, b;
    float    u1, v1;
};

typedef rgba8(*PS)(float mipLevel, const Interpolants* interp, const void* constants, bool* discard);

struct ShaderDesc
{
    PS      PixelShader = NULL;
    bool    CanDiscard = false;
};

enum class BlendFactor : uint8_t
{
    ZERO,
    ONE,
    SRC_COLOR,
    INV_SRC_COLOR,
    SRC_ALPHA,
    INV_SRC_ALPHA,
    DEST_ALPHA,
    INV_DEST_ALPHA,
    DEST_COLOR,
    INV_DEST_COLOR,
    SRC_ALPHA_SAT,
    BLEND_FACTOR,
    INV_BLEND_FACTOR
};

enum class BlendOperation : uint8_t
{
    ADD,
    SUBSTRACT,
    REV_SUBSTRACT,
    MIN,
    MAX
};

enum class LogicOperation : uint8_t
{
    CLEAR,
    SET,
    COPY,
    COPY_INVERTED,
    NOOP,
    INVERT,
    AND,
    NAND,
    OR,
    NOR,
    XOR,
    EQUIV,
    AND_REVERSE,
    AND_INVERTED,
    OR_REVERSE,
    OR_INVERTED
};

enum ColorWriteEnable : uint8_t
{
    COLOR_WRITE_ENABLE_RED   = 1,
    COLOR_WRITE_ENABLE_GREEN = 2,
    COLOR_WRITE_ENABLE_BLUE  = 4,
    COLOR_WRITE_ENABLE_ALPHA = 8,
    COLOR_WRITE_ENABLE_ALL   = 15
};

struct RenderTargetBlendDesc
{
    bool              BlendEnable = false;
    bool              LogicOpEnable = false;
    BlendFactor       SrcBlend = BlendFactor::ONE;
    BlendFactor       DestBlend = BlendFactor::ZERO;
    BlendOperation    BlendOp = BlendOperation::ADD;
    BlendFactor       SrcBlendAlpha = BlendFactor::ONE;
    BlendFactor       DestBlendAlpha = BlendFactor::ZERO;
    BlendOperation    BlendOpAlpha = BlendOperation::ADD;
    LogicOperation    LogicOp = LogicOperation::NOOP;
    uint8_t           RenderTargetWriteMask = COLOR_WRITE_ENABLE_ALL;
};

struct BlendDesc
{
    bool             AlphaToCoverageEnabled = false;
    RenderTargetBlendDesc RenderTarget;
};

enum class DrawMode : uint8_t
{
    SOLID,
    WIREFRAME
};

enum class CullMode : uint8_t
{
    NONE,
    FRONT,
    BACK
};

struct RasterizerDesc
{
    DrawMode    DrawMode = DrawMode::SOLID;
    CullMode    CullMode = CullMode::BACK;
};

enum class ComparisonFunc : uint8_t
{
    NONE,
    NEVER,
    LESS,
    EQUAL,
    LESS_EQUAL,
    GREATER,
    NOT_EQUAL,
    GREATER_EQUAL,
    ALWAYS
};

struct DepthStencilDesc
{
    bool            DepthEnabled = true;
    bool            DepthWriteEnabled = true;
    ComparisonFunc  DepthFunc = ComparisonFunc::LESS;
};

struct PipelineDesc
{
    ShaderHandle      PixelShader = {};
    BlendDesc         BlendState = {};
    RasterizerDesc    RasterizerState = {};
    DepthStencilDesc  DepthStencilState = {};
    InputLayoutHandle Layout = {};
};

enum class BufferType : uint8_t
{
    INDEX,
    VERTEX,
    RAW
};

enum class BufferFlags : uint8_t
{
    NONE = 0,
    IB16 = 1
};

PJD_DEFINE_FLAGS(BufferFlags);

struct BufferDesc
{
    size_t           Size = 0;
    const void*      InitialData = NULL;
    BufferType       Type = BufferType::RAW;
    BufferFlags      Flags = BufferFlags::NONE;
};

#endif // PJD_RENDERER_RASTER_TYPES_H