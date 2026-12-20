#include "renderer/raster.h"
#include "renderer/raster_internal.h"
#include "renderer/export_buffer.h"
#include "renderer/render_stats.h"
#include "common/profile.h"
#include "common/thread_pool.h"
#include "common/parallel_for.h"
#include "common/arena_alloc.h"

#include <bit>

#define BINNING_MAX_SLICES      128
#define BINNING_MIN_SLICE_SIZE  512

struct MacroBinEntry
{
    int            TriangleIndex;
    uint16_t       MinTileX, MinTileY;
    uint16_t       MaxTileX, MaxTileY;
};

struct MacroTileBin
{
    MacroBinEntry* Entries;
    int            NumTriangles;
};

struct BinningContext
{
    const ExportTriangle* Triangles;
    const ExportSpan*     Spans;
    int                   NumSpans;
    int                   NumTriangles;
    int                   NumSlices;
    int                   SliceSize;
    int                   SliceSpan[BINNING_MAX_SLICES];
    int                   SliceSpanOffset[BINNING_MAX_SLICES];
    mutable AtomicInt     TilesCulled;
};

struct TileMasks
{
    uint64_t Touched;
    uint64_t Full;
};

static_assert(MACRO_TILE_SIZE_IN_TILES* MACRO_TILE_SIZE_IN_TILES <= 64, "tile masks need one bit per micro tile");

ScreenTile            TileBins[MAX_TILES];
static MacroTileBin   MacroTileBins[MAX_MACRO_TILES];

static MacroBinEntry*    MacroBinArena;
static TileMasks*        MacroBinMasks;
static uint32_t*         TileBinArena;
static AtomicInt         TileArenaOffset;
static AtomicBool        BinOverflow;
static int               SliceOffsets[BINNING_MAX_SLICES][MAX_MACRO_TILES];

size_t BinningMemorySize()
{
    return ArenaPushSize(MACRO_BIN_ARENA_ENTRIES * sizeof(MacroBinEntry), 64)
        + ArenaPushSize(MACRO_BIN_ARENA_ENTRIES * sizeof(TileMasks), 64)
        + ArenaPushSize(TILE_BIN_ARENA_ENTRIES * sizeof(uint32_t), 64);
}

