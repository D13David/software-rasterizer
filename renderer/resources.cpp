#include "renderer/resources_internal.h"
#include "renderer/raster.h"
#include "renderer/raster_types.h"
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

PJD_DEFINE_POOL(Buffer, MAX_BUFFERS);

static Arena LifetimeMemory[(int)Lifetime::COUNT];
static Arena ScratchMemory;

static size_t SizeOrDefault(size_t size, size_t fallback)
{
    return size != 0 ? size : fallback;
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

    BufferPoolReset();
    TexturePoolReset();
    MeshPoolReset();

    return ok;
}

void ResourcesDestroy()
{
    BufferPoolReset();
    TexturePoolReset();
    MeshPoolReset();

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

    MeshPoolReleaseLifetime(lifetime);
    TexturePoolReleaseLifetime(lifetime);
    BufferPoolReleaseLifetime(lifetime);

    ArenaReset(ResourcesGetMemory(lifetime));
}

// ----------------------------------------------------------------------------
// BufferPool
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