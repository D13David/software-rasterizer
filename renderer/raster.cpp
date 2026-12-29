#include "renderer/raster.h"
#include "common/thread_pool.h"
#include "common/profile.h"
#include "renderer/raster_internal.h"
#include "renderer/resources_internal.h"
#include "renderer/texture_loader.h"
#include "renderer/export_buffer.h"
#include "renderer/raster2d_internal.h"
#include "renderer/commandlist_internal.h"

#include <float.h>

#define EXPORT_BUFFER_SIZE (128 * 1024 * 1024)
#define EXPORT_BUFFER_MAX_REGIONS (EXPORT_BUFFER_SIZE / (sizeof(ExportTriangle) * 8))
#define EXPORT_BUFFER_MAX_TRIANGLES (EXPORT_BUFFER_SIZE / sizeof(ExportTriangle))
#define THREAD_POOL_MAX_JOBS (1024 * 32)

static_assert(MAX_RENDER_TARGET_WIDTH* SUBPIXEL_SCALE <= INT16_MAX && MAX_RENDER_TARGET_HEIGHT * SUBPIXEL_SCALE <= INT16_MAX, "screen positions are 16 bit fixed point");

RasterContext       Ctx;
ThreadPoolHandle    ThreadPool;
vec2i               TileIndexToCoord[TILE_WIDTH * TILE_HEIGHT];
int                 CoordToTileIndex[TILE_WIDTH][TILE_HEIGHT];

DrawCallState       DrawStates[MAX_DRAWS_PER_FLUSH];
ExportTexcoord1*    ExportTexcoords1;
PJD_THREAD_LOCAL const DrawCallState* CurrentDrawState;

static const uint32_t* PresentBuffer;

TextureView          CheckerboardView;

static BOOL         WireframeOverlay;
#if PJD_DEBUG_VIEW_ENABLED
static DebugMode    RequestedDebugMode;
#endif //PJD_DEBUG_VIEW_ENABLED

static int NumWorkerThreads()
{
#if 0
    return 1;
#else
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    return info.dwNumberOfProcessors;
#endif
}

static size_t SwapchainMemorySize()
{
    return SwapChainBufferCount * ArenaPushSize((size_t)SwapChainWidth * SwapChainHeight * sizeof(uint32_t), 64);
}

// this holds every subsystem that whats to consume space with arena allocator in persistence memory
static size_t EnginePersistenceMemorySize(int numThreads)
{
    return BinningMemorySize()
        + ExportBufferMemorySize(EXPORT_BUFFER_SIZE, EXPORT_BUFFER_MAX_REGIONS)
        + ArenaPushSize(EXPORT_BUFFER_MAX_TRIANGLES * sizeof(ExportTexcoord1), 64)
        + SwapchainMemorySize()
        + ThreadPoolMemorySize(numThreads, THREAD_POOL_MAX_JOBS)
        + ArenaPushSize(EXPORT_BUFFER_MAX_REGIONS * sizeof(ExportSpan))
        + TexturesBuiltinMemorySize();
}

