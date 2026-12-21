#include "renderer/raster.h"
#include "common/thread_pool.h"
#include "common/profile.h"
#include "common/parallel_for.h"
#include "renderer/raster_internal.h"
#include "renderer/resources_internal.h"
#include "renderer/texture_loader.h"
#include "renderer/export_buffer.h"
#include "renderer/raster2d_internal.h"
#include "renderer/commandlist_internal.h"

#include <float.h>
#include <algorithm>

#define EXPORT_BUFFER_SIZE (128 * 1024 * 1024)
#define EXPORT_BUFFER_MAX_REGIONS (EXPORT_BUFFER_SIZE / (sizeof(ExportTriangle) * 8))
#define THREAD_POOL_MAX_JOBS (1024 * 32)

#if !ENABLE_TILED_FRAMEBUFFER_LAYOUT
#   error "render targets are tiled"
#endif

static_assert(MAX_RENDER_TARGET_WIDTH* SUBPIXEL_SCALE <= INT16_MAX && MAX_RENDER_TARGET_HEIGHT * SUBPIXEL_SCALE <= INT16_MAX, "screen positions are 16 bit fixed point");

RasterContext       Ctx;
ThreadPoolHandle    ThreadPool;
vec2i               TileIndexToCoord[TILE_WIDTH * TILE_HEIGHT];
int                 CoordToTileIndex[TILE_WIDTH][TILE_HEIGHT];

DrawCallState       DrawStates[MAX_DRAWS_PER_FLUSH];
PJD_THREAD_LOCAL const DrawCallState* CurrentDrawState;

static uint32_t*    SwapChainBuffers[MAX_SWAPCHAIN_BUFFERS];
static int          SwapChainHeight;
static int          SwapChainWidth;
static int          SwapChainBufferCount;

static uint32_t*    FrameBuffer;

static const uint32_t* PresentBuffer;

static uint32_t     NumPendingDraws;
static bool         PendingWireframe;
static bool         FlushInProgress;

static const Pipeline* ExecPipeline;
static TextureView  ExecTexture;
static const void*  ExecConstants;
static float        ExecBlendFactor[4];
static Target2D     Exec2DTarget;
static ExecuteSettings ExecSettings;
static bool         IsExecuting;

static VertexTransformDraw  BatchDraws[MAX_DRAWS_PER_FLUSH];
static VertexTransformChunk BatchChunks[MAX_VERTEX_TRANSFORM_CHUNKS];
#if PJD_USE_RENDER_STATS
static VertexTransformStats BatchChunkStats[MAX_VERTEX_TRANSFORM_CHUNKS];
#endif // PJD_USE_RENDER_STATS
static VertexTransformBatch Batch;
static int                  TransformedChunks;

static TextureView          CheckerboardView;

static BOOL         WireframeOverlay;
#if PJD_DEBUG_VIEW_ENABLED
static DebugMode    RequestedDebugMode;
#endif //PJD_DEBUG_VIEW_ENABLED

static void FlushPendingDraws(bool);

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
        + SwapchainMemorySize()
        + ThreadPoolMemorySize(numThreads, THREAD_POOL_MAX_JOBS)
        + ArenaPushSize(EXPORT_BUFFER_MAX_REGIONS * sizeof(ExportSpan))
        + TexturesBuiltinMemorySize();
}

void RasterizerInitialize(const RasterizerDesc& init)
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
    Arena* persistentMemory = ResourcesGetMemory(Lifetime::PERSISTENT);

    ThreadPool = ThreadPoolCreate(persistentMemory, numThreads, THREAD_POOL_MAX_JOBS);
    assert(ThreadPool != NULL);

    ExportBuffer = ExportBufferCreate(persistentMemory, EXPORT_BUFFER_SIZE, EXPORT_BUFFER_MAX_REGIONS);
    assert(ExportBuffer != NULL);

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

//-----------------------------------------------------------------------------
// Backend
//-----------------------------------------------------------------------------
static bool HasRenderTarget()
{
    return Ctx.Target.Color != NULL;
}

static uint32_t* AcquireFrameBuffer()
{
    if (FrameBuffer == NULL) {
        FrameBuffer = SwapChainBuffers[RenderThreadAcquireFrameBuffer()];
    }
    return FrameBuffer;
}

static void ExecuteSetRenderTarget(const RenderTargetView& target)
{
    if (target.Color != Ctx.Target.Color && NumPendingDraws > 0) {
        FlushPendingDraws(true);
    }
    Ctx.Target = target;
}

