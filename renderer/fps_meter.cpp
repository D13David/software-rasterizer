#include "renderer/fps_meter.h"
#include "renderer/debughud.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <algorithm>

#define HISTORY_SIZE 256
#define SUMMARY_INTERVAL_SECONDS 0.25

#define BUDGET_60_MS (1000.0f / 60.0f)
#define BUDGET_30_MS (1000.0f / 30.0f)

struct FpsMeterContext
{
    double  TicksToMs;
    int64_t LastTicks;

    float   FrameMs[HISTORY_SIZE];
    int     Head;
    int     Count;

    int64_t SummaryTicks;
    double  SummarySumMs;
    int     SummaryFrames;

    float   CurrentMs;
    float   AvgMs;
    float   MinMs;
    float   MaxMs;
    float   LowFps;
    float   ScaleMs;
};

FpsMeterContext Context;

static int64_t QueryTicks()
{
    LARGE_INTEGER ticks;
    QueryPerformanceCounter(&ticks);
    return ticks.QuadPart;
}

static rgba8 FrameTimeColor(float ms)
{
    if (ms <= BUDGET_60_MS * 1.05f) return HUD_COLOR_GOOD;
    if (ms <= BUDGET_30_MS * 1.05f) return HUD_COLOR_WARN;
    return HUD_COLOR_BAD;
}

static float GraphScale(float maxMs)
{
    const float steps[] = { BUDGET_60_MS, BUDGET_30_MS, 2 * BUDGET_30_MS, 4 * BUDGET_30_MS, 8 * BUDGET_30_MS, 16 * BUDGET_30_MS };
    for (float step : steps)
    {
        if (maxMs <= step) {
            return step;
        }
    }
    return max(maxMs, steps[PJD_ARRAY_SIZE(steps) - 1]);
}

static void RefreshSummary()
{
    if (Context.SummaryFrames == 0 || Context.Count == 0)
        return;

    Context.CurrentMs = (float)(Context.SummarySumMs / Context.SummaryFrames);
    Context.SummarySumMs = 0;
    Context.SummaryFrames = 0;

    float sorted[HISTORY_SIZE];
    double sum = 0.0f;
    for (int i = 0; i < Context.Count; ++i)
    {
        sorted[i] = Context.FrameMs[i];
        sum += sorted[i];
    }

    const int percentile99 = min(Context.Count - 1, (int)ceil(Context.Count * 0.99) - 1);
    std::nth_element(sorted, sorted + percentile99, sorted + Context.Count);

    Context.AvgMs = (float)(sum / Context.Count);
    Context.MinMs = *std::min_element(sorted, sorted + Context.Count);
    Context.MaxMs = *std::max_element(sorted, sorted + Context.Count);
    Context.LowFps = 1000.0f / sorted[percentile99];
    Context.ScaleMs = GraphScale(Context.MaxMs);
}

void FpsMeterInitialize()
{
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    
    memset(&Context, 0, sizeof(Context));
    Context.TicksToMs = 1000.0 / (double)frequency.QuadPart;
    Context.LastTicks = QueryTicks();
    Context.SummaryTicks = Context.LastTicks;
}

void FpsMeterUpdate()
{
    const int64_t ticks = QueryTicks();
    const float frameMs = (float)((ticks - Context.LastTicks) * Context.TicksToMs);
    Context.LastTicks = ticks;

    Context.FrameMs[Context.Head] = frameMs;
    Context.Head = (Context.Head + 1) % HISTORY_SIZE;
    Context.Count = min(Context.Count + 1, HISTORY_SIZE);

    Context.SummarySumMs += frameMs;
    Context.SummaryFrames++;

    if ((ticks - Context.SummaryTicks) * Context.TicksToMs >= SUMMARY_INTERVAL_SECONDS * 1000.0)
    {
        Context.SummaryTicks = ticks;
        RefreshSummary();
    }
}

void FpsMeterDraw(CommandList* commandList, int x, int y, int width, int height)
{
    int lineY = HudPanel(commandList, x, y, width, height, "FRAME TIME");
    const int textX = x + HUD_PADDING;

    if (Context.CurrentMs > 0.0f)
    {
        CmdWriteString(commandList, Format("%6.2f ms %6.1f fps", Context.CurrentMs, 1000.0f / Context.CurrentMs), textX, lineY, FrameTimeColor(Context.CurrentMs));
        lineY += HUD_LINE_HEIGHT;

        CmdWriteString(commandList, Format("avg %5.2f min %5.2f max %5.2f", Context.AvgMs, Context.MinMs, Context.MaxMs), textX, lineY, HUD_COLOR_TEXT);
        lineY += HUD_LINE_HEIGHT;

        CmdWriteString(commandList, Format("1%% low %6.1f fps", Context.LowFps), textX, lineY, HUD_COLOR_TEXT);
        lineY += HUD_LINE_HEIGHT;
    }
    else
    {
        CmdWriteString(commandList, "measuring...", textX, lineY, HUD_COLOR_LABEL);
        lineY += 3 * HUD_LINE_HEIGHT;
    }

    const int graphX = textX;
    const int graphY = lineY + 12;
    const int graphW = width - 2 * HUD_PADDING;
    const int graphH = y + height - HUD_PADDING - graphY;
    if (graphW <= 0 || graphH <= 0) {
        return;
    }

    CmdDrawRectangle(commandList, graphX, graphY, graphW, graphH, HUD_COLOR_TRACK, FillStyle::SOLID_FILL);

    const float scaleMs = Context.ScaleMs;
    const int graphBottom = graphY + graphH;

    const int numBars = min(Context.Count, min(HISTORY_SIZE, graphW));
    const int barW = max(1, graphW / min(HISTORY_SIZE, graphW));
    for (int i = 0; i < numBars; ++i)
    {
        const float ms = Context.FrameMs[(Context.Head - 1 - i + HISTORY_SIZE) % HISTORY_SIZE];
        const int h = max(1, (int)(min(ms / scaleMs, 1.0f) * graphH));
        const int barX = graphX + graphW - (i + 1) * barW;
        CmdDrawRectangle(commandList, barX, graphBottom - h, barW > 2 ? barW - 1 : barW, h, FrameTimeColor(ms), FillStyle::SOLID_FILL);
    }

    const float budgets[] = { BUDGET_60_MS, BUDGET_30_MS };
    const int budgetFps[] = { 60, 30 };
    assert(PJD_ARRAY_SIZE(budgets) == PJD_ARRAY_SIZE(budgetFps));
    for (int i = 0; i < PJD_ARRAY_SIZE(budgets); ++i)
    {
        if (budgets[i] > scaleMs) {
            continue;
        }
        
        const int lineAt = graphBottom - (int)(budgets[i] / scaleMs * graphH);
        CmdDrawLine(commandList, graphX, lineAt, graphX + graphW - 1, lineAt, HUD_COLOR_LABEL, 1, LineStyle::DOTTED_LINE);
        CmdWriteString(commandList, Format("%d", budgetFps[i]), graphX + 2, lineAt - 9, HUD_COLOR_LABEL);
    }
}
