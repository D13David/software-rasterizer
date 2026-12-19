#ifndef PJD_RENDERER_RASTER_2D_INTERNAL_H
#define PJD_RENDERER_RASTER_2D_INTERNAL_H

#include "renderer/raster2d.h"

void DrawPixel(int x, int y, rgba8 color);
void DrawPixelToScreen(int x, int y, rgba8 color);

void Raster2DLine(Target2D target, int x0, int y0, int x1, int y1, rgba8 color, uint8_t thickness = 1, LineStyle style = LineStyle::SOLID_LINE);
void Raster2DRectangle(Target2D target, int x, int y, int w, int h, rgba8 color, FillStyle style = FillStyle::SOLID_FILL);
void Raster2DCircle(Target2D target, int cx, int cy, int radius, rgba8 color, FillStyle style = FillStyle::SOLID_FILL);
void Raster2DEllipse(Target2D target, int cx, int cy, int rx, int ry, rgba8 color, FillStyle style = FillStyle::SOLID_FILL);
void Raster2DString(Target2D target, const char* text, int length, int x, int y, rgba8 color = COLOR(1, 1, 1));
void Raster2DText(Target2D target, const char* text, int x, int y, rgba8 color = COLOR(1, 1, 1));


#endif // PJD_RENDERER_RASTER_2D_H