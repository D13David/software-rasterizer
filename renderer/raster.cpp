#include "renderer/raster.h"
#include "common/thread_pool.h"
#include "common/profile.h"
#include "common/parallel_for.h"
#include "renderer/raster_internal.h"
#include "renderer/resources_internal.h"
#include "renderer/texture_loader.h"
#include "renderer/export_buffer.h"
#include "renderer/raster2d.h"
#include "renderer/commandlist_internal.h"

#include <float.h>

#define EXPORT_BUFFER_SIZE (128 * 1024 * 1024)
#define EXPORT_BUFFER_MAX_REGIONS (EXPORT_BUFFER_SIZE / (sizeof(ExportTriangle) * 8))
#define THREAD_POOL_MAX_JOBS (1024 * 32)

#define IMMEDIATE_COMMANDLIST_SIZE (1024 * 1024)
#define IMMEDIATE_COMMANDLIST_HEADROOM 1024

extern bool ShowPerformanceMetrics;

RasterContext       Ctx;
ThreadPoolHandle    ThreadPool;
vec2i               TileIndexToCoord[TILE_WIDTH * TILE_HEIGHT];
int                 CoordToTileIndex[TILE_WIDTH][TILE_HEIGHT];

DrawCallState       DrawStates[MAX_DRAWS_PER_FLUSH];
PJD_THREAD_LOCAL const DrawCallState* CurrentDrawState;

static uint32_t*    ColorBuffer[2];
static float*       DepthBuffer;
static int          Frame;

static uint32_t     NumPendingDraws;
static bool         PendingParallel;
static bool         PendingWireframe;
static bool         FlushInProgress;

static DrawCallState ExecState;
static bool         IsExecuting;

// immediate api, kept during portin stage
static CommandList  ImmediateCommandList;
static DrawCallState ImmediateState;
static Lifetime     ImmediateTextureLifetime;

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

static size_t FrameBufferMemorySize()
{
    return 2 * ArenaPushSize(FRAME_BUFFER_PIXEL_COUNT * sizeof(uint32_t), 64)
        + ArenaPushSize(FRAME_BUFFER_PIXEL_COUNT * sizeof(float), 64);
}

// this holds every subsystem that whats to consume space with arena allocator in persistence memory
static size_t EnginePersistenceMemorySize(int numThreads)
{
    return BinningMemorySize()
        + ExportBufferMemorySize(EXPORT_BUFFER_SIZE, EXPORT_BUFFER_MAX_REGIONS)
        + FrameBufferMemorySize()
        + ThreadPoolMemorySize(numThreads, THREAD_POOL_MAX_JOBS)
        + TexturesBuiltinMemorySize()
        + ArenaPushSize(IMMEDIATE_COMMANDLIST_SIZE, DEFAULT_ALIGNMENT);
}

static void SetDefaultDrawState(DrawCallState* state, Lifetime* textureLifetime)
{
    assert(state != NULL && textureLifetime != NULL);
    state->PixelShader = ShadePixelDefault;
    state->ShaderCanDiscard = false;
    TextureResolve(TextureGetCheckerboard(), &state->Texture, textureLifetime);
    state->Filter = TextureFilter::NEAREST;
    state->DrawMode = DrawMode::SOLID;
    state->DepthWriteEnabled = true;
}