void TriangleBinningInitialize(Arena* arena)
{
    MacroBinArena = ArenaPushArray<MacroBinEntry>(arena, MACRO_BIN_ARENA_ENTRIES, 64);
    MacroBinMasks = ArenaPushArray<TileMasks>(arena, MACRO_BIN_ARENA_ENTRIES, 64);
    TileBinArena = ArenaPushArray<uint32_t>(arena, TILE_BIN_ARENA_ENTRIES, 64);
    assert(MacroBinArena != NULL && MacroBinMasks != NULL && TileBinArena != NULL);

    for (int i = 0; i < MAX_TILES; ++i) {
        TileBins[i] = { NULL, 0 };
    }

    for (int i = 0; i < MAX_MACRO_TILES; ++i) {
        MacroTileBins[i] = { NULL, 0 };
    }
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
static PJD_INLINE void BinTriangleIntoMacroTiles(const ExportTriangle* triangle, int triangleIndex, int* offsets)
{
    if (!IsExportedTriangle(triangle)) {
        return;
    }

    int minTileX, minTileY, maxTileX, maxTileY;
    if (!TileRange(triangle->Setup, TILE_WIDTH, TILE_HEIGHT, 0, 0, PJD_FB_WIDTH, PJD_FB_HEIGHT, &minTileX, &minTileY, &maxTileX, &maxTileY)) {
        return;
    }

    const MacroBinEntry entry = { triangleIndex, (uint16_t)minTileX, (uint16_t)minTileY, (uint16_t)maxTileX, (uint16_t)maxTileY };

    for (int ty = minTileY / MACRO_TILE_SIZE_IN_TILES; ty <= maxTileY / MACRO_TILE_SIZE_IN_TILES; ++ty)
    {
        for (int tx = minTileX / MACRO_TILE_SIZE_IN_TILES; tx <= maxTileX / MACRO_TILE_SIZE_IN_TILES; ++tx)
        {
            const int macroTileIndex = ty * MACRO_TILE_COUNT_X + tx;
            if constexpr (WritePass) {
                MacroBinArena[offsets[macroTileIndex]++] = entry;
            } else {
                ++offsets[macroTileIndex];
            }
        }
    }
}

template<bool WritePass>
static void BinSliceIntoMacroTiles(const BinningContext* binning, int slice)
{
    int* offsets = SliceOffsets[slice];

    if constexpr (!WritePass) {
        memset(offsets, 0, sizeof(SliceOffsets[0]));
    }

    int remaining = min(binning->SliceSize, binning->NumTriangles - slice * binning->SliceSize);
    int spanIndex = binning->SliceSpan[slice];
    int spanOffset = binning->SliceSpanOffset[slice];

    for (; remaining > 0; ++spanIndex, spanOffset = 0)
    {
        const ExportSpan& span = binning->Spans[spanIndex];
        const int count = min((int)span.Count - spanOffset, remaining);
        remaining -= count;

        for (int i = (int)span.First + spanOffset, spanEnd = i + count; i < spanEnd; ++i) {
            BinTriangleIntoMacroTiles<WritePass>(&binning->Triangles[i], i, offsets);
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

        MacroTileBins[macroTileIndex].Entries = &MacroBinArena[start];
        MacroTileBins[macroTileIndex].NumTriangles = offset - start;
    }

    return true;
}

static PJD_INLINE int LocalTileIndex(int tileX, int tileY, int firstTileX, int firstTileY)
{
    return (tileY - firstTileY) * MACRO_TILE_SIZE_IN_TILES + (tileX - firstTileX);
}

static TileMasks ClassifyMacroBinEntry(const BinningContext* binning, const MacroBinEntry& entry, int firstTileX, int firstTileY, int* culled)
{
    const int minTileX = max((int)entry.MinTileX, firstTileX);
    const int maxTileX = min((int)entry.MaxTileX, firstTileX + MACRO_TILE_SIZE_IN_TILES - 1);
    const int minTileY = max((int)entry.MinTileY, firstTileY);
    const int maxTileY = min((int)entry.MaxTileY, firstTileY + MACRO_TILE_SIZE_IN_TILES - 1);

    TileMasks masks = {};

    if (entry.MinTileX == entry.MaxTileX && entry.MinTileY == entry.MaxTileY)
    {
        masks.Touched = 1ull << LocalTileIndex(minTileX, minTileY, firstTileX, firstTileY);
        return masks;
    }

    TriEdges edges;
    TriSetupComputeEdges(&binning->Triangles[entry.TriangleIndex].Setup, &edges);

    for (int ty = minTileY; ty <= maxTileY; ++ty)
    { 
        for (int tx = minTileX; tx <= maxTileX; ++tx)
        {
            const uint64_t bit = 1ull << LocalTileIndex(tx, ty, firstTileX, firstTileY);
            switch (ClassifyScreenTile(tx, ty, edges.Edges))
            {
            case TileCoverage::TILE_NO_COVERAGE:
                ++*culled;
                break;
            case TileCoverage::TILE_PARTIAL_COVERAGE:
                masks.Touched |= bit;
                break;
            case TileCoverage::TILE_FULL_COVERAGE:
                masks.Full |= bit;
                masks.Touched |= bit;
                break;
            }
        }
    }

    return masks;
}

static void BinMacroTileIntoTiles(size_t id, int macroTileStart, int macroTileEnd, void* context)
{
    const BinningContext* binning = (const BinningContext*)context;

    for (int macroTileIndex = macroTileStart; macroTileIndex < macroTileEnd; ++macroTileIndex)
    {
        const MacroTileBin& macroTile = MacroTileBins[macroTileIndex];
        if (macroTile.NumTriangles == 0) {
            continue;
        }

        const int firstTileX = (macroTileIndex % MACRO_TILE_COUNT_X) * MACRO_TILE_SIZE_IN_TILES;
        const int firstTileY = (macroTileIndex / MACRO_TILE_COUNT_X) * MACRO_TILE_SIZE_IN_TILES;

        // pass 1: cout per micro tile
        TileMasks* entryMasks = MacroBinMasks + (macroTile.Entries - MacroBinArena);

        int offsets[MACRO_TILE_SIZE_IN_TILES * MACRO_TILE_SIZE_IN_TILES] = {};
        int culled = 0;

        for (int i = 0; i < macroTile.NumTriangles; ++i)
        {
            const TileMasks masks = ClassifyMacroBinEntry(binning, macroTile.Entries[i], firstTileX, firstTileY, &culled);
            entryMasks[i] = masks;

            for (uint64_t bits = masks.Touched; bits; bits &= bits - 1) {
                ++offsets[std::countr_zero(bits)];
            }
        }

        binning->TilesCulled.fetch_add(culled, std::memory_order_relaxed);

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
            const TileMasks masks = entryMasks[i];
            const uint32_t triangleIndex = (uint32_t)macroTile.Entries[i].TriangleIndex;

            for (uint64_t bits = masks.Touched; bits; bits &= bits - 1)
            {
                const int local = std::countr_zero(bits);
                const uint32_t full = (masks.Full >> local) & 1 ? TILE_BIN_FULL_COVERAGE : 0u;
                TileBinArena[offsets[local]++] = triangleIndex | full;
            }
        }
    }
}

bool RunTriangleBinning(bool parallelize, const ExportTriangle* triangles, const ExportSpan* spans, int numSpans)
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
    context.TilesCulled.store(0, std::memory_order_relaxed);
    context.Triangles = triangles;
    context.Spans = spans;
    context.NumSpans = numSpans;
    context.NumTriangles = 0;

    for (int i = 0; i < numSpans; ++i) {
        context.NumTriangles += (int)spans[i].Count;
    }
    context.NumSlices = max(1, min(ROUND_UP_DIV_INT(context.NumTriangles, BINNING_MIN_SLICE_SIZE), BINNING_MAX_SLICES));
    context.SliceSize = ROUND_UP_DIV_INT(context.NumTriangles, context.NumSlices);

    for (int slice = 0, spanIndex = 0, spanStart = 0; slice < context.NumSlices; ++slice)
    {
        const int sliceStart = slice * context.SliceSize;
        while (spanIndex < numSpans - 1 && spanStart + (int)spans[spanIndex].Count <= sliceStart)
        {
            spanStart += (int)spans[spanIndex].Count;
            ++spanIndex;
        }
        context.SliceSpan[slice] = spanIndex;
        context.SliceSpanOffset[slice] = sliceStart - spanStart;
    }

    if (parallelize) ParallelFor(ThreadPool, 0, context.NumSlices, 1, &CountMacroTiles, true, &context);
    else CountMacroTiles(0, 0, context.NumSlices, &context);

    if (!AllocateMacroTileLists(&context, numMacroTiles)) {
        return false;
    }

    if (parallelize) ParallelFor(ThreadPool, 0, context.NumSlices, 1, &WriteMacroTiles, true, &context);
    else WriteMacroTiles(0, 0, context.NumSlices, &context);

    if (parallelize) ParallelFor(ThreadPool, 0, numMacroTiles, 1, &BinMacroTileIntoTiles, true, &context);
    else BinMacroTileIntoTiles(0, 0, numMacroTiles, &context);
    
    if (BinOverflow.load(std::memory_order_relaxed)) {
        return false;
    }

    RENDER_STATS_ADD(TilesCulled, context.TilesCulled.load(std::memory_order_relaxed));

    return true;
}