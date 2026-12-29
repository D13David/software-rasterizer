#include "renderer/resources_internal.h"
#include "renderer/raster.h"
#include "renderer/raster_internal.h"
#include "renderer/raster_types.h"
#include "renderer/input_stream.h"
#include "renderer/commandlist.h"
#include "common/handle_pool.h"

#define DEFAULT_PERSISTENT_SIZE ((size_t)64 * 1024 * 1024)
#define DEFAULT_SCENE_SIZE      ((size_t)1024 * 1024 * 1024)
#define DEFAULT_FRAME_SIZE      ((size_t)64 * 1024 * 1024)
#define DEFAULT_SCRATCH_SIZE    ((size_t)256 * 1024 * 1024)

#define BUFFER_ALIGNMENT 64

#define MAX_RENDER_TARGETS 64

struct BufferSlot
{
    void*       Data;
    size_t      Size;
    BufferType  Type;
    BufferFlags Flags;
    LifetimeId  AllocationType;
};

struct InputLayoutSlot
{
    InputLayout InputLayout;
    LifetimeId  AllocationType;
};

struct ShaderSlot
{
    ShaderDesc Desc;
    LifetimeId AllocationType;
};

struct PipelineSlot
{
    Pipeline*  Data;
    LifetimeId AllocationType;
};

struct RenderTargetSlot
{
    RenderTargetView View;
    LifetimeId       AllocationType;
};

struct SamplerSlot
{
    Sampler     State;
    LifetimeId  AllocationType;
};

PJD_DEFINE_POOL(Buffer, MAX_BUFFERS);
PJD_DEFINE_POOL(InputLayout, MAX_INPUT_LAYOUTS);
PJD_DEFINE_POOL(Shader, MAX_SHADERS);
PJD_DEFINE_POOL(Pipeline, MAX_PIPELINES);
PJD_DEFINE_POOL(RenderTarget, MAX_RENDER_TARGETS);
PJD_DEFINE_POOL(Sampler, MAX_SAMPLERS);

static Arena LifetimeMemory[LIFETIME_ID_COUNT];
static Arena ScratchMemory;
static uint32_t ReleaseCounts[LIFETIME_ID_COUNT];
static int FrameSlot;
static FenceValue FrameSlotFences[MAX_FRAMES_IN_FLIGHT];
static FenceValue LastUse[LIFETIME_ID_COUNT];

static size_t SizeOrDefault(size_t size, size_t fallback)
{
    return size != 0 ? size : fallback;
}

static void ResetResourcePools()
{
    BufferPoolReset();
    InputLayoutPoolReset();
    TexturePoolReset();
    MeshPoolReset();
    ShaderPoolReset();
    PipelinePoolReset();
    RenderTargetPoolReset();
    SamplerPoolReset();
}

static void ReleaseResourcePools(LifetimeId allocType)
{
    MeshPoolReleaseLifetime(allocType);
    TexturePoolReleaseLifetime(allocType);
    BufferPoolReleaseLifetime(allocType);
    InputLayoutPoolReleaseLifetime(allocType);
    ShaderPoolReleaseLifetime(allocType);
    PipelinePoolReleaseLifetime(allocType);
    RenderTargetPoolReleaseLifetime(allocType);
    SamplerPoolReleaseLifetime(allocType);
}

bool ResourcesInitialize(const MemoryDesc& desc, size_t engineSize)
{
    static_assert(MAX_FRAMES_IN_FLIGHT == 2, "frame arena names not matching");

    const size_t frameSize = SizeOrDefault(desc.FrameSize, DEFAULT_FRAME_SIZE);
    const size_t sizes[LIFETIME_ID_COUNT] =
    {
        SizeOrDefault(desc.PersistentSize, DEFAULT_PERSISTENT_SIZE) + engineSize,
        SizeOrDefault(desc.SceneSize, DEFAULT_SCENE_SIZE),
        frameSize,
        frameSize
    };
    static const char* names[LIFETIME_ID_COUNT] = { "persistent", "scene", "frame 0", "frame 1"};

    bool ok = true;
    for (int i = 0; i < LIFETIME_ID_COUNT; ++i) {
        ok &= ArenaCreate(&LifetimeMemory[i], names[i], sizes[i]);
    }
    FrameSlot = 0;
    for (FenceValue& fence : FrameSlotFences) {
        fence = 0;
    }
    for (FenceValue& fence : LastUse) {
        fence = 0;
    }
    ok &= ArenaCreate(&ScratchMemory, "scratch", SizeOrDefault(desc.ScratchSize, DEFAULT_SCRATCH_SIZE));

    if (!ok) {
        ResourcesDestroy();
    }

    ResetResourcePools();

    return ok;
}