void RasterizerInitialize(const RasterizerDesc& init)
{
    assert(init.FrameBufferPtr != NULL);

    Ctx.Out = {
        .Width = (int)init.BufferDesc.Width,
        .Height = (int)init.BufferDesc.Height,
        .CB = init.FrameBufferPtr,
        .DB = NULL
    };

#if PJD_DEBUG_VIEW_ENABLED
    Ctx.DebugMode = DebugMode::NONE;
#endif

    for (float& zmax : TileZMax) {
        zmax = FLT_MAX;
    }

    assert(Ctx.Out.Width * SUBPIXEL_SCALE <= INT16_MAX && Ctx.Out.Height * SUBPIXEL_SCALE <= INT16_MAX);

    const int numThreads = NumWorkerThreads();

    CHECKED(ResourcesInitialize(init.Memory, EnginePersistenceMemorySize(numThreads)));
    Arena* persistentMemory = ResourcesGetMemory(Lifetime::PERSISTENT);

    ThreadPool = ThreadPoolCreate(persistentMemory, numThreads, THREAD_POOL_MAX_JOBS);
    assert(ThreadPool != NULL);

    size_t maxRegions = EXPORT_BUFFER_SIZE / (sizeof(ExportTriangle) * 8);
    ExportBuffer = ExportBufferCreate(persistentMemory, EXPORT_BUFFER_SIZE, maxRegions);
    assert(ExportBuffer != NULL);

    Frame = 0;
    for (int i = 0; i < 2; ++i) {
        ColorBuffer[i] = ArenaPushArray<uint32_t>(persistentMemory, FRAME_BUFFER_PIXEL_COUNT, 64);
        assert(ColorBuffer[i] != NULL);
    }

    DepthBuffer = ArenaPushArray<float>(persistentMemory, FRAME_BUFFER_PIXEL_COUNT, 64);
    assert(DepthBuffer != NULL);
    Ctx.Out.DB = DepthBuffer;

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
    
    void* immediateMemory = ArenaPush(persistentMemory, IMMEDIATE_COMMANDLIST_SIZE, DEFAULT_ALIGNMENT);
    assert(immediateMemory);
    CommandListInitialize(&ImmediateCommandList, immediateMemory, IMMEDIATE_COMMANDLIST_SIZE);
    SetDefaultDrawState(&ImmediateState, &ImmediateTextureLifetime);

    NumPendingDraws = 0;
    PendingParallel = false;
    PendingWireframe = false;
    FlushInProgress = false;
    IsExecuting = false;
}

void RasterizerDestroy()
{
    FlushDraws();

    ThreadPoolDestroy(ThreadPool, ShutdownMode::IMMEDIATE);
    ThreadPool = NULL;

    ExportBufferDestroy(ExportBuffer);
    ExportBuffer = NULL;

    ColorBuffer[0] = ColorBuffer[1] = NULL;
    DepthBuffer = NULL;

    ResourcesDestroy();
}

//-----------------------------------------------------------------------------
// Immediate API
//-----------------------------------------------------------------------------
static void RecordDefaultState(CommandList* list)
{
    SetDefaultDrawState(&ImmediateState, &ImmediateTextureLifetime);
    CmdSetPixelShader(list, ImmediateState.PixelShader, ImmediateState.ShaderCanDiscard);
    CmdSetTextureView(list, ImmediateState.Texture, ImmediateTextureLifetime);
    CmdSetTextureFilter(list, ImmediateState.Filter);
    CmdSetDrawMode(list, ImmediateState.DrawMode);
    CmdSetDepthWrite(list, ImmediateState.DepthWriteEnabled);
}
static CommandList* Immediate()
{
    if (CommandListRemaining(&ImmediateCommandList) < IMMEDIATE_COMMANDLIST_HEADROOM) {
        SubmitImmediateCommands();
    }

    if (ImmediateCommandList.NumCommands == 0) {
        RecordDefaultState(&ImmediateCommandList);
    }

    return &ImmediateCommandList;
}
void SubmitImmediateCommands()
{
    if (IsExecuting || ImmediateCommandList.NumCommands == 0) {
        return;
    }

    assert(CommandListIsValid(&ImmediateCommandList));
    ExecuteCommandList(&ImmediateCommandList);
    CommandListReset(&ImmediateCommandList);
}

void SetTextureFilter(TextureFilter filter)
{
    ImmediateState.Filter = filter;
    CmdSetTextureFilter(&ImmediateCommandList, filter);
}

void SetTexture(TextureHandle texture)
{
    if (!TextureResolve(texture, &ImmediateState.Texture, &ImmediateTextureLifetime)) {
        TextureResolve(TextureGetCheckerboard(), &ImmediateState.Texture, &ImmediateTextureLifetime);
    }
    CmdSetTextureView(&ImmediateCommandList, ImmediateState.Texture, ImmediateTextureLifetime);
}

void SetDrawMode(DrawMode drawMode)
{
    ImmediateState.DrawMode = drawMode;
    CmdSetDrawMode(&ImmediateCommandList, drawMode);
}

void SetDepthWrite(bool enabled)
{
    ImmediateState.DepthWriteEnabled = enabled;
    CmdSetDepthWrite(&ImmediateCommandList, enabled);
}

#if PJD_DEBUG_VIEW_ENABLED
void SetDebugMode(DebugMode mode)
{
    Ctx.DebugMode = mode;
}
#endif