void RasterizerInitialize(const RasterizerInitDesc& init)
{
    const SwapChainDesc& swapChain = init.SwapChain;
    CHECKED(swapChain.Width > 0 && swapChain.Width <= MAX_RENDER_TARGET_WIDTH);
    CHECKED(swapChain.Height > 0 && swapChain.Height <= MAX_RENDER_TARGET_HEIGHT);
    CHECKED(swapChain.BufferCount <= MAX_SWAPCHAIN_BUFFERS);

    SwapChainWidth = (int)swapChain.Width;
    SwapChainHeight = (int)swapChain.Height;
    SwapChainBufferCount = swapChain.BufferCount != 0 ? (int)swapChain.BufferCount : 2;
    FrameBuffer = NULL;
    PresentBuffer = NULL;

    Ctx.Target = {};

#if PJD_DEBUG_VIEW_ENABLED
    RequestedDebugMode = DebugMode::NONE;
#endif
    WireframeOverlay = false;

    const int numThreads = NumWorkerThreads();

    CHECKED(ResourcesInitialize(init.Memory, EnginePersistenceMemorySize(numThreads)));
    Arena* persistentMemory = ResourcesGetMemory(AllocationType::PERSISTENT);

    ThreadPool = ThreadPoolCreate(persistentMemory, numThreads, THREAD_POOL_MAX_JOBS);
    assert(ThreadPool != NULL);

    ExportBuffer = ExportBufferCreate(persistentMemory, EXPORT_BUFFER_SIZE, EXPORT_BUFFER_MAX_REGIONS);
    assert(ExportBuffer != NULL);

    ExportTexcoords1 = ArenaPushArray<ExportTexcoord1>(persistentMemory, EXPORT_BUFFER_MAX_TRIANGLES, 64);
    CHECKED(ExportTexcoords1 != NULL);

    Batch.Draws = BatchDraws;
    Batch.Chunks = BatchChunks;
#if PJD_USE_RENDER_STATS
    Batch.ChunkStats = BatchChunkStats;
#endif // PJD_USE_RENDER_STATS
    Batch.NumChunks = 0;
    Batch.MaxSpans = (int)EXPORT_BUFFER_MAX_REGIONS;
    Batch.Spans = ArenaPushArray<ExportSpan>(persistentMemory, Batch.MaxSpans);
    Batch.NumSpans.store(0, std::memory_order_relaxed);
    assert(Batch.Spans != NULL);
    TransformedChunks = 0;

    for (int i = 0; i < SwapChainBufferCount; ++i) 
    {
        const size_t numPixels = (int)SwapChainWidth * SwapChainHeight;
        SwapChainBuffers[i] = ArenaPushArray<uint32_t>(persistentMemory, numPixels, 64);
        CHECKED(SwapChainBuffers[i] != NULL);
        memset(SwapChainBuffers[i], 0, numPixels * sizeof(uint32_t));
    }

    for (int i = 0; i < TILE_WIDTH * TILE_HEIGHT; ++i) {
        MortonDecode6Bit(i, &TileIndexToCoord[i][0], &TileIndexToCoord[i][1]);
    }
    for (int y = 0; y < TILE_HEIGHT; ++y)
    {
        for (int x = 0; x < TILE_WIDTH; ++x) {
            CoordToTileIndex[y][x] = MortonEncode6Bit(x, y);
        }
    }

    TriangleBinningInitialize(persistentMemory);

    CHECKED(TexturesCreateBuiltins());
    CHECKED(TextureResolve(TextureGetCheckerboard(), &CheckerboardView));
    
    NumPendingDraws = 0;
    PendingWireframe = false;
    FlushInProgress = false;
    IsExecuting = false;

    RenderThreadStart(SwapChainBufferCount);
}

void RasterizerDestroy()
{
    RenderThreadStop();

    ThreadPoolDestroy(ThreadPool, ShutdownMode::IMMEDIATE);
    ThreadPool = NULL;

    ExportBufferDestroy(ExportBuffer);
    ExportBuffer = NULL;

    ResourcesDestroy();
}

void SetWireframeOverlay(bool enabled)
{
    WireframeOverlay = enabled;
}

#if PJD_DEBUG_VIEW_ENABLED
void SetDebugMode(DebugMode mode)
{
    RequestedDebugMode = mode;
}
#endif

ExportBufferStats GetExportBufferStats()
{
    return ExportBufferGetStats(ExportBuffer);
}

ExecuteSettings RasterGetExecuteSettings()
{
    ExecuteSettings settings = {};
    settings.WireframeOverlay = WireframeOverlay;
#if PJD_DEBUG_VIEW_ENABLED
    settings.DebugMode = (uint8_t)RequestedDebugMode;
#endif // PJD_DEBUG_VIEW_ENABLED
    return settings;
}

void GetSwapchainSize(uint32_t* width, uint32_t* height)
{
    assert(width && height);
    *width = (uint32_t)Ctx.Target.Width;
    *height = (uint32_t)Ctx.Target.Height;
}

const void* PresentBegin()
{
    const uint32_t frame = RenderThreadPresentBegin();
    if (frame == UINT32_MAX) {
        return NULL;
    }

    PresentBuffer = SwapChainBuffers[frame % SwapChainBufferCount];
    return PresentBuffer;
}

void PresentEnd()
{
    PresentBuffer = NULL;
    RenderThreadPresentEnd();
}

void BeginFrame()
{
    ResourcesBeginFrame();
    RenderThreadBeginFrame();
}

void ExecuteFrameBegin()
{
    FrameBuffer = NULL;
    ExportBufferPublishStats(ExportBuffer);

#if PJD_USE_RENDER_STATS
    RenderStatsPublish();
#endif // PJD_USE_RENDER_STATS
}

void SaveScreenshot(const char* filename)
{
    assert(PresentBuffer != NULL && "SaveScreenshot outside of PresentBegin and PresentEnd");
    if (PresentBuffer != NULL) {
        ImageWriteTga(filename, SwapChainWidth, SwapChainHeight, (uint8_t*)PresentBuffer);
    }
}