#ifndef PJD_RENDERER_EXPORT_BUFFER_H
#define PJD_RENDERER_EXPORT_BUFFER_H

#include <stdint.h>
#include <stddef.h>

typedef struct ExportBuffer* ExportBufferHandle;

typedef struct Range
{
    uint8_t*    Ptr;
    size_t      Size;
} Range;

size_t ExportBufferMemorySize(size_t capacity, size_t maxRanges);
ExportBufferHandle ExportBufferCreate(struct Arena* allocator, size_t capacity, size_t maxRanges);
void ExportBufferDestroy(ExportBufferHandle buffer);
size_t ExportBufferCapacity(ExportBufferHandle buffer);
uint8_t* ExportBufferBase(ExportBufferHandle buffer);
size_t ExportBufferAvailableBytes(ExportBufferHandle buffer);
size_t ExportBufferAvailableRanges(ExportBufferHandle buffer);
void ExportBufferReset(ExportBufferHandle buffer, bool forceFlush);

// producer API
const Range* ExportBufferReserve(ExportBufferHandle buffer, size_t size);
void ExportBufferPublish(ExportBufferHandle buffer, const Range* range);

// consumer API
Range ExportBufferReadPublished(ExportBufferHandle buffer);

void ExportBufferBucketsDebugDraw(ExportBufferHandle buffer, int x, int y, int width, int height);

#endif // PJD_RENDERER_EXPORT_BUFFER_H