void SetPixelShader(PS shader, bool canDiscard)
{
    if (shader)
    {
        ImmediateState.PixelShader = shader;
        ImmediateState.ShaderCanDiscard = canDiscard;
    }
    else 
    {
        ImmediateState.PixelShader = ShadePixelDefault;
        ImmediateState.ShaderCanDiscard = false;
    }
    CmdSetPixelShader(&ImmediateCommandList, ImmediateState.PixelShader, ImmediateState.ShaderCanDiscard);
}

void Clear(rgba8 color)
{
    CmdClear(Immediate(), color);
}

void DrawTriangleList(BufferHandle vertices, BufferHandle indices, InputLayoutHandle layout, int numPrimivives, mat4 transform, bool parallel)
{
    CmdDrawTriangleList(&ImmediateCommandList, vertices, indices, layout, numPrimivives, transform, parallel);
}

void FlushDraws()
{
    SubmitImmediateCommands();
    FlushPendingDraws(true);
}

void ResolveFrameBuffer()
{
    CmdResolve(Immediate());
    SubmitImmediateCommands();
}

void GetViewport(uint32_t* width, uint32_t* height)
{
    assert(width && height);
    *width = Ctx.Out.Width;
    *height = Ctx.Out.Height;
}

//-----------------------------------------------------------------------------
// Backend
//-----------------------------------------------------------------------------
static void ExecuteClear(rgba8 color)
{
    FlushPendingDraws(true);

    PROFILE_AUTO("Frame Buffer Clear");

    int bufferSize = FRAME_BUFFER_PIXEL_COUNT;

    rgba8* colorBuffer = (rgba8*)ColorBuffer[Frame];

    for (int i = 0; i < bufferSize; ++i) {
        colorBuffer[i] = color;
    } 

    float* depthBuffer = (float*)Ctx.Out.DB;
    for (int i = 0; i < bufferSize; ++i) {
        depthBuffer[i] = 1.0f;
    }

    for (float& zmax : TileZMax) {
        zmax = 1.0f;
    }
}

void WriteFramebufferDirect(int offset, rgba8 color)
{
    assert(offset < FRAME_BUFFER_PIXEL_COUNT);
    ((rgba8*)ColorBuffer[Frame])[offset] = color;
}