void ResourcesDestroy()
{
    ResetResourcePools();

    for (Arena& arena : LifetimeMemory) {
        ArenaDestroy(&arena);
    }
    ArenaDestroy(&ScratchMemory);
}

LifetimeId ResourcesGetLifetimeId(AllocationType allocType)
{
    assert(allocType < AllocationType::COUNT);
    if (allocType == AllocationType::FRAME) {
        return (LifetimeId)(LIFETIME_ID_FRAME + FrameSlot);
    }
    return (LifetimeId)allocType;
}

Arena* ResourcesGetMemory(AllocationType allocType)
{
    return &LifetimeMemory[ResourcesGetLifetimeId(allocType)];
}

Arena* ResourcesGetScratchMemory()
{
    return &ScratchMemory;
}

static void ReleaseLifetimeId(LifetimeId allocType)
{
    ReleaseResourcePools(allocType);

    ArenaReset(&LifetimeMemory[allocType]);
    ++ReleaseCounts[(int)allocType];
}

void ResourcesRelease(AllocationType allocType)
{
    assert(allocType == AllocationType::SCENE && "frame memory is released by ResourcesBeginFrame");

    WaitIdle();

    ReleaseLifetimeId((LifetimeId)allocType);
}

void ResourcesBeginFrame()
{
    FrameSlotFences[FrameSlot] = GetLastSubmittedFence();
    FrameSlot = (FrameSlot + 1) % MAX_FRAMES_IN_FLIGHT;

    const LifetimeId allocType = (LifetimeId)(LIFETIME_ID_FRAME + FrameSlot);
    FenceWait(max(FrameSlotFences[FrameSlot], LastUse[allocType]));
    ReleaseLifetimeId(allocType);
}

void ResourcesNotUse(LifetimeId allocType, FenceValue fence)
{
    assert(allocType < LIFETIME_ID_COUNT);
    LastUse[allocType] = max(LastUse[allocType], fence);
}

uint32_t ResourcesGetReleaseCount(LifetimeId allocType)
{
    assert(allocType < LIFETIME_ID_COUNT);
    return ReleaseCounts[allocType];
}

// ----------------------------------------------------------------------------
// Buffers
// ----------------------------------------------------------------------------
BufferHandle BufferCreate(const BufferDesc& desc, AllocationType allocType /*= AllocationType::SCENE*/)
{
    void* data = ArenaPush(ResourcesGetMemory(allocType), desc.Size, BUFFER_ALIGNMENT);
    if (data == NULL) {
        return BufferHandle::INVALID;
    }

    BufferSlot* slot;
    BufferHandle handle = BufferPool.Allocate(&slot);
    if (handle == BufferHandle::INVALID)
    {
        Trace("buffer pool full (%d buffers)\n", MAX_BUFFERS);
        return BufferHandle::INVALID;
    }

    slot->Data = data;
    slot->Size = desc.Size;
    slot->Type = desc.Type;
    slot->Flags = desc.Flags;
    slot->AllocationType = ResourcesGetLifetimeId(allocType);

    if (desc.InitialData) {
        memcpy(data, desc.InitialData, desc.Size);
    }

    return handle;
}

BufferHandle BufferCreate(size_t size, const void* initialData /*= NULL*/, AllocationType allocType /*= AllocationType::SCENE*/)
{
    return BufferCreate({ .Size = size, .InitialData = initialData }, allocType);
}

void* BufferGetData(BufferHandle buffer)
{
    BufferSlot* slot = BufferPool.Get(buffer);
    return slot ? BufferPool.Get(buffer)->Data : 0;
}

size_t BufferGetSize(BufferHandle buffer)
{
    BufferSlot* slot = BufferPool.Get(buffer);
    return slot ? BufferPool.Get(buffer)->Size : 0;
}

BufferType BufferGetType(BufferHandle buffer)
{
    BufferSlot* slot = BufferPool.Get(buffer);
    return slot ? BufferPool.Get(buffer)->Type : BufferType::RAW;
}

BufferFlags BufferGetFlags(BufferHandle buffer)
{
    BufferSlot* slot = BufferPool.Get(buffer);
    return slot ? BufferPool.Get(buffer)->Flags : BufferFlags::NONE;
}
bool BufferResolve(BufferHandle buffer, BufferView* view)
{
    assert(view != NULL);
    BufferSlot* slot = BufferPool.Get(buffer);
    if (slot)
    {
        view->Data = slot->Data;
        view->Size = slot->Size;
        view->AllocationType = slot->AllocationType;
        return true;
    }
    return false;
}

