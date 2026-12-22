#include "renderer/raster_internal.h"
#include "common/profile.h"
#include "common/parallel_for.h"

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

void ExecuteResolveFrameBuffer()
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

void ExecuteResolveToTexture(const TextureView& view)
{
    if (!HasRenderTarget()) {
        return;
    }

    FlushPendingDraws(true);

    PROFILE_AUTO("Resolve");
    ResolveTo((uint32_t*)view.Data, view.Width, view.Height);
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
    int offset = ((ty * TILE_COUNT_X + tx) * (TILE_WIDTH * TILE_HEIGHT)) + CoordToTileIndex[y - ty * TILE_WIDTH][x - tx * TILE_HEIGHT];
#else
    int offset = y * PJD_FB_WIDTH + x;
#endif
    WriteFramebufferDirect(offset, color);
}