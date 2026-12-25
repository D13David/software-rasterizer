#if PJD_PROFILING_ENABLED

#include "common/profile.h"
#include "common/common.h"
#include "renderer/raster.h"
#include "renderer/raster2d.h"
#include "renderer/debughud.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#define MAX_NODES 128
#define MAX_STACK 64
#define NAME_LENGTH 64

struct ProfileStackEntry
{
    size_t  Id;
    double  StartTimeMs;
};

struct ProfileNode
{
    char    Name[NAME_LENGTH];

    // AllocationType stats
    double  Sum;
    int     Count;
};

struct ProfileSummary
{
    double  SumMs;
    double  PeakMs;
    int     Calls;
};

struct ProfileDisplay
{
    float   AvgMs;
    float   PeakMs;
    float   Calls;
};

struct ProfileStack
{
    ProfileStackEntry Entries[MAX_STACK];
    int               Top;
};

struct ProfilingContext
{
    SRWLOCK             Lock;
    ProfileNode         Nodes[MAX_NODES];
    size_t              NumNodes;
    LARGE_INTEGER       TimerFreq;

    ProfileSummary      Summary[MAX_NODES];
    int                 SummaryFrames;
    double              SummaryStartMs;
    ProfileDisplay      Display[MAX_NODES];
    size_t              NumDisplay;
    float               ScaleMs;
};

static ProfilingContext Context;
static PJD_THREAD_LOCAL ProfileStack Stack;

static PJD_INLINE double GetTimeMilliseconds()
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / Context.TimerFreq.QuadPart * 1000.0;
}

void ProfilerInitialize()
{
    InitializeSRWLock(&Context.Lock);
    QueryPerformanceFrequency(&Context.TimerFreq);
    Context.NumNodes = 0;

    memset(Context.Summary, 0, sizeof(Context.Summary));
    Context.SummaryFrames = 0;
    Context.SummaryStartMs = GetTimeMilliseconds();
    Context.NumDisplay = 0;
    Context.ScaleMs = HUD_BUDGET_30_MS;
}

size_t ProfileRegisterNode(const char* name)
{
    assert(name != nullptr);

    AcquireSRWLockExclusive(&Context.Lock);
    
    size_t id = 0;
    while (id < Context.NumNodes && strncmp(Context.Nodes[id].Name, name, NAME_LENGTH - 1) != 0) {
        ++id;
    }

    if (id == Context.NumNodes)
    {
        assert(Context.NumNodes < MAX_NODES);

        size_t id = Context.NumNodes;
        strncpy_s(Context.Nodes[id].Name, name, NAME_LENGTH);
        Context.Nodes[id].Sum = 0.0f;
        Context.Nodes[id].Count = 0;
        Context.NumNodes++;
    }

    ReleaseSRWLockExclusive(&Context.Lock);

    return id;
}

void ProfileStackPushId(size_t id)
{
    assert(Stack.Top < MAX_STACK);
    Stack.Entries[Stack.Top++] = { id, GetTimeMilliseconds() };
}

void ProfileStackPop()
{
    assert(Stack.Top > 0);

    ProfileStackEntry entry = Stack.Entries[--Stack.Top];
    double duration = GetTimeMilliseconds() - entry.StartTimeMs;

    AcquireSRWLockExclusive(&Context.Lock);
    ProfileNode* node = &Context.Nodes[entry.Id];

    node->Count++;
    node->Sum += duration;
    ReleaseSRWLockExclusive(&Context.Lock);
}

const char* ProfilerGetNodeName(size_t id)
{
    return Context.Nodes[id].Name;
}

static void RefreshDisplay(size_t numNodes, double nowMs)
{
    float maxPeakMs = 0.0f;
    for (size_t i = 0; i < numNodes; ++i)
    {
        ProfileSummary* summary = &Context.Summary[i];
        ProfileDisplay* display = &Context.Display[i];
        display->AvgMs = (float)(summary->SumMs / Context.SummaryFrames);
        display->PeakMs = summary->PeakMs;
        display->Calls = (float)summary->Calls / Context.SummaryFrames;
        *summary = {};

        maxPeakMs = max(maxPeakMs, display->PeakMs);
    }

    Context.NumDisplay = numNodes;
    Context.SummaryFrames = 0;
    Context.SummaryStartMs = nowMs;
    Context.ScaleMs = HudTimeScale(maxPeakMs);
}

