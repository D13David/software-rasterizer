#include "renderer/raster.h"
#include "common/thread_pool.h"
#include "common/profile.h"
#include "common/parallel_for.h"
#include "renderer/raster_internal.h"
#include "renderer/texture_loader.h"
#include "renderer/export_buffer.h"
#include "renderer/raster2d.h"

#define EXPORT_BUFFER_SIZE (128 * 1024 * 1024)

extern bool ShowPerformanceMetrics;

RasterContext       Ctx;
ThreadPoolHandle    ThreadPool;
vec2i               TileIndexToCoord[TILE_WIDTH * TILE_HEIGHT];
int                 CoordToTileIndex[TILE_WIDTH][TILE_HEIGHT];

int*                MacroTileSortScratch;
DrawCallState       DrawStates[MAX_DRAWS_PER_FLUSH];
PJD_THREAD_LOCAL const DrawCallState* CurrentDrawState;

static uint32_t*    ColorBuffer[2];
static float*       DepthBuffer;
static int          Frame;

static uint32_t     NumPendingDraws;
static bool         PendingParallel;
static bool         PendingWireframe;
static bool         FlushInProgress;

static BOOL SetLargePagePrivilege()
{
    BOOL ret = TRUE;
    HANDLE hToken = INVALID_HANDLE_VALUE;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken)) {
        goto fail;
    }

    TOKEN_PRIVILEGES tp;
    LUID luid;

    if (!LookupPrivilegeValue(NULL, L"SeLockMemoryPrivilege", &luid)) {
        goto fail;
    }

    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;

    if (!AdjustTokenPrivileges(hToken, FALSE, &tp, sizeof(TOKEN_PRIVILEGES), NULL, NULL)) {
        goto fail;
    }

    if (GetLastError() == ERROR_NOT_ALL_ASSIGNED) {
        goto fail;
    }

    goto cleanup;

fail:
    ret = FALSE;
cleanup:
    if (hToken != INVALID_HANDLE_VALUE) CloseHandle(hToken);

    return ret;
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

    Ctx.DepthWriteEnabled = true;

    Ctx.PixelShader = &ShadePixelDefault;

    SYSTEM_INFO systemInfo;
    GetSystemInfo(&systemInfo);
#if 0
    int numThreads = 1;
#else
    int numThreads = systemInfo.dwNumberOfProcessors;
