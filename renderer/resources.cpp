#include "renderer/resources.h"
#include "renderer/resources_internal.h"
#include "renderer/raster.h"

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

    return ok;
}

void ResourcesDestroy()
{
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

Arena* ResourcesGetScratchScratch()
{
    return &ScratchMemory;
}

void ResourcesRelease(Lifetime lifetime)
{
    assert(lifetime == Lifetime::SCENE || lifetime == Lifetime::FRAME);

    ArenaReset(ResourcesGetMemory(lifetime));
}