static void ExecuteClear(rgba8 color)
{
    if (!HasRenderTarget()) {
        return;
    }

    FlushPendingDraws(true);

    PROFILE_AUTO("Frame Buffer Clear");

    const int numTiles = RenderTargetTileCount(Ctx.Target.Width, Ctx.Target.Height);
    const int bufferSize = numTiles * TILE_WIDTH * TILE_HEIGHT;

    rgba8* colorBuffer = (rgba8*)Ctx.Target.Color;
    for (int i = 0; i < bufferSize; ++i) {
        colorBuffer[i] = color;
    } 

    float* depthBuffer = (float*)Ctx.Target.Depth;
    for (int i = 0; i < bufferSize; ++i) {
        depthBuffer[i] = 1.0f;
    }

    for (int i = 0; i < numTiles; ++i) {
        Ctx.Target.TileZMax[i] = 1.0f;
    }
}

void WriteFramebufferDirect(int offset, rgba8 color)
{
    assert(offset < FRAME_BUFFER_PIXEL_COUNT);
    ((rgba8*)Ctx.Target.Color)[offset] = color;
}

void DrawPixel(int x, int y, rgba8 color)
{
    if (x < 0 || x >= PJD_FB_WIDTH || y < 0 || y >= PJD_FB_HEIGHT) {
        return;
    }
    assert(x < PJD_FB_WIDTH && y < PJD_FB_HEIGHT);
#if ENABLE_TILED_FRAMEBUFFER_LAYOUT
    int tx = x / TILE_WIDTH;
    int ty = y / TILE_HEIGHT;
    int offset = ((ty * TILE_COUNT_X + tx) * (TILE_WIDTH * TILE_HEIGHT)) + CoordToTileIndex[y-ty*TILE_WIDTH][x-tx*TILE_HEIGHT];
#else
    int offset = y * PJD_FB_WIDTH + x;
#endif
    WriteFramebufferDirect(offset, color);
}

void DrawPixelToScreen(int x, int y, rgba8 color)
{
    if (x < 0 || x >= SwapChainWidth || y < 0 || y >= SwapChainHeight) {
        return;
    }
    ((rgba8*)AcquireFrameBuffer())[y*PJD_FB_WIDTH+x] = color;
}

rgba8 SampleTextureLod(int sx, int sy, float u, float v, float mipLevel)
{
    const DrawCallState* state = CurrentDrawState;
    assert(state != NULL);
    const TextureView& texture = state->Texture;

    assert(texture.Data != NULL);

    if (state->Filter == TextureFilter::UNREAL)
    {
        static constexpr float shift[2][4] =
        { 
            { -0.5f, -1.0f,  0.0f,  0.5f },
            { -1.0f,  0.0f,  0.5f, -0.5f } 
        };
        
        const int index = ((sx & 1) << 1) | (sy & 1);
        u += shift[0][index] / texture.Width;
        v += shift[1][index] / texture.Height;
    }

    u = u - floorf(u);
    v = v - floorf(v);

    int mip = (int)(mipLevel + 0.5);
    uint32_t mipWidth = max(1u, texture.Width >> mip);
    uint32_t mipHeight = max(1u, texture.Height >> mip);

    uint32_t x = (int)(u * mipWidth);
    uint32_t y = (int)(v * mipHeight);

    rgba8* mipData = (rgba8*)(((uint8_t*)texture.Data) + texture.MipOffsets[mip]);
    return mipData[y * mipWidth + x];
}

static void RunDrawTrianglesWireframe(const ExportSpan* spans, int numSpans, rgba8 color)
{
    const ExportTriangle* triangles = (const ExportTriangle*)ExportBufferBase(ExportBuffer);

    for (int spanIndex = 0; spanIndex < numSpans; ++spanIndex)
    {
        for (uint32_t i = spans[spanIndex].First; i < spans[spanIndex].First + spans[spanIndex].Count; ++i)
        {
            const ExportTriangle* triangle = &triangles[i];
            if (!IsExportedTriangle(triangle) || DrawStates[triangle->DrawIndex].DrawMode != DrawMode::WIREFRAME) {
                continue;
            }

            const int16_t* X = triangle->Setup.X;
            const int16_t* Y = triangle->Setup.Y;

            Raster2DLine(Target2D::COLOR_BUFFER, X[0] >> SUBPIXEL_BITS, Y[0] >> SUBPIXEL_BITS, X[1] >> SUBPIXEL_BITS, Y[1] >> SUBPIXEL_BITS, color, 1);
            Raster2DLine(Target2D::COLOR_BUFFER, X[1] >> SUBPIXEL_BITS, Y[1] >> SUBPIXEL_BITS, X[2] >> SUBPIXEL_BITS, Y[2] >> SUBPIXEL_BITS, color, 1);
            Raster2DLine(Target2D::COLOR_BUFFER, X[2] >> SUBPIXEL_BITS, Y[2] >> SUBPIXEL_BITS, X[0] >> SUBPIXEL_BITS, Y[0] >> SUBPIXEL_BITS, color, 1);
        }
    }
}

