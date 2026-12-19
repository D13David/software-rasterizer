#include "renderer/export_buffer.h"
#include "common/common.h"
#include "common/arena_alloc.h"
#include "renderer/raster.h"
#include "renderer/raster2d_internal.h"
#include "renderer/debughud.h"

#include <assert.h>
#include <atomic>

typedef struct RangeInt : Range
{
    AtomicBool Published;
} RangeInt;

typedef struct ExportBuffer
{
    size_t      Capacity;

    // memory head
    alignas(64) AtomicSize ReservedOffset;

    // range allocator
    size_t      MaxRanges;
    alignas(64) AtomicSize NextRegionIndex;
    RangeInt*   Ranges;

    CRITICAL_SECTION RangeLock;

    // debug stats
    bool              Overflowed;
    ExportBufferStats Gathered;
    SRWLOCK           PublishedLock;
    ExportBufferStats Published;

    uint8_t     Memory[1];
} ExportBuffer;

size_t ExportBufferMemorySize(size_t capacity, size_t maxRanges)
{
    return ArenaPushSize(sizeof(ExportBuffer) + capacity - 1, 64)
        + ArenaPushSize(sizeof(RangeInt) * maxRanges, alignof(RangeInt));
}

ExportBufferHandle ExportBufferCreate(struct Arena* allocator, size_t capacity, size_t maxRanges)
{
    if (capacity == 0 || maxRanges == 0) {
        return NULL;
    }

    size_t mark = ArenaMark(allocator);

    ExportBuffer* buffer = (ExportBuffer*)ArenaPush(allocator, sizeof(ExportBuffer) + capacity - 1, 64);
    RangeInt* ranges = ArenaPushArray<RangeInt>(allocator, maxRanges);
    if (!buffer || !ranges) 
    {
        ArenaPopTo(allocator, mark);
        return NULL;
    }

    buffer->Capacity = capacity;
    buffer->ReservedOffset.store(0, std::memory_order_relaxed);
    buffer->NextRegionIndex.store(0, std::memory_order_relaxed);
    buffer->MaxRanges = maxRanges;
    buffer->Ranges = ranges;

    for (size_t i = 0; i < maxRanges; ++i)
    {
        buffer->Ranges[i].Published.store(true, std::memory_order_relaxed);
        buffer->Ranges[i].Ptr = NULL;
        buffer->Ranges[i].Size = 0;
    }

    InitializeCriticalSection(&buffer->RangeLock);

    buffer->Overflowed = false;
    memset(&buffer->Gathered, 0, sizeof(buffer->Gathered));
    buffer->Gathered.Capacity = capacity;
    buffer->Gathered.MaxRanges = maxRanges;
    InitializeSRWLock(&buffer->PublishedLock);
    buffer->Published = buffer->Gathered;

    return buffer;
}

void ExportBufferDestroy(ExportBufferHandle buffer)
{
    if (buffer == NULL) {
        return;
    }
    DeleteCriticalSection(&buffer->RangeLock);
}

const Range* ExportBufferReserve(ExportBufferHandle buffer, size_t size)
{
    if (buffer == NULL || size == 0) {
        return NULL;
    }

    EnterCriticalSection(&buffer->RangeLock);

    const size_t currentOffset = buffer->ReservedOffset.load(std::memory_order_relaxed);
    const size_t rangeIndex = buffer->NextRegionIndex.load(std::memory_order_relaxed);

    if (size > buffer->Capacity - currentOffset || rangeIndex >= buffer->MaxRanges) 
    {
        buffer->Overflowed = true;
        LeaveCriticalSection(&buffer->RangeLock);
        return NULL;
    }

    RangeInt* range = &buffer->Ranges[rangeIndex];
    range->Ptr = &buffer->Memory[currentOffset];
    range->Size = size;
    range->Published.store(false, std::memory_order_relaxed);

    buffer->ReservedOffset.store(currentOffset + size, std::memory_order_relaxed);
    buffer->NextRegionIndex.store(rangeIndex + 1, std::memory_order_relaxed);

    LeaveCriticalSection(&buffer->RangeLock);

    return range;
}

void ExportBufferPublish(ExportBufferHandle buffer, const Range* range)
{
    assert(buffer && range);
    ((RangeInt*)range)->Published.store(true, std::memory_order_release);
}

size_t ExportBufferCapacity(ExportBufferHandle buffer)
{
    if (!buffer) {
        return 0;
    }
    return buffer->Capacity;
}

uint8_t* ExportBufferBase(ExportBufferHandle buffer)
{
    assert(buffer != NULL);
    return buffer->Memory;
}

size_t ExportBufferAvailableBytes(ExportBufferHandle buffer)
{
    if (!buffer) {
        return 0;
    }
    size_t reserved = buffer->ReservedOffset.load(std::memory_order_relaxed);
    return reserved < buffer->Capacity ? buffer->Capacity - reserved : 0;
}

size_t ExportBufferAvailableRanges(ExportBufferHandle buffer)
{
    if (!buffer) {
        return 0;
    }
    size_t next = buffer->NextRegionIndex.load(std::memory_order_relaxed);
    return next < buffer->MaxRanges ? buffer->MaxRanges - next : 0;
}

