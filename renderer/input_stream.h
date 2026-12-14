#ifndef PJD_RENDERER_INPUT_STREAM
#define PJD_RENDERER_INPUT_STREAM

#include "renderer/raster_types.h"

void InputStreamComputeOffsets (InputElementDescriptor* elements, int numElements);

size_t InputStreamStride (const InputElementDescriptor* elements, int numElements, uint32_t streamIndex = 0);

const InputElementDescriptor* InputStreamElementByType (const InputElementDescriptor* elements, int numElements, InputElementType type,
    uint32_t typeIndex = 0, uint32_t streamIndex = UINT32_MAX);

const void* InputStreamElementPtr (const void* stream, const InputElementDescriptor* element, size_t stride, size_t index);

#endif // PJD_RENDERER_INPUT_STREAM