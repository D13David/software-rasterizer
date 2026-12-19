#ifndef PJD_RENDERER_RASTER_2D_H
#define PJD_RENDERER_RASTER_2D_H

#include "renderer/raster_types.h"
#include "renderer/commandlist.h"

enum class FillStyle
{
    EMPTY_FILL,
    SOLID_FILL,
    LINE_FILL,
    LTSLASH_FILL,
    SLASH_FILL,
    BKSLASH_FILL,
    LTBKSLASH_FILL,
    HATCH_FILL,
    XHATCH_FILL,
    INTERLEAVE_FILL,
    WIDE_DOT_FILL,
    CLOSE_DOT_FILL
};

enum class LineStyle
{
    SOLID_LINE,
    DOTTED_LINE,
    CENTER_LINE,
    DASHED_LINE
};

enum class Target2D : uint8_t
{
    SCREEN,
    COLOR_BUFFER
};

#define MAX_2D_TEXT_LENGTH 1024

void CmdSet2DTarget(CommandList* commandList, Target2D target);
void CmdDrawPixel(CommandList* commandList, int x, int y, rgba8 color);
void CmdDrawPixelToScreen(CommandList* commandList, int x, int y, rgba8 color);
void CmdDrawLine(CommandList* commandList, int x0, int y0, int x1, int y1, rgba8 color, uint8_t thickness = 1, LineStyle style = LineStyle::SOLID_LINE);
void CmdDrawRectangle(CommandList* commandList, int x, int y, int w, int h, rgba8 color, FillStyle style = FillStyle::SOLID_FILL);
void CmdDrawCircle(CommandList* commandList, int cx, int cy, int radius, uint32_t color, FillStyle style = FillStyle::SOLID_FILL);
void CmdDrawEllipse(CommandList* commandList, int cx, int cy, int rx, int ry, uint32_t color, FillStyle style = FillStyle::SOLID_FILL);
void CmdWriteString(CommandList* commandList, const char* text, int posX, int posY, uint32_t color = COLOR(1, 1, 1));


#endif // PJD_RENDERER_RASTER_2D_H