void DrawPixel(int x, int y, rgba8 color)
{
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
    assert(x < PJD_FB_WIDTH && y < PJD_FB_HEIGHT);
    ((rgba8*)Ctx.Out.CB)[y*PJD_FB_WIDTH+x] = color;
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

static void RunDrawTrianglesWireframe(const Range* range, rgba8 color)
{
    int numTriangles = (range->Size / sizeof(ExportTriangle));
    const ExportTriangle* triangles = (const ExportTriangle*)range->Ptr;
    for (int i = 0; i < numTriangles; ++i)
    {
        const ExportTriangle* triangle = &triangles[i];
        if (!IsExportedTriangle(triangle) || DrawStates[triangle->DrawIndex].DrawMode != DrawMode::WIREFRAME) {
            continue;
        }

        const int16_t* X = triangle->Setup.X;
        const int16_t* Y = triangle->Setup.Y;

        DrawLine(X[0] >> SUBPIXEL_BITS, Y[0] >> SUBPIXEL_BITS, X[1] >> SUBPIXEL_BITS, Y[1] >> SUBPIXEL_BITS, color, 2);
        DrawLine(X[1] >> SUBPIXEL_BITS, Y[1] >> SUBPIXEL_BITS, X[2] >> SUBPIXEL_BITS, Y[2] >> SUBPIXEL_BITS, color, 2);
        DrawLine(X[2] >> SUBPIXEL_BITS, Y[2] >> SUBPIXEL_BITS, X[0] >> SUBPIXEL_BITS, Y[0] >> SUBPIXEL_BITS, color, 2);
    }
}

static void BinAndRasterize(bool parallel, const Range& range)
{
    if (RunTriangleBinning(parallel, &range))
    {
        RunRasterizeTriangles(parallel, &range);
        return;
    }

    size_t numTriangles = range.Size / sizeof(ExportTriangle);
    assert(numTriangles > 1);

    size_t half = numTriangles / 2;
    Range first = {
        range.Ptr, half * sizeof(ExportTriangle)
    };
    BinAndRasterize(parallel, first);

    Range second = {
        first.Ptr + first.Size,
        (numTriangles - half) * sizeof(ExportTriangle)
    };
    BinAndRasterize(parallel, second);
}

static void FlushPendingDraws(bool resetExportBuffer)
{
    if (FlushInProgress) {
        return;
    }

    if (NumPendingDraws > 0)
    {
        FlushInProgress = true;

        for (Range range = ExportBufferReadPublished(ExportBuffer); range.Ptr != NULL; range = ExportBufferReadPublished(ExportBuffer))
        {
            BinAndRasterize(PendingParallel, range);

            if (PendingWireframe)
            {
                RasterSet2dTarget(false);
                RunDrawTrianglesWireframe(&range, COLOR(0.1, 0.1, 0.1));
                RasterSet2dTarget(true);
            }
        }

        NumPendingDraws = 0;
        PendingParallel = false;
        PendingWireframe = false;
        FlushInProgress = false;
    }

    if (resetExportBuffer) {
        ExportBufferReset(ExportBuffer, true);
    }
}

static uint32_t RecordDrawState(bool parallel)
{
    if (NumPendingDraws == MAX_DRAWS_PER_FLUSH) {
        FlushPendingDraws(true);
    }

    uint32_t drawIndex = NumPendingDraws++;

    DrawStates[drawIndex] = ExecState;
    PendingParallel |= parallel;
    PendingWireframe |= (ExecState.DrawMode == DrawMode::WIREFRAME);

    return drawIndex;
}

void BeginFrame()
{
    ResourcesRelease(Lifetime::FRAME);
}

static void ExecuteDrawTriangleList(const CmdDataDrawTriangleList* cmd)
{
    const InputLayout* layout = InputLayoutResolve(cmd->Layout);
    if (layout == NULL) {
        return;
    }

    VertexTransformSpillover spilloverBuffer;

    VertexTransformCommand command = {
        .Data = cmd->Vertices,
        .Indices = cmd->Indices,
        .Layout = layout,
        .DrawIndex = RecordDrawState(cmd->Parallel),
        .Spillover = &spilloverBuffer
    };

    Matrix4Copy(cmd->Transform, command.ProjectionMatrix);

    for (int first = 0; first < cmd->NumPrimitives; first += MAX_PRIMITIVES_PER_PASS)
    {
        command.Indices = cmd->Indices + (size_t)first * 3;
        spilloverBuffer.Count = 0;

        RunVertexTransform(cmd->Parallel, min(cmd->NumPrimitives - first, MAX_PRIMITIVES_PER_PASS), &command);

        while (spilloverBuffer.Count > 0)
        {
            int numEntries = spilloverBuffer.Count;
            VertexTransformSpillover::Entry entries[VERTEX_TRANSFORM_MAX_LEFTOVERS];
            memcpy(entries, spilloverBuffer.Entries, numEntries * sizeof(entries[0]));
            spilloverBuffer.Count = 0;

            FlushPendingDraws(true);
            command.DrawIndex = RecordDrawState(cmd->Parallel);

            for (int i = 0; i < numEntries; ++i)
            {
                command.Indices = entries[i].Indices;
                RunVertexTransform(cmd->Parallel, entries[i].NumPrimitives, &command);
            }
        }
    }
}

static void ResolveTiledFrameBuffer(size_t id, int startTile, int endTile, void* context)
{
    const int PixelsPerTile = TILE_WIDTH * TILE_HEIGHT;

    rgba8* outCB = (rgba8*)Ctx.Out.CB;
    const uint32_t* TileBuffer = ColorBuffer[Frame] + startTile * PixelsPerTile;
    
    for (int tileIndex = startTile; tileIndex < endTile; ++tileIndex)
    {
        int tileOriginX = (tileIndex % TILE_COUNT_X) * TILE_WIDTH;
        int tileOriginY = (tileIndex / TILE_COUNT_X) * TILE_HEIGHT;

        uint32_t scratch[TILE_WIDTH * TILE_HEIGHT];

        for (int pos = 0; pos < PixelsPerTile; ++pos)
        {
            int x, y;
            MortonDecode6Bit(pos, &x, &y);
            scratch[y * TILE_WIDTH + x] = TileBuffer[pos];
        }

        int tileHeight = min(tileOriginY + TILE_HEIGHT, PJD_FB_HEIGHT) - tileOriginY;
        int tileWidth = min(tileOriginX + TILE_WIDTH, PJD_FB_WIDTH) - tileOriginX;
        for (int y = 0; y < tileHeight; ++y)
        {
            memcpy(
                &outCB[(tileOriginY + y) * PJD_FB_WIDTH + tileOriginX],
                &scratch[y * TILE_WIDTH],
                tileWidth * sizeof(uint32_t));
        }

        TileBuffer += PixelsPerTile;
    }
}

static void ExecuteResolveFrameBuffer()
{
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
            float z = (zn * zf) / (zf - ((float*)Ctx.Out.DB)[i] * (zf - zn));
            ColorBuffer[Frame][i] = COLOR(Saturate(z / zf), 0, 0);
        }
    }
