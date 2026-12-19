#include "renderer/export_buffer.h"
#include "common/common.h"
#include "common/arena_alloc.h"
#include "renderer/raster.h"
#include "renderer/raster2d_internal.h"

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

    buffer->ReservedOffset.store(0, std::memory_order_relaxed);
    buffer->NextRegionIndex.store(0, std::memory_order_relaxed);
}

void ExportBufferBucketsDebugDraw(ExportBufferHandle buffer, int x, int y, int width, int height)
{
    if (!buffer) return;

    const Target2D target = Target2D::SCREEN;

    // --- Stats Overlay ---
    size_t reserved = buffer->ReservedOffset.load(std::memory_order_acquire);
    size_t maxRanges = buffer->MaxRanges;
    size_t nextIndex = buffer->NextRegionIndex.load(std::memory_order_acquire);

    // Count published/reserved/unused regions
    size_t published = 0;
    size_t publishedRegions = 0;
    size_t reservedRegions = 0;
    for (size_t i = 0; i < nextIndex; ++i)
    {
        if (buffer->Ranges[i].Published.load(std::memory_order_acquire))
        {
            published += buffer->Ranges[i].Size;
            publishedRegions++;
        }
        else
            reservedRegions++;
    }
    size_t unusedRegions = maxRanges - nextIndex;

    int line = 0;
    Raster2DText(target, Format("Buffer Capacity: %.2f MB", buffer->Capacity / 1024.0f / 1024.0f), x, y + line * 16); line++;
    Raster2DText(target, Format("Reserved: %.2f MB (%.1f%%)", reserved / 1024.0f / 1024.0f, (float)reserved / buffer->Capacity * 100.0f), x, y + line * 16); line++;
    Raster2DText(target, Format("Published: %.2f MB (%.1f%%)", published / 1024.0f / 1024.0f, (float)published / buffer->Capacity * 100.0f), x, y + line * 16); line++;
    Raster2DText(target, Format("Regions: %zu/%zu (Published: %zu, Reserved: %zu, Unused: %zu)", nextIndex, maxRanges, publishedRegions, reservedRegions, unusedRegions), x, y + line * 16); line++;

    if (nextIndex > 0)
    {
        float avgSize = (float)reserved / nextIndex;
        Raster2DText(target, Format("Average Range Size: %.1f bytes", avgSize), x, y + line * 16); line++;
    }

    // --- Memory Usage Bar ---
    int barHeight = 16;
    int barY = y + line * 16 + 4;
    Raster2DRectangle(target, x, barY, width, barHeight, COLOR(0.1f, 0.1f, 0.1f), FillStyle::SOLID_FILL);

    int reservedW = (int)((float)reserved / buffer->Capacity * width);
    int publishedW = (int)((float)published / buffer->Capacity * width);

    Raster2DRectangle(target, x, barY, reservedW, barHeight, COLOR(1.0f, 1.0f, 0.0f), FillStyle::SOLID_FILL);
    Raster2DRectangle(target, x, barY, publishedW, barHeight, COLOR(0.0f, 1.0f, 0.0f), FillStyle::SOLID_FILL);

    // --- Compressed Region Queue ---
    int regionBarY = barY + barHeight + 8;
    int regionBarH = 50;
    const size_t bucketCount = width;
    const size_t regionsPerBucket = (maxRanges + bucketCount - 1) / bucketCount;

    for (size_t b = 0; b < bucketCount; ++b)
    {
        size_t startIdx = b * regionsPerBucket;
        size_t endIdx = startIdx + regionsPerBucket;
        if (endIdx > maxRanges) endIdx = maxRanges;

        size_t pub = 0, res = 0, unused = 0;
        for (size_t i = startIdx; i < endIdx; ++i)
        {
            if (i < nextIndex)
            {
                RangeInt& r = buffer->Ranges[i];
                if (r.Published.load(std::memory_order_acquire)) pub++;
                else res++;
            }
            else unused++;
        }

        int y0 = regionBarY;
        if (pub)
        {
            int h = (int)((float)pub / regionsPerBucket * regionBarH);
            Raster2DLine(target, x + (int)b, y0, x + (int)b, y0 + h, COLOR(0.0f, 1.0f, 0.0f));
            y0 += h;
        }
        if (res)
        {
            int h = (int)((float)res / regionsPerBucket * regionBarH);
            Raster2DLine(target, x + (int)b, y0, x + (int)b, y0 + h, COLOR(1.0f, 1.0f, 0.0f));
            y0 += h;
        }
        if (unused)
        {
            int h = regionBarH - (y0 - regionBarY);
            if (h > 0) Raster2DLine(target, x + (int)b, y0, x + (int)b, y0 + h, COLOR(0.25f, 0.25f, 0.25f));
        }
    }
}