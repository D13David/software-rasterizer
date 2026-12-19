#ifndef PJD_RENDERER_RASTER_DEBUG_H
#define PJD_RENDERER_RASTER_DEBUG_H

#include "common/common.h"
#include "renderer/export_buffer.h"

void SetWireframeOverlay(bool enabled);

ExportBufferStats GetExportBufferStats();

#if PJD_DEBUG_VIEW_ENABLED

enum class DebugMode
{
    NONE,
    TILE_CLASSIFICATION,
    FACE_DERIVATIVES,
    FACE_MIP_MAP_LEVEL,
    DEPTH_BUFFER
};

void SetDebugMode(DebugMode mode);

#endif // PJD_DEBUG_VIEW_ENABLED

#endif // PJD_RENDERER_RASTER_DEBUG_H