static void BinAndRasterize(bool parallel, const ExportSpan* spans, int numSpans)
{
    const ExportTriangle* triangles = (const ExportTriangle*)ExportBufferBase(ExportBuffer);

    if (RunTriangleBinning(parallel, triangles, spans, numSpans))
    {
        RunRasterizeTriangles(parallel, triangles);
        return;
    }

    // bins overflowed, reduce the workload and retry: first try splitting the list of spans in half to preserve
    // lerger contiguous ranges
    if (numSpans > 1)
    {
        const int half = numSpans / 2;
        BinAndRasterize(parallel, spans, half);
        BinAndRasterize(parallel, spans + half, numSpans - half);
        return;
    }

    // even a single span is too large. split it's primtives in half, this guarantees progress as long as the span
    // contains more than one primitive
    assert(numSpans == 1 && spans[0].Count > 1);

    const uint32_t half = spans[0].Count / 2;
    const ExportSpan parts[2] =
    {
        { spans[0].Key, spans[0].First, half },
        { spans[0].Key, spans[0].First + half, spans[0].Count - half }
    };

    BinAndRasterize(parallel, &parts[0], 1);
    BinAndRasterize(parallel, &parts[1], 1);
}

static void DrawExportedSpans()
{
    const int numSpans = Batch.NumSpans.load(std::memory_order_relaxed);
    if (numSpans == 0) {
        return;
    }

    BinAndRasterize(true, Batch.Spans, numSpans);

    if (PendingWireframe) {
        RunDrawTrianglesWireframe(Batch.Spans, numSpans, COLOR(0.7, 0.7, 0.7));
    }

    Batch.NumSpans.store(0, std::memory_order_relaxed);
}

#if PJD_USE_RENDER_STATS
static void AddTransformStats(VertexTransformStats stats, int firstDropped)
{
    for (int i = firstDropped; i < Batch.NumChunks; ++i)
    {
        stats.Culled -= Batch.ChunkStats[i].Culled;
        stats.Clipped -= Batch.ChunkStats[i].Clipped;
        stats.Exported -= Batch.ChunkStats[i].Exported;
    }
    RENDER_STATS_ADD(TrianglesCulled, (int)stats.Culled);
    RENDER_STATS_ADD(TrianglesClipped, (int)stats.Clipped);
    RENDER_STATS_ADD(TrianglesRendered, (int)stats.Exported);
}
#endif // PJD_USE_RENDER_STATS

