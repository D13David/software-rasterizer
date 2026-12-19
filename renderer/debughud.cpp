#include "renderer/debughud.h"

int HudPanel(CommandList* commandList, int x, int y, int width, int height, const char* title)
{
    CmdDrawRectangle(commandList, x, y, width, height, HUD_COLOR_BACKGROUND, FillStyle::SOLID_FILL);
    CmdDrawRectangle(commandList, x, y, width, height, HUD_COLOR_BORDER, FillStyle::EMPTY_FILL);

    CmdWriteString(commandList, title, x + HUD_PADDING, y + HUD_PADDING, HUD_COLOR_TITLE);
    const int separatorY = y + HUD_PADDING + HUD_TITLE_HEIGHT - 3;
    CmdDrawLine(commandList, x + 1, separatorY, x + width - 2, separatorY, HUD_COLOR_BORDER);

    return y + HUD_PADDING + HUD_TITLE_HEIGHT;
}

float HudTimeScale(float maxMs)
{
    const float steps[] = { HUD_BUDGET_60_MS, HUD_BUDGET_30_MS, 2 * HUD_BUDGET_30_MS, 4 * HUD_BUDGET_30_MS, 8 * HUD_BUDGET_30_MS, 16 * HUD_BUDGET_30_MS };
    for (float step : steps)
    {
        if (maxMs <= step) {
            return step;
        }
    }
    return max(maxMs, steps[PJD_ARRAY_SIZE(steps) - 1]);
}

void HudBar(CommandList* commandList, int x, int y, int width, int height, float fraction, rgba8 color)
{
    if (fraction < 0.0f) fraction = 0.0f;
    if (fraction > 1.0f) fraction = 1.0f;

    CmdDrawRectangle(commandList, x, y, width, height, HUD_COLOR_TRACK, FillStyle::SOLID_FILL);
    const int filled = (int)(fraction * width + 0.5f);
    if (filled > 0) {
        CmdDrawRectangle(commandList, x, y, filled, height, color, FillStyle::SOLID_FILL);
    }
}