// ----------------------------------------------------------------------------
// Input Layout
// ----------------------------------------------------------------------------
static void InputLayoutInitialize(InputLayout* layout, const InputElementDescriptor* elements, int numElements)
{
    memcpy(layout->Elements, elements, numElements * sizeof(InputElementDescriptor));
    layout->NumElements = numElements;
    layout->Stride = (uint32_t)InputStreamStride(layout->Elements, numElements);
    layout->Position = InputStreamElementByType(layout->Elements, numElements, InputElementType::POSITION);
    layout->Texcoord = InputStreamElementByType(layout->Elements, numElements, InputElementType::TEXCOORD);
    layout->Texcoord1 = InputStreamElementByType(layout->Elements, numElements, InputElementType::TEXCOORD, 1);
    layout->Color = InputStreamElementByType(layout->Elements, numElements, InputElementType::COLOR);
    layout->Normal = InputStreamElementByType(layout->Elements, numElements, InputElementType::NORMAL);
}

InputLayoutHandle InputLayoutCreate(const InputElementDescriptor* elements, int numElements, AllocationType allocType /*= AllocationType::SCENE*/)
{
    if (elements == NULL || numElements <= 0 || numElements > MAX_INPUT_ELEMENTS)
    {
        Trace("input layout needs 1 to %d elements\n", MAX_INPUT_ELEMENTS);
        return InputLayoutHandle::INVALID;
    }

    InputElementDescriptor resolved[MAX_INPUT_ELEMENTS];
    memcpy(resolved, elements, numElements * sizeof(InputElementDescriptor));
    InputStreamComputeOffsets(resolved, numElements);

    const InputElementDescriptor* position = InputStreamElementByType(resolved, numElements, InputElementType::POSITION);
    if (position == NULL)
    {
        Trace("input layout without a position element\n");
        return InputLayoutHandle::INVALID;
    }

    InputLayoutSlot* slot;
    InputLayoutHandle handle = InputLayoutPool.Allocate(&slot);
    if (handle != InputLayoutHandle::INVALID)
    {
        InputLayoutInitialize(&slot->InputLayout, resolved, numElements);
        slot->AllocationType = ResourcesGetLifetimeId(allocType);
    }
    else {
        Trace("input layout pool full (%d layouts)\n", MAX_INPUT_ELEMENTS);
    }

    return handle;
}

const InputLayout* InputLayoutResolve(InputLayoutHandle layout)
{
    const InputLayoutSlot* slot = InputLayoutPool.Get(layout);
    if (slot == NULL) {
        return NULL;
    }
    return &slot->InputLayout;
}

// ----------------------------------------------------------------------------
// Shaders
// ----------------------------------------------------------------------------
ShaderHandle ShaderCreate(const ShaderDesc& desc, AllocationType allocType /*= Allocation::SCENE*/)
{
    if (desc.PixelShader == NULL)
    {
        Trace("Shader without a pixel shader function\n");
        return ShaderHandle::INVALID;
    }

    ShaderSlot* slot;
    ShaderHandle handle = ShaderPool.Allocate(&slot);
    if (handle == ShaderHandle::INVALID)
    {
        Trace("shader pool full (%d shaders)\n", MAX_SHADERS);
        return handle;
    }

    slot->Desc = desc;
    slot->AllocationType = ResourcesGetLifetimeId(allocType);

    return handle;
}

// ----------------------------------------------------------------------------
// Pipeline Objects
// ----------------------------------------------------------------------------
static OutputMergerState ResolveOutputMerger(const BlendDesc& desc)
{
    const RenderTargetBlendDesc& blend = desc.RenderTarget;
    const uint8_t writeMask = blend.RenderTargetWriteMask & COLOR_WRITE_ENABLE_ALL;

    OutputMergerState state = {};
    state.AlphaToCoverage = desc.AlphaToCoverageEnabled;
    state.Blend = blend;
    state.WriteMask = ((writeMask & COLOR_WRITE_ENABLE_RED)   ? 0x00ff0000u : 0) |
                      ((writeMask & COLOR_WRITE_ENABLE_GREEN) ? 0x0000ff00u : 0) |
                      ((writeMask & COLOR_WRITE_ENABLE_BLUE)  ? 0x000000ffu : 0) |
                      ((writeMask & COLOR_WRITE_ENABLE_ALPHA) ? 0xff000000u : 0);

    const bool copies = !blend.LogicOpEnable || blend.LogicOp == LogicOperation::COPY;
    state.Opaque = !blend.BlendEnable && copies && writeMask == COLOR_WRITE_ENABLE_ALL && !desc.AlphaToCoverageEnabled;
    state.MergeQuad = SelectMergeQuad(&state);

    return state;
}