void ProfilerReset()
{
    AcquireSRWLockExclusive(&Context.Lock);
    const size_t numNodes = Context.NumNodes;
    for (size_t i = 0; i < numNodes; i++)
    {
        ProfileNode* node = &Context.Nodes[i];
        ProfileSummary* summary = &Context.Summary[i];
        summary->SumMs += node->Sum;
        summary->PeakMs = max(summary->PeakMs, node->Sum);
        summary->Calls += node->Count;
        node->Sum = 0.0;
        node->Count = 0;
    }
    ReleaseSRWLockExclusive(&Context.Lock);

    Context.SummaryFrames++;
    const double nowMs = GetTimeMilliseconds();
    if (nowMs - Context.SummaryStartMs >= HUD_REFRESH_SECONDS * 1000.0) {
        RefreshDisplay(numNodes, nowMs);
    }
}

static rgba8 NodeTimeColor(float ms)
{
    if (ms > HUD_BUDGET_30_MS) return HUD_COLOR_BAD;
    if (ms > HUD_BUDGET_60_MS) return HUD_COLOR_WARN;
    return HUD_COLOR_GOOD;
}

void ProfilerDrawStats(CommandList* commandList, int posX, int posY, int width)
{
    const int barHeight = 4;
    const int rowHeight = HUD_LINE_HEIGHT + barHeight + 4;
    const rgba8 barColor = COLOR(0.40f, 0.55f, 0.85f);

    int numRows = 0;
    for (size_t i = 0; i < Context.NumDisplay; ++i) {
        numRows += Context.Display[i].Calls > 0.0f;
    }

    const int contentHeight = numRows > 0 ? HUD_LINE_HEIGHT + numRows * rowHeight : HUD_LINE_HEIGHT;
    int offsetY = HudPanel(commandList, posX, posY, width, HudPanelHeight(contentHeight), Format("PROFILER (bar = %.0f ms)", Context.ScaleMs));
    const int textX = posX + HUD_PADDING;
    const int barW = width - 2 * HUD_PADDING;
    const int rightX = textX + barW;

    if (numRows == 0)
    {
        CmdWriteString(commandList, "measuring...", textX, offsetY, HUD_COLOR_LABEL);
        return;
    }

    const char* numbersFormat = "%7.2f %8.2f %5.1f";
    const int numbersChars = 7 + 1 + 8 + 1 + 5;
    const int nameChars = barW / 8 - numbersChars - 1;

    CmdWriteString(commandList, Format("%7s %8s %5s", "ms", "peak", "calls"), rightX - numbersChars * 8, offsetY, HUD_COLOR_TEXT);
    offsetY += HUD_LINE_HEIGHT;

    for (size_t i = 0; i < Context.NumDisplay; ++i)
    {
        const ProfileDisplay* display = &Context.Display[i];
        if (display->Calls == 0) {
            continue;
        }

        CmdWriteString(commandList, Format("%.*s", nameChars, ProfilerGetNodeName(i)), textX, offsetY, HUD_COLOR_TEXT);
        CmdWriteString(commandList, Format(numbersFormat, display->AvgMs, display->PeakMs, display->Calls), rightX - numbersChars * 8, offsetY, NodeTimeColor(display->AvgMs));

        const int barY = offsetY + HUD_LINE_HEIGHT;
        HudBar(commandList, textX, barY, barW, barHeight, display->AvgMs / Context.ScaleMs, barColor);

        const int peakX = textX + (int)min(display->PeakMs / Context.ScaleMs * barW, (float)(barW - 1));
        CmdDrawLine(commandList, peakX, barY - 1, peakX, barY + barHeight, HUD_COLOR_TEXT);

        offsetY += rowHeight;
    }
}
#endif // #if PJD_PROFILING_ENABLED