static void TransformPendingDraws()
{
    bool retriedEmpty = false;

    while (TransformedChunks < Batch.NumChunks)
    {
        const int firstSpan = Batch.NumSpans.load(std::memory_order_relaxed);
        Batch.SpillKey.store(UINT64_MAX, std::memory_order_relaxed);

        RENDER_STATS_ONLY(VertexTransformStats stats);
        RunVertexTransform(true, &Batch, TransformedChunks RENDER_STATS_ONLY_ARG(&stats));

        int numSpans = min(Batch.NumSpans.load(std::memory_order_relaxed), Batch.MaxSpans);
        std::sort(Batch.Spans + firstSpan, Batch.Spans + numSpans, [](const ExportSpan& a, const ExportSpan& b) {
            return a.Key < b.Key;
        });

        // if no spilling happened everything was transformed and we are done here
        const uint64_t spillKey = Batch.SpillKey.load(std::memory_order_relaxed);
        if (spillKey == UINT64_MAX)
        {
            RENDER_STATS_ONLY(AddTransformStats(stats, Batch.NumChunks));
            Batch.NumSpans.store(numSpans, std::memory_order_relaxed);
            TransformedChunks = Batch.NumChunks;
            return;
        }

        // when a chunk stopped at it's spill poit (out of export-buffer space), discard spans belonging to chunks after
        // the spilling chunk and transform then again after a export-buffer flush
        const uint32_t spillChunk = (uint32_t)(spillKey >> 32);
        const uint32_t exported = (uint32_t)spillKey;
        while (numSpans > firstSpan && (uint32_t)(Batch.Spans[numSpans - 1].Key >> 32) > spillChunk) {
            --numSpans;
        }
        Batch.NumSpans.store(numSpans, std::memory_order_relaxed);

        RENDER_STATS_ONLY(AddTransformStats(stats, (int)spillChunk + 1));

        // if the chunk can't make any progress, even after flushing th export-buffer, the chunk doesn't fit at all
        // skip the chunk after a retry to avoid getting stuck with this chunk forever
        const bool noProgress = numSpans == 0 && exported == 0 && (int)spillChunk == TransformedChunks;
        assert(!(noProgress && retriedEmpty) && "vertex transform chunk does not fit the export buffer");
        if (noProgress && retriedEmpty)
        {
            TransformedChunks = Batch.NumChunks;
            return;
        }
        retriedEmpty = noProgress;

        // process everything successfully exported so far, then retry the unfinished chunk
        DrawExportedSpans();
        ExportBufferReset(ExportBuffer, true);

        // advance the spilling chunk past the primitives that where already exported
        VertexTransformChunk& chunk = Batch.Chunks[spillChunk];
        chunk.FirstPrimitive += exported;
        chunk.NumPrimitives -= exported;

        // resume from the spilling chunk
        TransformedChunks = (int)spillKey;
    }
}

static void FlushPendingDraws(bool resetExportBuffer)
{
    if (FlushInProgress) {
        return;
    }

    FlushInProgress = true;

    TransformPendingDraws();
    DrawExportedSpans();

    NumPendingDraws = 0;
    Batch.NumChunks = 0;
    TransformedChunks = 0;
    PendingWireframe = false;

    FlushInProgress = false;

    if (resetExportBuffer) {
        ExportBufferReset(ExportBuffer, true);
    }
}