static RasterizerState ResolveRasterizer(const RasterizerDesc& desc)
{
    RasterizerState state = {};
    state.DrawMode = desc.DrawMode;
    state.CullMode = desc.CullMode;
    return state;
}

static DepthStencilState ResolveDepthStencil(const DepthStencilDesc& desc)
{
    DepthStencilState state = {};
    state.DepthEnabled = desc.DepthEnabled;
    state.DepthWriteEnabled = desc.DepthWriteEnabled;
    state.DepthFunc = desc.DepthFunc;
    state.HiZCull = desc.DepthEnabled && (desc.DepthFunc == ComparisonFunc::LESS || desc.DepthFunc == ComparisonFunc::LESS_EQUAL || desc.DepthFunc == ComparisonFunc::EQUAL);
    return state;
}

PipelineHandle PipelineCreate(const PipelineDesc& desc, AllocationType allocType /*= AllocationType::SCENE*/)
{
    const InputLayout* layout = InputLayoutResolve(desc.Layout);
    if (layout == NULL)
    {
        Trace("pipeline without a valid input layout\n");
        return PipelineHandle::INVALID;
    }

    ShaderDesc shader = { .PixelShader = ShadePixelDefault };
    if (desc.PixelShader != ShaderHandle::INVALID)
    {
        const ShaderSlot* shaderSlot = ShaderPool.Get(desc.PixelShader);
        if (shaderSlot == NULL)
        {
            Trace("pipeline with a destroyed or released shader\n");
            return PipelineHandle::INVALID;
        }
        shader = shaderSlot->Desc;
    }

    if (desc.BlendState.RenderTarget.BlendEnable && desc.BlendState.RenderTarget.LogicOpEnable)
    {
        Trace("pipeline without blending and a logic op, only one can be enabled\n");
        return PipelineHandle::INVALID;
    }

    Arena* allocator = ResourcesGetMemory(allocType);
    size_t mark = ArenaMark(allocator);

    Pipeline* pipeline = ArenaPushArray<Pipeline>(allocator, 1);
    if (pipeline == NULL) {
        return PipelineHandle::INVALID;
    }

    PipelineSlot* slot;
    PipelineHandle handle = PipelinePool.Allocate(&slot);
    if (handle != PipelineHandle::INVALID)
    {
        pipeline->PixelShader = shader.PixelShader;
        pipeline->ShaderCanDiscard = shader.CanDiscard;
        pipeline->OutputMerger = ResolveOutputMerger(desc.BlendState);
        pipeline->Rasterizer = ResolveRasterizer(desc.RasterizerState);
        pipeline->DepthStencil = ResolveDepthStencil(desc.DepthStencilState);
        InputLayoutInitialize(&pipeline->Layout, layout->Elements, layout->NumElements);

        slot->Data = pipeline;
        slot->AllocationType = ResourcesGetLifetimeId(allocType);
    }
    else
    {
        Trace("pipeline pool full (%d pipelines)\n", MAX_PIPELINES);
        ArenaPopTo(allocator, mark);
    }

    return handle;
}

const struct Pipeline* PipelineResolve(PipelineHandle pipeline, LifetimeId* allocType)
{
    const PipelineSlot* slot = PipelinePool.Get(pipeline);
    if (slot != NULL)
    {
        if (allocType) {
            *allocType = slot->AllocationType;
        }
        return slot->Data;
    }

    return NULL;
}

// ----------------------------------------------------------------------------
// Render Targets
// ----------------------------------------------------------------------------
static SamplePath SelectSamplePath(const SamplerDesc& desc)
{
    if (desc.AddressU != desc.AddressV) {
        return SamplePath::GENERIC;
    }

    if (desc.AddressU == TextureAddressMode::WRAP)
    {
        if (desc.Filter == SamplerFilter::POINT) return SamplePath::POINT_WRAP;
        if (desc.Filter == SamplerFilter::UNREAL) return SamplePath::UNREAL_WRAP;
    }

    if (desc.AddressU == TextureAddressMode::CLAMP && desc.Filter == SamplerFilter::BILINEAR) {
        return SamplePath::BILINEAR_CLAMP;
    }

    return SamplePath::GENERIC;
}