void ExportBufferReset(ExportBufferHandle buffer, bool forceFlush)
{
    if (buffer == NULL) {
        return;
    }

    if (!forceFlush && ((buffer->ReservedOffset / (float)buffer->Capacity) < 0.75f)) {
        return;
    }

    const size_t reserved = buffer->ReservedOffset.load(std::memory_order_relaxed);
    const size_t ranges = buffer->NextRegionIndex.load(std::memory_order_relaxed);

    if (reserved > 0)
    {
        ExportBufferStats& stats = buffer->Gathered;
        stats.PeakBytes = max(stats.PeakBytes, reserved);
        stats.PeakRanges = max(stats.PeakRanges, ranges);
        stats.ExportedBytes += reserved;
        stats.Batches++;
    }

    if (buffer->Overflowed)
    {
        buffer->Gathered.Spills++;
        buffer->Overflowed = false;
    }

    buffer->ReservedOffset.store(0, std::memory_order_relaxed);
    buffer->NextRegionIndex.store(0, std::memory_order_relaxed);
}

void ExportBufferPublishStats(ExportBufferHandle buffer)
{
    if (buffer == NULL) {
        return;
    }

    AcquireSRWLockExclusive(&buffer->PublishedLock);
    buffer->Published = buffer->Gathered;
    ReleaseSRWLockExclusive(&buffer->PublishedLock);

    buffer->Gathered.PeakBytes = 0;
    buffer->Gathered.PeakRanges = 0;
    buffer->Gathered.ExportedBytes = 0;
    buffer->Gathered.Batches = 0;
    buffer->Gathered.Spills = 0;
}

ExportBufferStats ExportBufferGetStats(ExportBufferHandle buffer)
{
    if (buffer == NULL) {
        return {};
    }

    AcquireSRWLockExclusive(&buffer->PublishedLock);
    const ExportBufferStats stats = buffer->Published;
    ReleaseSRWLockExclusive(&buffer->PublishedLock);

    return stats;
}

#define STATS_BAR_HEIGHT       8
#define STATS_RANGE_BAR_HEIGHT 4
#define STATS_GAP              4

int ExportBufferStatsHeight()
{
    return HudPanelHeight(HUD_LINE_HEIGHT + STATS_BAR_HEIGHT + STATS_GAP +          // bytes
                          HUD_LINE_HEIGHT + STATS_RANGE_BAR_HEIGHT + STATS_GAP +    // ranges
                          2 * HUD_LINE_HEIGHT);                                     // batches, traffic
}

static rgba8 UsageColor(float fraction, bool spilled)
{
    if (spilled) return HUD_COLOR_BAD;
    if (fraction > 0.75f) return HUD_COLOR_WARN;
    return HUD_COLOR_GOOD;
}

void ExportBufferStatsDraw(CommandList* commandList, const ExportBufferStats& stats, int x, int y, int width)
{
    const float toMB = 1.0f / (1024.0f * 1024.0f);
    const bool spilled = stats.Spills > 0;
    const float byteFractions = stats.Capacity ? (float)stats.PeakBytes / stats.Capacity : 0.0f;
    const float rangesFractions = stats.MaxRanges ? (float)stats.PeakRanges / stats.MaxRanges : 0.0f;

    int lineY = HudPanel(commandList, x, y, width, ExportBufferStatsHeight(), "EXPORT BUFFER");
    const int textX = x + HUD_PADDING;
    const int barW = width - 2 * HUD_PADDING;

    // peak batch against the capacity
    CmdWriteString(commandList, "peak", textX, lineY, HUD_COLOR_LABEL);
    CmdWriteString(commandList, Format("%7.1f / %.0f MB %5.1f%%", stats.PeakBytes * toMB, stats.Capacity * toMB, byteFractions * 100.0f),
        textX + 7 * 8, lineY, UsageColor(byteFractions, spilled));
    lineY += HUD_LINE_HEIGHT;
    HudBar(commandList, textX, lineY, barW, STATS_BAR_HEIGHT, byteFractions, UsageColor(byteFractions, spilled));
    lineY += STATS_BAR_HEIGHT + STATS_GAP;

    // peak ranges against the range table
    CmdWriteString(commandList, "ranges", textX, lineY, HUD_COLOR_LABEL);
    CmdWriteString(commandList, Format("%7zu / %zu MB %5.1f%%", stats.PeakRanges, stats.MaxRanges, rangesFractions * 100.0f),
        textX + 7 * 8, lineY, UsageColor(rangesFractions, false));
    lineY += HUD_LINE_HEIGHT;
    HudBar(commandList, textX, lineY, barW, STATS_BAR_HEIGHT, rangesFractions, UsageColor(rangesFractions, false));
    lineY += STATS_BAR_HEIGHT + STATS_GAP;

    // batches, a spill splits a vertex transform pass
    CmdWriteString(commandList, "batches", textX, lineY, HUD_COLOR_LABEL);
    CmdWriteString(commandList, Format("%7d", stats.Batches), textX + 7 * 8, lineY, HUD_COLOR_TEXT);
    CmdWriteString(commandList, "spills", textX + 17 * 8, lineY, HUD_COLOR_LABEL);
    CmdWriteString(commandList, Format("%4d", stats.Spills), textX + 23 * 8, lineY, spilled ? HUD_COLOR_BAD : HUD_COLOR_TEXT);
    lineY += HUD_LINE_HEIGHT;

    CmdWriteString(commandList, "reserved", textX, lineY, HUD_COLOR_LABEL);
    CmdWriteString(commandList, Format("%7.1f MB / frame", stats.ExportedBytes * toMB), textX + 7 * 8, lineY, HUD_COLOR_TEXT);
}