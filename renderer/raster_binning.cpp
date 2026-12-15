#include "renderer/raster.h"
#include "renderer/raster_internal.h"
#include "renderer/export_buffer.h"
#include "common/profile.h"
#include "common/thread_pool.h"
#include "common/parallel_for.h"

ScreenTile            TileBins[MAX_TILES];
ScreenTile            MacroTileBins[MAX_MACRO_TILES];

#define BINNING_MAX_SLICES      128
#define BINNING_MIN_SLICE_SIZE  512

static int*              MacroBinArena;
static int*              TileBinArena;
static std::atomic<int>  TileArenaOffset;
static std::atomic<bool> BinOverflow;
static int               SliceOffsets[BINNING_MAX_SLICES][MAX_MACRO_TILES];

struct BinningContext
{
    const ExportTriangle* Triangles;
    int                   NumTriangles;
    int                   NumSlices;
    int                   SliceSize;
};

void TriangleBinningInitialize()
{
    MacroBinArena = (int*)VirtualAlloc(NULL, MACRO_BIN_ARENA_ENTRIES * sizeof(int), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(MacroBinArena != NULL);

    TileBinArena = (int*)VirtualAlloc(NULL, TILE_BIN_ARENA_ENTRIES * sizeof(int), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(TileBinArena != NULL);

    for (int i = 0; i < MAX_TILES; ++i) {
        TileBins[i] = { NULL, 0 };
    }

    for (int i = 0; i < MAX_MACRO_TILES; ++i) {
        MacroTileBins[i] = { NULL, 0 };
    }
}

void TriangleBinningDestroy()
{
    VirtualFree(MacroBinArena, 0, MEM_RELEASE);
    VirtualFree(TileBinArena, 0, MEM_RELEASE);
    MacroBinArena = NULL;
    TileBinArena = NULL;
}

static PJD_INLINE bool TileRange(const TriSetup& setup, int tileWidth, int tileHeight, int clipMinX, int clipMinY, int clipEndX, int clipEndY,
    int* minTileX, int* minTileY, int* maxTileX, int* maxTileY)
{
    int minX = max((int)setup.MinX, clipMinX);
    int minY = max((int)setup.MinY, clipMinY);
    int endX = min((int)setup.MaxX, clipEndX);
    int endY = min((int)setup.MaxY, clipEndY);

    if (minX >= endX || minY >= endY) {
        return false;
    }

    *minTileX = minX / tileWidth;
    *minTileY = minY / tileHeight;
    *maxTileX = (endX - 1) / tileWidth;
    *maxTileY = (endY - 1) / tileHeight;

    return true;
}

template<bool WritePass>
static void BinSliceIntoMacroTiles(const BinningContext* binning, int slice)
{
    int* offsets = SliceOffsets[slice];

    if constexpr (!WritePass) {
        memset(offsets, 0, sizeof(SliceOffsets[0]));
    }

    const int start = slice * binning->SliceSize;
    const int end = min(start + binning->SliceSize, binning->NumTriangles);

    for (int i = start; i < end; ++i)
    {
        const ExportTriangle* triangle = &binning->Triangles[i];
        if (!IsExportedTriangle(triangle)) {
            continue;
        }

        int minTileX, minTileY, maxTileX, maxTileY;
        if (!TileRange(triangle->Setup, MACRO_TILE_WIDTH, MACRO_TILE_HEIGHT, 0, 0, PJD_FB_WIDTH, PJD_FB_HEIGHT, &minTileX, &minTileY, &maxTileX, &maxTileY)) {
            continue;
        }

        for (int ty = minTileY; ty <= maxTileY; ++ty)
        {
            for (int tx = minTileX; tx <= maxTileX; ++tx)
            {
                const int macroTileIndex = ty * MACRO_TILE_COUNT_X + tx;
                if constexpr (WritePass) {
                    MacroBinArena[offsets[macroTileIndex]++] = i;
                } else {
                    ++offsets[macroTileIndex];
                }
            }
        }
    }
}

static void CountMacroTiles(size_t id, int sliceStart, int sliceEnd, void* context)
{
    for (int slice = sliceStart; slice < sliceEnd; ++slice) {
        BinSliceIntoMacroTiles<false>((const BinningContext*)context, slice);
    }
}

static void WriteMacroTiles(size_t id, int sliceStart, int sliceEnd, void* context)
{
    for (int slice = sliceStart; slice < sliceEnd; ++slice) {
        BinSliceIntoMacroTiles<true>((const BinningContext*)context, slice);
    }
}

static bool AllocateMacroTileLists(const BinningContext* binning, int numMacroTiles)
{
    int offset = 0;
    for (int macroTileIndex = 0; macroTileIndex < numMacroTiles; ++macroTileIndex)
    {
        const int start = offset;
        for (int slice = 0; slice < binning->NumSlices; ++slice)
        {
            const int count = SliceOffsets[slice][macroTileIndex];
            SliceOffsets[slice][macroTileIndex] = offset;
            offset += count;

            if (offset > MACRO_BIN_ARENA_ENTRIES) {
                return false;
            }
        }

        MacroTileBins[macroTileIndex].BinnedTriangles = &MacroBinArena[start];
        MacroTileBins[macroTileIndex].NumTriangles = offset - start;
    }

    return true;
}

static void BinMacroTileIntoTiles(size_t id, int macroTileStart, int macroTileEnd, void* context)
{
    const BinningContext* binning = (const BinningContext*)context;

    for (int macroTileIndex = macroTileStart; macroTileIndex < macroTileEnd; ++macroTileIndex)
    {
        const ScreenTile& macroTile = MacroTileBins[macroTileIndex];
        if (macroTile.NumTriangles == 0) {
            continue;
        }

        const int firstTileX = (macroTileIndex % MACRO_TILE_COUNT_X) * MACRO_TILE_SIZE_IN_TILES;
        const int firstTileY = (macroTileIndex / MACRO_TILE_COUNT_X) * MACRO_TILE_SIZE_IN_TILES;

        const int clipMinX = firstTileX * TILE_WIDTH;
        const int clipMinY = firstTileY * TILE_HEIGHT;
        const int clipEndX = min(clipMinX + MACRO_TILE_WIDTH, PJD_FB_WIDTH);
        const int clipEndY = min(clipMinY + MACRO_TILE_HEIGHT, PJD_FB_HEIGHT);

        // pass 1: cout per micro tile
        int offsets[MACRO_TILE_SIZE_IN_TILES * MACRO_TILE_SIZE_IN_TILES] = {};

        for (int i = 0; i < macroTile.NumTriangles; ++i)
        {
            const TriSetup& setup = binning->Triangles[macroTile.BinnedTriangles[i]].Setup;

            int minTileX, minTileY, maxTileX, maxTileY;
            if (!TileRange(setup, TILE_WIDTH, TILE_HEIGHT, clipMinX, clipMinY, clipEndX, clipEndY, &minTileX, &minTileY, &maxTileX, &maxTileY)) {
                continue;
            }

            for (int ty = minTileY; ty <= maxTileY; ++ty)
            {
                for (int tx = minTileX; tx <= maxTileX; ++tx)
                {
                    ++offsets[(ty - firstTileY) * MACRO_TILE_SIZE_IN_TILES + (tx - firstTileX)];
                }
            }
        }

        // allocate on block for all micro tiles of this macro tile
        int total = 0;
        for (int count : offsets) {
            total += count;
        }

        const int base = TileArenaOffset.fetch_add(total, std::memory_order_relaxed);
        if (base + total > TILE_BIN_ARENA_ENTRIES)
        {
            BinOverflow.store(true, std::memory_order_relaxed);
            continue;
        }

        int offset = base;
        for (int local = 0; local < MACRO_TILE_SIZE_IN_TILES * MACRO_TILE_SIZE_IN_TILES; ++local)
        {
            const int count = offsets[local];
            if (count != 0)
            {
                const int tileX = firstTileX + local % MACRO_TILE_SIZE_IN_TILES;
                const int tileY = firstTileY + local / MACRO_TILE_SIZE_IN_TILES;

                ScreenTile& tile = TileBins[tileY * TILE_COUNT_X + tileX];
                tile.BinnedTriangles = &TileBinArena[offset];
                tile.NumTriangles = count;
            }

            offsets[local] = offset;
            offset += count;
        }

        // pass 2: write, macro tile lists are in submission order so the tile lists are too
        for (int i = 0; i < macroTile.NumTriangles; ++i)
        {
            const int triangleIndex = macroTile.BinnedTriangles[i];
            const TriSetup& setup = binning->Triangles[triangleIndex].Setup;

            int minTileX, minTileY, maxTileX, maxTileY;
            if (!TileRange(setup, TILE_WIDTH, TILE_HEIGHT, clipMinX, clipMinY, clipEndX, clipEndY, &minTileX, &minTileY, &maxTileX, &maxTileY)) {
                continue;
            }

            for (int ty = minTileY; ty <= maxTileY; ++ty)
            {
                for (int tx = minTileX; tx <= maxTileX; ++tx)
                {
                    TileBinArena[offsets[(ty - firstTileY) * MACRO_TILE_SIZE_IN_TILES + (tx - firstTileX)]++] = triangleIndex;
                }
            }
        }
    }
}

bool RunTriangleBinning(bool parallelize, const Range* range)
{
    PROFILE_AUTO("Triangle Binning");
    
    const int numMacroTiles = MACRO_TILE_COUNT_X * MACRO_TILE_COUNT_Y;
    const int numTiles = TILE_COUNT_X * TILE_COUNT_Y;

    for (int i = 0; i < numTiles; ++i) {
        TileBins[i].NumTriangles = 0;
    }

    TileArenaOffset.store(0, std::memory_order_relaxed);
    BinOverflow.store(false, std::memory_order_relaxed);

    BinningContext context;
    context.Triangles = (const ExportTriangle*)range->Ptr;
    context.NumTriangles = (int)(range->Size / sizeof(ExportTriangle));
    context.NumSlices = max(1, min(ROUND_UP_DIV_INT(context.NumTriangles, BINNING_MIN_SLICE_SIZE), BINNING_MAX_SLICES));
    context.SliceSize = ROUND_UP_DIV_INT(context.NumTriangles, context.NumSlices);

    if (parallelize) ParallelFor(ThreadPool, 0, context.NumSlices, 1, &CountMacroTiles, true, &context);
    else CountMacroTiles(0, 0, context.NumSlices, &context);

    if (!AllocateMacroTileLists(&context, numMacroTiles)) {
        return false;
    }

    if (parallelize) ParallelFor(ThreadPool, 0, context.NumSlices, 1, &WriteMacroTiles, true, &context);
    else WriteMacroTiles(0, 0, context.NumSlices, &context);

    if (parallelize) ParallelFor(ThreadPool, 0, numMacroTiles, 1, &BinMacroTileIntoTiles, true, &context);
    else BinMacroTileIntoTiles(0, 0, numMacroTiles, &context);
    
    return !BinOverflow.load(std::memory_order_relaxed);
}