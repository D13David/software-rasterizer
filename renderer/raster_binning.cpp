#include "renderer/raster.h"
#include "renderer/raster_internal.h"
#include "renderer/export_buffer.h"
#include "common/profile.h"
#include "common/thread_pool.h"
#include "common/parallel_for.h"

ScreenTile            TileBins[MAX_TILES];
ScreenTile            MacroTileBins[MAX_MACRO_TILES];

static std::atomic<bool> BinOverflow;

template<int TileWidth, int TileHeight, int MaxTrianglesPerTile>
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

            if (index >= MaxTrianglesPerTile)
            {
                BinOverflow.store(true, std::memory_order_relaxed);
                continue;
            }

            tile->BinnedTriangles[index] = triangleIndex;
        }
    }
}

static void SortTriangleIndices(int* keys, int count, int* scratch, int numTriangles)
{
    bool sorted = true;
    for (int i = 1; i < count; ++i)
    {
        if (keys[i - 1] > keys[i]) {
            sorted = false;
            break;
        }
    }

    if (sorted) {
        return;
    }

    const int RADIX_BITS = 10;
    const int RADIX_SIZE = 1 << RADIX_BITS;

    int bits = 1;
    while ((1 << bits) < numTriangles) {
        ++bits;
    }

    const int passes = (bits + RADIX_BITS - 1) / RADIX_BITS;

    int* src = keys;
    int* dst = scratch;

    for (int pass = 0; pass < passes; ++pass)
    {
        const int shift = pass * RADIX_BITS;

        int offsets[RADIX_SIZE] = {};
        for (int i = 0; i < count; ++i) {
            ++offsets[(src[i] >> shift) & (RADIX_SIZE - 1)];
        }

        int sum = 0;
        for (int d = 0; d < RADIX_SIZE; ++d)
        {
            int c = offsets[d];
            offsets[d] = sum;
            sum += c;
        }

        for (int i = 0; i < count; ++i) {
            dst[offsets[(src[i] >> shift) & (RADIX_SIZE - 1)]++] = src[i];
        }

        int* tmp = src;
        src = dst;
        dst = tmp;
    }

    if (src != keys) {
        memcpy(keys, src, count * sizeof(int));
    }
}

typedef struct BinningContext
{
    const Range* Range;
    int          NumTriangles;
} BinningContext;

static void RunTriangleBinning_(size_t id, int indexStart, int indexEnd, void* context)
{
    const BinningContext* binning = (const BinningContext*)context;
    const ExportTriangle* triangles = (const ExportTriangle*)binning->Range->Ptr;

    for (int i = indexStart; i < indexEnd; ++i)
    {
        const ExportTriangle* triangle = &triangles[i];
        if (!IsExportedTriangle(triangle)) {
            continue;
        }

        BinTriangle<MACRO_TILE_WIDTH, MACRO_TILE_HEIGHT, MAX_TRIS_PER_MACRO_TILE>(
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

    const BinningContext* binning = (const BinningContext*)context;
    const ExportTriangle* triangles = (const ExportTriangle*)binning->Range->Ptr;

    for (int macroIndex = indexStart; macroIndex < indexEnd; ++macroIndex)
    {
        ScreenTile& macroTile = MacroTileBins[macroIndex];
        const int count = macroTile.NumTriangles.load(std::memory_order_relaxed);
        if (count == 0) {
            continue;
        }

        SortTriangleIndices(macroTile.BinnedTriangles, count, &MacroTileSortScratch[macroIndex * MAX_TRIS_PER_MACRO_TILE], binning->NumTriangles);

        int macroX = macroIndex % MACRO_TILE_COUNT_X;
        int macroY = macroIndex / MACRO_TILE_COUNT_X;

        int macroMinX = macroX * MACRO_TILE_WIDTH;
        int macroMinY = macroY * MACRO_TILE_HEIGHT;

        for (int i = 0; i < count; ++i)
        {
            int triangleIndex = macroTile.BinnedTriangles[i];

            BinTriangle<TILE_WIDTH, TILE_HEIGHT, MAX_TRIS_PER_TILE>(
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
}

bool RunTriangleBinning(bool parallelize, const Range* range)
{
    PROFILE_AUTO("Triangle Binning");

    const int numMacroTiles = MACRO_TILE_COUNT_X * MACRO_TILE_COUNT_Y;
    const int numTiles = TILE_COUNT_X * TILE_COUNT_Y;

    for (int i = 0; i < numMacroTiles; ++i) {
        MacroTileBins[i].NumTriangles.store(0, std::memory_order_relaxed);
    }
    for (int i = 0; i < numTiles; ++i) {
        TileBins[i].NumTriangles.store(0, std::memory_order_relaxed);
    }

    BinOverflow.store(false, std::memory_order_relaxed);

    BinningContext context = {
        range,
        (int)(range->Size / sizeof(ExportTriangle))
    };

    if (parallelize) ParallelFor(ThreadPool, 0, context.NumTriangles, THREAD_GROUP_SIZE_BINNING, &RunTriangleBinning_, true, &context);
    else RunTriangleBinning_(0, 0, context.NumTriangles, &context);

    if (parallelize) ParallelFor(ThreadPool, 0, numMacroTiles, 1, &RunTriangleBinningPhase2_, true, &context);
    else RunTriangleBinningPhase2_(0, 0, numMacroTiles, &context);

    return !BinOverflow.load(std::memory_order_relaxed);
}