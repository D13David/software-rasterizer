#include "raster.h"
#include "raster_internal.h"
#include "common/export_buffer.h"
#include "common/profile.h"
#include "common/thread_pool.h"
#include "common/parallel_for.h"

ScreenTile            TileBins[MAX_TILES];
ScreenTile            MacroTileBins[MAX_MACRO_TILES];

template<int TileWidth, int TileHeight>
static void BinTriangle(
    const TriSetup& setup,
    int triangleIndex,
    ScreenTile* tileBins,
    int tileGridWidth,
    int clipMinX, int clipMinY,
    int clipMaxX, int clipMaxY)
{
    int minX = max((int)setup.MinX, clipMinX);
    int minY = max((int)setup.MinY, clipMinY);
    int maxX = min((int)setup.MaxX, clipMaxX);
    int maxY = min((int)setup.MaxY, clipMaxY);

    if (minX > maxX || minY > maxY) return;

    int minTileX = (minX - clipMinX) / TileWidth;
    int minTileY = (minY - clipMinY) / TileHeight;
    int maxTileX = (maxX - clipMinX) / TileWidth;
    int maxTileY = (maxY - clipMinY) / TileHeight;

    /* TODO
    * Large triangles
    *    I Bin into global bucket (each tile rasterizer checks global bucket and overlap)
    *   II Edge stepping for binning
    * 
    * Medium triangles
    *   Bin into tile buckets
    *   Reject empty tiles (edge test, or edge stepping)
    * 
    * Tiny triangles
    *    Bin into tile buckets
    *     => Prefix Sum with Scratch Allocator (2 phase to fix scattered writes (??)) or Fixed Buffer
    */

    for (int ty = minTileY; ty <= maxTileY; ++ty)
    {
        for (int tx = minTileX; tx <= maxTileX; ++tx)
        {
            int tileIndex = (ty + clipMinY / TileHeight) * tileGridWidth + (tx + clipMinX / TileWidth);

            ScreenTile* tile = &tileBins[tileIndex];
            int index = std::atomic_fetch_add_explicit(
                &tile->NumTriangles,
                1,
                std::memory_order_relaxed);
            tile->BinnedTriangles[index] = triangleIndex;
        }
    }
}

static void RunTriangleBinning_(size_t id, int indexStart, int indexEnd, void* context)
{
    const Range* range = (const Range*)context;
    const ExportTriangle* triangles = (const ExportTriangle*)range->Ptr;

    for (int i = indexStart; i < indexEnd; ++i)
    {
        const ExportTriangle* triangle = &triangles[i];
        if (!IsExportedTriangle(triangle)) {
            continue;
        }

        BinTriangle<MACRO_TILE_WIDTH, MACRO_TILE_HEIGHT>(
            triangle->Setup,
            i,
            MacroTileBins,
            MACRO_TILE_COUNT_X,
            0, 0,
            PJD_FB_WIDTH - 1, PJD_FB_HEIGHT - 1
        );
    }
}

static void RunTriangleBinningPhase2_(size_t id, int indexStart, int indexEnd, void* context)
{
    // tasks runs on one macro tile each
    assert(indexEnd - indexStart == 1);

    const Range* range = (const Range*)context;
    const ExportTriangle* triangles = (const ExportTriangle*)range->Ptr;

    ScreenTile& macroTile = MacroTileBins[indexStart];

    int macroX = indexStart % MACRO_TILE_COUNT_X;
    int macroY = indexStart / MACRO_TILE_COUNT_X;

    int macroMinX = macroX * MACRO_TILE_WIDTH;
    int macroMinY = macroY * MACRO_TILE_HEIGHT;
    int macroMaxX = macroMinX + MACRO_TILE_WIDTH - 1;
    int macroMaxY = macroMinY + MACRO_TILE_HEIGHT - 1;

    for (int i = 0; i < macroTile.NumTriangles; ++i)
    {
        int triangleIndex = macroTile.BinnedTriangles[i];

        BinTriangle<TILE_WIDTH, TILE_HEIGHT>(
            triangles[triangleIndex].Setup,
            triangleIndex,
            TileBins,
            TILE_COUNT_X,
            macroMinX, macroMinY,
            macroMinX + MACRO_TILE_WIDTH - 1,
            macroMinY + MACRO_TILE_HEIGHT - 1
        );
    }
}

void RunTriangleBinning(bool parallelize, const Range* range)
{
    PROFILE_AUTO("Triangle Binning");

    for (int i = 0; i < MAX_MACRO_TILES; ++i) {
        MacroTileBins[i].NumTriangles = 0;
    }
    for (int i = 0; i < MAX_TILES; ++i) {
        TileBins[i].NumTriangles = 0;
    }

    int numTrianglesWritten = (int)(range->Size / sizeof(ExportTriangle));

    if (parallelize) ParallelFor(ThreadPool, 0, numTrianglesWritten, THREAD_GROUP_SIZE_BINNING, &RunTriangleBinning_, true, (void*)range);
    else RunTriangleBinning_(0, 0, numTrianglesWritten, (void*)range);

    if (parallelize) ParallelFor(ThreadPool, 0, MAX_MACRO_TILES, 1, &RunTriangleBinningPhase2_, true, (void*)range);
    else RunTriangleBinningPhase2_(0, 0, MAX_MACRO_TILES, (void*)range);
}