#endif
    ThreadPool = ThreadPoolCreate(numThreads, 1024 * 32);

    assert(Ctx.Out.Width * SUBPIXEL_SCALE <= INT16_MAX && Ctx.Out.Height * SUBPIXEL_SCALE <= INT16_MAX);

    size_t maxRegions = EXPORT_BUFFER_SIZE / (sizeof(ExportTriangle) * 8);
    ExportBuffer = ExportBufferCreate(EXPORT_BUFFER_SIZE, maxRegions);

    Frame = 0;
    for (int i = 0; i < 2; ++i) {
        ColorBuffer[i] = (uint32_t*)_aligned_malloc(FRAME_BUFFER_PIXEL_COUNT * sizeof(uint32_t), 64);
        assert(ColorBuffer[i] != NULL);
    }

    DepthBuffer = (float*)_aligned_malloc(FRAME_BUFFER_PIXEL_COUNT * sizeof(float), 64);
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

    SetLargePagePrivilege();

    SIZE_T largePageMinimum = GetLargePageMinimum();
    int size = Align(MAX_TILES * MAX_TRIS_PER_TILE * sizeof(int), largePageMinimum);

    // FIXME: use a scratchpad allocator to allocate number of binned triangles per tile buffers intead of 
    //        using a maximum length for each
    int* tileBinningBuffer = (int*)VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT | MEM_LARGE_PAGES, PAGE_READWRITE);
    for (int i = 0; i < MAX_TILES; ++i) {
        TileBins[i].BinnedTriangles = &tileBinningBuffer[i * MAX_TRIS_PER_TILE];
        TileBins[i].NumTriangles = 0;
    }

    tileBinningBuffer = (int*)VirtualAlloc(NULL, MAX_MACRO_TILES * MAX_TRIS_PER_MACRO_TILE * sizeof(int), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    for (int i = 0; i < MAX_MACRO_TILES; ++i) {
        MacroTileBins[i].BinnedTriangles = &tileBinningBuffer[i * MAX_TRIS_PER_MACRO_TILE];
        MacroTileBins[i].NumTriangles = 0;
    }

    MacroTileSortScratch = (int*)VirtualAlloc(NULL, MAX_MACRO_TILES * MAX_TRIS_PER_MACRO_TILE * sizeof(int), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(MacroTileSortScratch != NULL);

    NumPendingDraws = 0;
    PendingParallel = false;
    PendingWireframe = false;
    FlushInProgress = false;
}

void RasterizerDestroy()
{
    VirtualFree(TileBins[0].BinnedTriangles, 0, MEM_RELEASE);
    VirtualFree(MacroTileBins[0].BinnedTriangles, 0, MEM_RELEASE);
    VirtualFree(MacroTileSortScratch, 0, MEM_RELEASE);
    ThreadPoolDestroy(ThreadPool, ShutdownMode::IMMEDIATE);

    for (int i = 0; i < 2; ++i)
    {
        _aligned_free(ColorBuffer[i]);
        ColorBuffer[i] = NULL;
    }
    _aligned_free(DepthBuffer);
    DepthBuffer = NULL;
}

void SetTextureFilter(TextureFilter filter)
{
    Ctx.Filter = filter;
}

void SetTextureView(TextureView texture)
{
    Ctx.Texture = texture;
}

void SetDrawMode(DrawMode drawMode)
{
    Ctx.DrawMode = drawMode;
}

void SetDepthWrite(bool enabled)
{
    Ctx.DepthWriteEnabled = enabled;
}

#if PJD_DEBUG_VIEW_ENABLED
void SetDebugMode(DebugMode mode)
{
    Ctx.DebugMode = mode;
}
#endif

void SetPixelShader(PS shader)
{
    Ctx.PixelShader = shader != NULL ? shader : ShadePixelDefault;
}

void GetViewport(uint32_t* width, uint32_t* height)
{
    assert(width && height);
    *width = Ctx.Out.Width;
    *height = Ctx.Out.Height;
}

void Clear(rgba8 color)
{
    FlushDraws();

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

static void FlushDrawsInternal(bool resetExportBuffer)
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
                RasterMode2D(false);
                RunDrawTrianglesWireframe(&range, COLOR(0.1, 0.1, 0.1));
                RasterMode2D(true);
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

void FlushDraws()
{
    FlushDrawsInternal(true);
}

static uint32_t RecordDrawState(bool parallel)
{
    if (NumPendingDraws == MAX_DRAWS_PER_FLUSH) {
        FlushDraws();
    }

    uint32_t drawIndex = NumPendingDraws++;

    DrawCallState* state = &DrawStates[drawIndex];
    state->PixelShader = Ctx.PixelShader;
    state->Texture     = Ctx.Texture;
    state->Filter      = Ctx.Filter;
    state->DrawMode    = Ctx.DrawMode;
    state->DepthWriteEnabled = Ctx.DepthWriteEnabled;

    PendingParallel |= parallel;
    PendingWireframe |= (Ctx.DrawMode == DrawMode::WIREFRAME);

    return drawIndex;
}

void DrawTriangleList(const void* data, const uint32_t* indices, const InputElementDescriptor* elements, int numInputElements, int numPrimitives, mat4 ProjectionMatrix, bool parallel)
{
    if (numPrimitives <= 0) {
        return;
    }

    VertexTransformSpillover spilloverBuffer;

    VertexTransformCommand command = {
        .Data = data,
        .Indices = indices,
        .Elements = elements,
        .NumInputElements = numInputElements,
        .DrawIndex = RecordDrawState(parallel),
        .Spillover = &spilloverBuffer
    };

    Matrix4Copy(ProjectionMatrix, command.ProjectionMatrix);

    for (int first = 0; first < numPrimitives; first += MAX_PRIMITIVES_PER_PASS)
    {
        command.Indices = indices + (size_t)first * 3;
        spilloverBuffer.Count = 0;

        RunVertexTransform(parallel, min(numPrimitives - first, MAX_PRIMITIVES_PER_PASS), &command);

        while (spilloverBuffer.Count > 0)
        {
            int numEntries = spilloverBuffer.Count;
            VertexTransformSpillover::Entry entries[VERTEX_TRANSFORM_MAX_LEFTOVERS];
            memcpy(entries, spilloverBuffer.Entries, numEntries * sizeof(entries[0]));
            spilloverBuffer.Count = 0;

            FlushDraws();
            command.DrawIndex = RecordDrawState(parallel);

            for (int i = 0; i < numEntries; ++i)
            {
                command.Indices = entries[i].Indices;
                RunVertexTransform(parallel, entries[i].NumPrimitives, &command);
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

void ResolveFrameBuffer()
{
    FlushDrawsInternal(false);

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

void SaveScreenshot(const char* filename)
{
    ImageWriteTga(filename, PJD_FB_WIDTH, PJD_FB_HEIGHT, (uint8_t*)Ctx.Out.CB);
}