RenderTargetHandle RenderTargetCreate(const RenderTargetDesc& desc, AllocationType allocType /*= AllocationType::SCENE*/)
{
    if (desc.Width == 0 || desc.Height == 0 || desc.Width > MAX_RENDER_TARGET_WIDTH || desc.Height > MAX_RENDER_TARGET_HEIGHT)
    {
        Trace("render target size %ux%u not supported\n", desc.Width, desc.Height);
        return RenderTargetHandle::INVALID;
    }

    const int numTiles = RenderTargetTileCount((int)desc.Width, (int)desc.Height);
    const size_t numPixels = (size_t)numTiles * TILE_WIDTH * TILE_HEIGHT;

    Arena* allocator = ResourcesGetMemory(allocType);
    size_t mark = ArenaMark(allocator);

    RenderTargetView view =
    {
        .Width = (int)desc.Width,
        .Height = (int)desc.Height,
        .Color = ArenaPushArray<uint32_t>(allocator, numPixels, 64),
        .Depth = ArenaPushArray<float>(allocator, numPixels, 64),
        .HiZ   = ArenaPushArray<HiZTile>(allocator, numTiles, 64),
        .HiZGeneration = ArenaPushArray<uint32_t>(allocator, 1, 64)
    };
    if (view.Color == NULL || view.Depth == NULL || view.HiZ == NULL || view.HiZGeneration == NULL)
    {
        ArenaPopTo(allocator, mark);
        return RenderTargetHandle::INVALID;
    }

    RenderTargetSlot* slot;
    RenderTargetHandle handle = RenderTargetPool.Allocate(&slot);
    if (handle == RenderTargetHandle::INVALID)
    {
        Trace("render target pool full (%d render targets)\n", MAX_RENDER_TARGETS);
        ArenaPopTo(allocator, mark);
        return handle;
    }

    memset(view.Color, 0, numPixels * sizeof(uint32_t));
    for (size_t i = 0; i < numPixels; ++i) {
        view.Depth[i] = 1.0f;
    }
    for (size_t i = 0; i < numTiles; ++i) {
        HiZTileClear(&view.HiZ[i], 1.0f, 0);
    }
    *view.HiZGeneration = 0;

    slot->View = view;
    slot->AllocationType = ResourcesGetLifetimeId(allocType);

    return handle;
}

bool RenderTargetGetSize(RenderTargetHandle renderTarget, uint32_t* width, uint32_t* height)
{
    const RenderTargetSlot* slot = RenderTargetPool.Get(renderTarget);
    if (slot == NULL) {
        return false;
    }

    *width = slot->View.Width;
    *height = slot->View.Height;

    return true;
}

bool RenderTargetResolve(RenderTargetHandle renderTarget, RenderTargetView* view, LifetimeId* allocType)
{
    const RenderTargetSlot* slot = RenderTargetPool.Get(renderTarget);
    if (slot == NULL) {
        return false;
    }

    *view = slot->View;
    *allocType = slot->AllocationType;

    return true;
}

// ----------------------------------------------------------------------------
// Render Targets
// ----------------------------------------------------------------------------
SamplerHandle SamplerCreate(const SamplerDesc& desc, AllocationType allocType /*= AllocationType::SCENE*/)
{
    if (desc.Filter > SamplerFilter::UNREAL || desc.AddressU > TextureAddressMode::MIRROR_ONCE || desc.AddressV > TextureAddressMode::MIRROR_ONCE)
    {
        Trace("sampler with an invalid filter or address mode\n");
        return SamplerHandle::INVALID;
    }
    if (!(desc.MinLOD <= desc.MaxLOD))
    {
        Trace("sampler with MinLOD %f above MaxLOD %f\n", desc.MinLOD, desc.MaxLOD);
        return SamplerHandle::INVALID;
    }

    SamplerSlot* slot;
    SamplerHandle handle = SamplerPool.Allocate(&slot);
    if (handle == SamplerHandle::INVALID)
    {
        Trace("sampler pool full (%d samples)\n", MAX_SAMPLERS);
        return handle;
    }

    const float* border = desc.BorderColor;
    slot->State =
    {
        .Filter = desc.Filter,
        .AddressU = desc.AddressU,
        .AddressV = desc.AddressV,
        .BorderColor = RGBA8FromColor4(Saturate(border[0]),Saturate(border[1]),Saturate(border[2]),Saturate(border[3])),
        .MipLODBias = desc.MipLODBias,
        .MinLOD = desc.MinLOD,
        .MaxLOD = desc.MaxLOD,
        .Path = SelectSamplePath(desc)
    };
    slot->AllocationType = ResourcesGetLifetimeId(allocType);

    return handle;
}

bool SamplerResolve(SamplerHandle sampler, struct Sampler* state)
{
    const SamplerSlot* slot = SamplerPool.Get(sampler);
    if (slot == NULL) {
        return false;
    }

    *state = slot->State;

    return true;
}