void BeginFrame()
{
    ResourcesRelease(Lifetime::FRAME);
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

static void ExecuteDrawTriangleList(const CmdDataDrawTriangleList* cmd)
{
    const Pipeline* pipeline = ExecPipeline;
    if (pipeline == NULL || !HasRenderTarget()) {
        return;
    }

    DrawCallState state;
    state.PixelShader = pipeline->PixelShader;
    state.Constants = ExecConstants;
    state.Texture = ExecTexture;
    state.Filter = pipeline->Filter;
    state.DrawMode = ExecSettings.WireframeOverlay ? DrawMode::WIREFRAME : pipeline->Mode;
    state.DepthWriteEnabled = pipeline->DepthWriteEnabled;
    state.ShaderCanDiscard = pipeline->ShaderCanDiscard;
    state.OutputMerger = &pipeline->OutputMerger;
    state.OpaqueOutput = pipeline->OutputMerger.Opaque;
    memcpy(state.BlendFactor, ExecBlendFactor, sizeof(state.BlendFactor));

    const int numPrimitives = cmd->NumPrimitives;
    int first = 0;

    while (first < numPrimitives)
    {
        if (NumPendingDraws == MAX_DRAWS_PER_FLUSH || Batch.NumChunks == MAX_VERTEX_TRANSFORM_CHUNKS) {
            FlushPendingDraws(true);
        }

        const uint32_t drawIndex = NumPendingDraws++;
        DrawStates[drawIndex] = state;

        VertexTransformDraw& draw = BatchDraws[drawIndex];
        draw.Data = cmd->Vertices;
        draw.Indices = cmd->Indices;
        draw.Layout = &pipeline->Layout;
        draw.DrawIndex = drawIndex;
        Matrix4Copy(cmd->Transform, draw.Transform);

        PendingWireframe |= (state.DrawMode == DrawMode::WIREFRAME);

        // split the draw into fixed size chunks so vertex transformation can be distributed across worker threads and processed incrementally
        for (; first < numPrimitives && Batch.NumChunks < MAX_VERTEX_TRANSFORM_CHUNKS; first += THREAD_GROUP_SIZE_VTRANSFORM)
        {
            BatchChunks[Batch.NumChunks++] =
            {
                drawIndex, (uint32_t)first, (uint32_t)min(THREAD_GROUP_SIZE_VTRANSFORM, numPrimitives - first)
            };
        }
    }
}

struct ResolveContext
{
    uint32_t* Dest;
    int       Width;
    int       Height;
};

static void ResolveTiles(size_t id, int startTile, int endTile, void* context)
{
    const ResolveContext* resolve = (const ResolveContext*)context;
    const int PixelsPerTile = TILE_WIDTH * TILE_HEIGHT;

    const int width = min(PJD_FB_WIDTH, resolve->Width);
    const int height = min(PJD_FB_HEIGHT, resolve->Height);
    const uint32_t* TileBuffer = Ctx.Target.Color + startTile * PixelsPerTile;
    
    for (int tileIndex = startTile; tileIndex < endTile; ++tileIndex, TileBuffer += PixelsPerTile)
    {
        int tileOriginX = (tileIndex % TILE_COUNT_X) * TILE_WIDTH;
        int tileOriginY = (tileIndex / TILE_COUNT_X) * TILE_HEIGHT;

        int tileHeight = min(tileOriginY + TILE_HEIGHT, height) - tileOriginY;
        int tileWidth = min(tileOriginX + TILE_WIDTH, width) - tileOriginX;
        if (tileWidth <= 0 || tileHeight <= 0) {
            continue;
        }

        uint32_t scratch[TILE_WIDTH * TILE_HEIGHT];

        for (int pos = 0; pos < PixelsPerTile; ++pos)
        {
            int x, y;
            MortonDecode6Bit(pos, &x, &y);
            scratch[y * TILE_WIDTH + x] = TileBuffer[pos];
        }

        for (int y = 0; y < tileHeight; ++y)
        {
            memcpy(
                &resolve->Dest[(tileOriginY + y) * resolve->Width + tileOriginX],
                &scratch[y * TILE_WIDTH],
                tileWidth * sizeof(uint32_t));
        }
    }
}

static void ResolveTo(uint32_t* dest, int width, int height)
{
    ResolveContext context = { dest, width,height };
    ParallelFor(ThreadPool, 0, TILE_COUNT_X * TILE_COUNT_Y, 8, ResolveTiles, true, &context);
}

static void ExecuteResolveFrameBuffer()
{
    if (!HasRenderTarget()) {
        return;
    }

    FlushPendingDraws(false);

    PROFILE_AUTO("Resolve");

#if DEBUG_TILE_CLASSIFICATION
    if (Ctx.DebugMode == DebugMode::TILE_CLASSIFICATION) {
        DebugViewTileCoverage();
    }
#endif 

#if PJD_DEBUG_VIEW_ENABLED
    if (Ctx.DebugMode == DebugMode::DEPTH_BUFFER)
    {
        // just overrid the colorbuffer so tile resolve is done automatically
        for (int i = 0; i < FRAME_BUFFER_PIXEL_COUNT; ++i)
        {
            const float zf = 1000.0f;
            const float zn = 10.0f;
            float z = (zn * zf) / (zf - ((float*)Ctx.Target.Depth)[i] * (zf - zn));
            Ctx.Target.Color[i] = COLOR(Saturate(z / zf), 0, 0);
        }
    }
#endif

    ResolveTo(AcquireFrameBuffer(), SwapChainWidth, SwapChainHeight);

    ExportBufferReset(ExportBuffer, true);
}

static void ExecuteResolveToTexture(const TextureView& view)
{
    if (!HasRenderTarget()) {
        return;
    }

    FlushPendingDraws(true);

    PROFILE_AUTO("Resolve");
    ResolveTo((uint32_t*)view.Data, view.Width, view.Height);
}

static bool Begin2D(Target2D* target)
{
    *target = Exec2DTarget;
    if (Exec2DTarget == Target2D::COLOR_BUFFER) 
    {
        if (!HasRenderTarget()) {
            return false;
        }
        FlushPendingDraws(true);
    }
    else {
        RenderThreadAcquireFrameBuffer();
    }
    return true;
}

static void ExecuteShape2D(CmdType type, const CmdDataDrawShape2D* cmd)
{
    Target2D target;
    if (!Begin2D(&target)) {
        return;
    }

    switch (type)
    {
    case CmdType::DRAWRECTANGLE:
        Raster2DRectangle(target, cmd->X, cmd->Y, cmd->W, cmd->H, cmd->Color, cmd->Style);
        break;
    case CmdType::DRAWCIRCLE:
        Raster2DCircle(target, cmd->X, cmd->Y, cmd->W, cmd->Color, cmd->Style);
        break;
    case CmdType::DRAWELLIPSE:
        Raster2DEllipse(target, cmd->X, cmd->Y, cmd->W, cmd->H, cmd->Color, cmd->Style);
        break;
    }
}

void ExecuteCommandList(const CommandList* list, size_t endOffset, const ExecuteSettings& settings)
{
    assert(!IsExecuting && "command list can't be submitted while on runs");
    if (IsExecuting) {
        return;
    }
    IsExecuting = true;

    ExecSettings = settings;
#if PJD_DEBUG_VIEW_ENABLED
    Ctx.DebugMode = (DebugMode)settings.DebugMode;
#endif // PJD_DEBUG_VIEW_ENABLED

    ExecPipeline = NULL;
    ExecTexture = CheckerboardView;
    ExecConstants = NULL;
    for (float& factor : ExecBlendFactor) {
        factor = 1.0f;
    }
    Exec2DTarget = Target2D::SCREEN;
    Ctx.Target = {};

    const uint8_t* ptr = list->Base;
    const uint8_t* end = list->Base + endOffset;

    while (ptr < end)
    {
        const CmdDataHeader* header = (const CmdDataHeader*)ptr;
        assert(header->Size > 0 && ptr + header->Size <= end);

        switch (header->Type)
        {
        case CmdType::CLEAR:
            ExecuteClear(((const CmdDataClear*)ptr)->Color);
            break;
        case CmdType::SETPIPELINE:
            ExecPipeline = ((const CmdDataSetPipeline*)ptr)->Pipeline;
            break;
        case CmdType::SETBLENDFACTOR:
            memcpy(ExecBlendFactor, ((const CmdDataSetBlendFactor*)ptr)->Factor, sizeof(ExecBlendFactor));
            break;
        case CmdType::SETTEXTURE:
            ExecTexture = ((const CmdDataSetTexture*)ptr)->View;
            break;
        case CmdType::SETRENDERTARGET:
            ExecuteSetRenderTarget(((const CmdDataSetRenderTarget*)ptr)->Target);
            break;
        case CmdType::SETCONSTANTS:
            ExecConstants = ((const CmdDataSetConstants*)ptr)->Data();
            break;
        case CmdType::DRAWTRIANGLELIST:
            ExecuteDrawTriangleList((const CmdDataDrawTriangleList*)ptr);
            break;
        case CmdType::RESOLVE:
            ExecuteResolveFrameBuffer();
            break;
        case CmdType::RESOLVETOTEXTURE:
            ExecuteResolveToTexture(((const CmdDataResolveToTexture*)ptr)->Texture);
            break;
        case CmdType::SET2DTARGET:
            Exec2DTarget = ((const CmdDataSet2DTarget*)ptr)->Target;
            break;
        case CmdType::DRAWLINE:
        {
            auto* cmd = (const CmdDataDrawLine*)ptr;
            Target2D target;
            if (Begin2D(&target)) {
                Raster2DLine(target, cmd->X0, cmd->Y0, cmd->X1, cmd->Y1, cmd->Color, cmd->Thickness, cmd->Style);
            }
            break;
        }
        case CmdType::DRAWRECTANGLE:
        case CmdType::DRAWCIRCLE:
        case CmdType::DRAWELLIPSE:
            ExecuteShape2D(header->Type, (const CmdDataDrawShape2D*)ptr);
            break;
        case CmdType::WRITESTRING:
        {
            auto* cmd = (const CmdDataWriteString*)ptr;
            Target2D target;
            if (Begin2D(&target)) {
                Raster2DString(target, cmd->Text(), cmd->Length, cmd->X, cmd->Y, cmd->Color);
            }
            break;
        }
        default:
            assert(false && "unknown command\n");
            break;
        }

        ptr += header->Size;
    }

    if (NumPendingDraws > 0) {
        FlushPendingDraws(true);
    }

    IsExecuting = false;
}

void SaveScreenshot(const char* filename)
{
    assert(PresentBuffer != NULL && "SaveScreenshot outside of PresentBegin and PresentEnd");
    if (PresentBuffer != NULL) {
        ImageWriteTga(filename, SwapChainWidth, SwapChainHeight, (uint8_t*)PresentBuffer);
    }
}