#include "renderer/resources_internal.h"
#include "renderer/raster.h"
#include "renderer/raster_internal.h"
#include "renderer/raster_types.h"
#include "renderer/input_stream.h"
#include "common/handle_pool.h"

#define DEFAULT_PERSISTENT_SIZE ((size_t)64 * 1024 * 1024)
#define DEFAULT_SCENE_SIZE      ((size_t)1024 * 1024 * 1024)
#define DEFAULT_FRAME_SIZE      ((size_t)64 * 1024 * 1024)
#define DEFAULT_SCRATCH_SIZE    ((size_t)256 * 1024 * 1024)

#define BUFFER_ALIGNMENT 64

struct BufferSlot
{
    void*    Data;
    size_t   Size;
    Lifetime Lifetime;
};

struct InputLayoutSlot
{
    InputLayout InputLayout;
    Lifetime    Lifetime;
};

struct PipelineSlot
{
    Pipeline* Data;
    Lifetime  Lifetime;
};

PJD_DEFINE_POOL(Buffer, MAX_BUFFERS);
PJD_DEFINE_POOL(InputLayout, MAX_INPUT_LAYOUTS);
PJD_DEFINE_POOL(Pipeline, MAX_PIPELINES);

static Arena LifetimeMemory[(int)Lifetime::COUNT];
static Arena ScratchMemory;
static uint32_t ReleaseCounts[(int)Lifetime::COUNT];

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
    PipelinePoolReset();
}

static void ReleaseResourcePools(Lifetime lifetime)
{
    MeshPoolReleaseLifetime(lifetime);
    TexturePoolReleaseLifetime(lifetime);
    BufferPoolReleaseLifetime(lifetime);
    InputLayoutPoolReleaseLifetime(lifetime);
    PipelinePoolReleaseLifetime(lifetime);
}

bool ResourcesInitialize(const MemoryDesc& desc, size_t engineSize)
{
    const size_t sizes[(int)Lifetime::COUNT] =
    {
        SizeOrDefault(desc.PersistentSize, DEFAULT_PERSISTENT_SIZE) + engineSize,
        SizeOrDefault(desc.SceneSize, DEFAULT_SCENE_SIZE),
        SizeOrDefault(desc.FrameSize, DEFAULT_FRAME_SIZE)
    };
    static const char* names[(int)Lifetime::COUNT] = { "persistent", "scene", "frame" };

    bool ok = true;
    for (int i = 0; i < (int)Lifetime::COUNT; ++i) {
        ok &= ArenaCreate(&LifetimeMemory[i], names[i], sizes[i]);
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

Arena* ResourcesGetMemory(Lifetime lifetime)
{
    assert(lifetime < Lifetime::COUNT);
    return &LifetimeMemory[(int)lifetime];
}

Arena* ResourcesGetScratchMemory()
{
    return &ScratchMemory;
}

void ResourcesRelease(Lifetime lifetime)
{
    assert(lifetime == Lifetime::SCENE || lifetime == Lifetime::FRAME);

    FlushDraws();

    ReleaseResourcePools(lifetime);

    ArenaReset(ResourcesGetMemory(lifetime));
    ++ReleaseCounts[(int)lifetime];
}

uint32_t ResourcesGetReleaseCount(Lifetime lifetime)
{
    assert(lifetime < Lifetime::COUNT);
    return ReleaseCounts[(int)lifetime];
}

// ----------------------------------------------------------------------------
// Buffers
// ----------------------------------------------------------------------------
BufferHandle BufferCreate(Lifetime lifetime, size_t size, const void* initialData /*= NULL*/)
{
    void* data = ArenaPush(ResourcesGetMemory(lifetime), size, BUFFER_ALIGNMENT);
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
    slot->Size = size;
    slot->Lifetime = lifetime;

    if (initialData) {
        memcpy(data, initialData, size);
    }

    return handle;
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

bool BufferResolve(BufferHandle buffer, BufferView* view)
{
    assert(view != NULL);
    BufferSlot* slot = BufferPool.Get(buffer);
    if (slot)
    {
        view->Data = slot->Data;
        view->Size = slot->Size;
        view->Lifetime = slot->Lifetime;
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
    layout->Color = InputStreamElementByType(layout->Elements, numElements, InputElementType::COLOR);
    layout->Normal = InputStreamElementByType(layout->Elements, numElements, InputElementType::NORMAL);
}

InputLayoutHandle InputLayoutCreate(Lifetime lifetime, const InputElementDescriptor* elements, int numElements)
{
    if (elements == NULL || numElements <= 0 || numElements >= MAX_INPUT_ELEMENTS)
    {
        Trace("input layout need 1 to %d elements\n", MAX_INPUT_ELEMENTS);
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
        slot->Lifetime = lifetime;
    }
    else {
        Trace("input layout ppol full (%d layouts)\n", MAX_INPUT_ELEMENTS);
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
// Pipeline Objects
// ----------------------------------------------------------------------------
PipelineHandle PipelineCreate(Lifetime lifetime, const PipelineDesc& desc)
{
    const InputLayout* layout = InputLayoutResolve(desc.Layout);
    if (layout == NULL)
    {
        Trace("pipeline without a valid input layout\n");
        return PipelineHandle::INVALID;
    }

    Arena* allocator = ResourcesGetMemory(lifetime);
    size_t mark = ArenaMark(allocator);

    Pipeline* pipeline = ArenaPushArray<Pipeline>(allocator, 1);
    if (pipeline == NULL) {
        return PipelineHandle::INVALID;
    }

    PipelineSlot* slot;
    PipelineHandle handle = PipelinePool.Allocate(&slot);
    if (handle != PipelineHandle::INVALID)
    {
        pipeline->PixelShader = desc.PixelShader ? desc.PixelShader : ShadePixelDefault;
        pipeline->ShaderCanDiscard = desc.PixelShader ? desc.ShaderCanDiscard : false;
        pipeline->DepthWriteEnabled = desc.DepthWrite;
        pipeline->Filter = desc.Filter;
        pipeline->Mode = desc.Mode;
        InputLayoutInitialize(&pipeline->Layout, layout->Elements, layout->NumElements);

        slot->Data = pipeline;
        slot->Lifetime = lifetime;
    }
    else
    {
        Trace("pipeline pool full (%d pipelines)\n", MAX_PIPELINES);
        ArenaPopTo(allocator, mark);
    }

    return handle;
}

const struct Pipeline* PipelineResolve(PipelineHandle pipeline, Lifetime* lifetime)
{
    const PipelineSlot* slot = PipelinePool.Get(pipeline);
    if (slot != NULL)
    {
        if (lifetime) {
            *lifetime = slot->Lifetime;
        }
        return slot->Data;
    }

    return NULL;
}