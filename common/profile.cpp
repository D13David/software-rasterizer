#if PJD_PROFILING_ENABLED

#include "common/profile.h"
#include "common/common.h"
#include "renderer/raster.h"
#include "renderer/raster2d.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <float.h>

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

    // Lifetime stats
    double  Sum;
    double  Min;
    double  Max;
    int     Count;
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
    ProfileNode         LastFrame[MAX_NODES];
    int                 NumLastFrame;
    LARGE_INTEGER       TimerFreq;
};

static ProfilingContext Context;
static PJD_THREAD_LOCAL ProfileStack Stack;

static PJD_INLINE double GetTimeMilliseconds()
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / Context.TimerFreq.QuadPart * 1000.0;
}

static void ResetNode(ProfileNode* node)
{
    node->Sum = 0.0;
    node->Min = DBL_MAX;
    node->Max = 0.0;
    node->Count = 0;
}

void ProfilerInitialize()
{
    InitializeSRWLock(&Context.Lock);
    QueryPerformanceFrequency(&Context.TimerFreq);
    Context.NumNodes = 0;
    Context.NumLastFrame = 0;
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
        ResetNode(&Context.Nodes[id]);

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
    if (duration < node->Min) node->Min = duration;
    if (duration > node->Max) node->Max = duration;
    ReleaseSRWLockExclusive(&Context.Lock);
}

void ProfilerReset()
{
    AcquireSRWLockExclusive(&Context.Lock);
    memcpy(Context.LastFrame, Context.Nodes, Context.NumNodes * sizeof(ProfileNode));
    Context.NumLastFrame = Context.NumNodes;
    for (size_t i = 0; i < Context.NumNodes; i++)
    {
        Context.Nodes[i].Sum = 0.0;
        Context.Nodes[i].Count = 0;
    }
    ReleaseSRWLockExclusive(&Context.Lock);
}


void ProfilerDrawStats(CommandList* commandList, int posX, int posY, int width)
{
    const float maxFrameBudgetMs = 1000.0f / 30.0f;
    int offsetY = posY - 16;

    for (size_t i = 0; i < Context.NumNodes; i++)
    {
        const ProfileNode* node = &Context.LastFrame[i];
        if (node->Count == 0) {
            continue;
        }

        double avg = node->Sum / node->Count;
        double total = node->Sum;

        int minX = posX + int((node->Min / maxFrameBudgetMs) * width);
        int maxX = posX + int((node->Max / maxFrameBudgetMs) * width);
        int avgX = posX + int((avg / maxFrameBudgetMs) * width);
        int totalX = posX + int((total / maxFrameBudgetMs) * width);

        offsetY += 16;

        CmdWriteString(commandList, node->Name, posX, offsetY - 6);

        offsetY += 8;

        CmdDrawRectangle(commandList, posX, offsetY - 4, totalX - posX, 8, COLOR(0.75f, 0.75f, 0.75f), FillStyle::SLASH_FILL);
        CmdDrawLine(commandList, minX, offsetY - 4, minX, offsetY + 4, COLOR(0, 1, 0));
        CmdDrawLine(commandList, maxX, offsetY - 4, maxX, offsetY + 4, COLOR(1, 0, 0));
        CmdDrawLine(commandList, avgX, offsetY - 4, avgX, offsetY + 4, COLOR(0, 0, 1));

        CmdWriteString(commandList, Format("%.03fms (%.03fms)", total, avg), posX + width, offsetY - 4);
    }
}
#endif // #if PJD_PROFILING_ENABLED