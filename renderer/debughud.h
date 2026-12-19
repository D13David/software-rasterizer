#ifndef PJD_RENDERER_DEBUGHUD_H
#define PJD_RENDERER_DEBUGHUD_H

#include "renderer/raster2d.h"

#define HUD_MARGIN       10
#define HUD_PADDING       6
#define HUD_LINE_HEIGHT  10
#define HUD_TITLE_HEIGHT (HUD_LINE_HEIGHT + 4)

#define HUD_COLOR_BACKGROUND COLOR(0.06, 0.06, 0.08)
#define HUD_COLOR_BORDER     COLOR(0.30, 0.30, 0.35)
#define HUD_COLOR_TITLE      COLOR(1.00, 0.80, 0.30)
#define HUD_COLOR_TEXT       COLOR(0.90, 0.90, 0.90)
#define HUD_COLOR_LABEL      COLOR(0.55, 0.55, 0.60)
#define HUD_COLOR_GOOD       COLOR(0.30, 0.85, 0.35)
#define HUD_COLOR_WARN       COLOR(1.00, 0.80, 0.20)
#define HUD_COLOR_BAD        COLOR(1.00, 0.30, 0.25)
#define HUD_COLOR_TRACK      COLOR(0.15, 0.15, 0.18)

#define HUD_REFRESH_SECONDS 0.25

#define HUD_BUDGET_60_MS (1000.0f / 60.0f)
#define HUD_BUDGET_30_MS (1000.0f / 30.0f)

float HudTimeScale(float maxMs);

PJD_INLINE int HudPanelHeight(int contentHeight)
{
    return HUD_TITLE_HEIGHT + contentHeight + 2 * HUD_PADDING;
}

int HudPanel(CommandList* commandList, int x, int y, int width, int height, const char* title);

void HudBar(CommandList* commandList, int x, int y, int width, int height, float fraction, rgba8 color);

#endif // PJD_RENDERER_DEBUGHUD_H