#endif

    rgba8* outCB = (rgba8*)Ctx.Out.CB;
#if ENABLE_TILED_FRAMEBUFFER_LAYOUT
    ParallelFor(ThreadPool, 0, TILE_COUNT_X*TILE_COUNT_Y, 8, ResolveTiledFrameBuffer, true, NULL);
#elif ENABLE_CHECKERBOARD_RENDERING
    Frame = 1 - Frame;
    int width = Ctx.Out.Width;
    int height = Ctx.Out.Height;

    for (int y = 0; y < height; y += 2)
    {
        int yIndex0 = y * width;
        int yIndex1 = (y + 1) * width;

        for (int x = 0; x < width; x += 2)
        {
            outCB[yIndex0 + x] = ColorBuffer[0][yIndex0 + x];
            outCB[yIndex0 + x + 1] = ColorBuffer[1][yIndex0 + x + 1];
            outCB[yIndex1 + x] = ColorBuffer[1][yIndex1 + x];
            outCB[yIndex1 + x + 1] = ColorBuffer[0][yIndex1 + x + 1];
        }
    }
#else
    memcpy(outCB, ColorBuffer[Frame], PJD_FB_WIDTH * PJD_FB_HEIGHT * sizeof(uint32_t));
#endif

    if (ShowPerformanceMetrics) {
        ExportBufferBucketsDebugDraw(ExportBuffer, 0, 300, PJD_FB_WIDTH / 4, 50);
    }

    ExportBufferReset(ExportBuffer, true);
}

void ExecuteCommandList(const CommandList* list)
{
    assert(!IsExecuting && "command list can't be submitted while on runs");
    if (IsExecuting) {
        return;
    }
    IsExecuting = true;

    Lifetime textureLifetime;
    SetDefaultDrawState(&ExecState, &textureLifetime);

    const uint8_t* ptr = list->Base;
    const uint8_t* end = list->Base + list->Offset;

    while (ptr < end)
    {
        const CmdDataHeader* header = (const CmdDataHeader*)ptr;
        assert(header->Size > 0 && ptr + header->Size <= end);

        switch (header->Type)
        {
        case CmdType::CLEAR:
            ExecuteClear(((const CmdDataClear*)ptr)->Color);
            break;
        case CmdType::SETPIXELSHADER:
        {
            const CmdDataSetPixelShader* data = (const CmdDataSetPixelShader*)ptr;
            ExecState.PixelShader = data->Shader;
            ExecState.ShaderCanDiscard = data->CanDiscard;
            break;
        }
        case CmdType::SETTEXTURE:
            ExecState.Texture = ((const CmdDataSetSetTexture*)ptr)->View;
            break;
        case CmdType::SETTEXTUREFILTER:
            ExecState.Filter = ((const CmdDataSetTextureFilter*)ptr)->Filter;
            break;
        case CmdType::SETDRAWMODE:
            ExecState.DrawMode = ((const CmdDataSetSetDrawMode*)ptr)->Mode;
            break;
        case CmdType::SETDEPTHWRITE:
            ExecState.DepthWriteEnabled = ((const CmdDataSetDepthWrite*)ptr)->Enabled;
            break;
        case CmdType::DRAWTRIANGLELIST:
            ExecuteDrawTriangleList((const CmdDataDrawTriangleList*)ptr);
            break;
        case CmdType::RESOLVE:
            ExecuteResolveFrameBuffer();
            break;
        default:
            assert(false && "unknown command\n");
            break;
        }

        ptr += header->Size;
    }

    IsExecuting = false;
}

void SaveScreenshot(const char* filename)
{
    ImageWriteTga(filename, PJD_FB_WIDTH, PJD_FB_HEIGHT, (uint8_t*)Ctx.Out.CB);
}