#include "renderer/commandlist_internal.h"
#include "renderer/resources_internal.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#define RENDER_QUEUE_SIZE       64
#define MAX_UNPRESENTED_FRAMES  4

enum class QueueEntryType : uint8_t
{
    LIST,
    FRAME_BEGIN,
    SHUTDOWN
};

struct QueueEntry
{
    QueueEntryType     Type;
    const CommandList* CommandList;
    size_t             End;
    ExecuteSettings    Settings;
    FenceValue         Fence;
};

struct RenderThreadContext
{
    CRITICAL_SECTION     Lock;
    CONDITION_VARIABLE   Changed;
    HANDLE               Thread;
    DWORD                ThreadId;

    QueueEntry           Queue[RENDER_QUEUE_SIZE];
    int                  QueueHead;
    int                  QueueSize;

    FenceValue           LastSubmitted;
    FenceValue           Completed;

    // main thread
    uint32_t             MainFrame;
    uint32_t             PresentedFrame;
    FenceValue           FrameLastFence[MAX_UNPRESENTED_FRAMES];
    bool                 InPresent;
    uint32_t             PresentingFrame;

    // render thread
    uint32_t             BackendFrame;
    bool                 BackendFrameAcquired;

    uint32_t             BufferCount;

    // shared scheduling state
    bool                 DrainRequested;
    bool                 Stopping;
};

static RenderThreadContext Context;

static auto LockContext()
{
    EnterCriticalSection(&Context.Lock);
    return makeScoped([] {
        LeaveCriticalSection(&Context.Lock);
    });
}

#define LOCK_CONTEXT \
    for (bool _once = true; _once; _once = false) \
        for (auto _lock = LockContext(); _once; _once = false)

static void QueuePushLocked(const QueueEntry& entry)
{
    assert(Context.QueueSize < RENDER_QUEUE_SIZE);

    const uint32_t index = (Context.QueueHead + Context.QueueSize) % RENDER_QUEUE_SIZE;

    Context.Queue[index] = entry;
    ++Context.QueueSize;

    WakeAllConditionVariable(&Context.Changed);
}

static bool QueueWaitForSpaceLocked()
{
    while (Context.QueueSize == RENDER_QUEUE_SIZE)
    {
        if (Context.Stopping) {
            return false;
        }

        SleepConditionVariableCS(&Context.Changed, &Context.Lock, INFINITE);
    }

    return !Context.Stopping;
}

static FenceValue EnqueueLocked(QueueEntry entry)
{
    if (!QueueWaitForSpaceLocked()) {
        return 0;
    }

    entry.Fence = ++Context.LastSubmitted;

    QueuePushLocked(entry);

    return entry.Fence;
}

static bool FenceIsCompleteLocked(FenceValue fence)
{
    return Context.Completed >= fence;
}

static DWORD WINAPI RenderThreadProc(LPVOID)
{
    assert(GetCurrentThreadId() == Context.ThreadId);

    while (true)
    {
        QueueEntry entry = {};

        LOCK_CONTEXT
        {
            while (Context.QueueSize == 0) {
                SleepConditionVariableCS(&Context.Changed, &Context.Lock, INFINITE);
            }

            entry = Context.Queue[Context.QueueHead];
            Context.QueueHead = (Context.QueueHead + 1) % RENDER_QUEUE_SIZE;
            --Context.QueueSize;

            WakeAllConditionVariable(&Context.Changed);
        }

        switch (entry.Type)
        {
        case QueueEntryType::LIST:
        {
            ExecuteCommandList(entry.CommandList, entry.End, entry.Settings);
            break;
        }
        case QueueEntryType::FRAME_BEGIN:
        {
            ++Context.BackendFrame;
            Context.BackendFrameAcquired = false;
            ExecuteFrameBegin();
            break;
        }
        case QueueEntryType::SHUTDOWN:
        {
            return 0;
        }
        default:
        {
            assert(false && "invalid render queue entry");
            break;
        }
        }

        LOCK_CONTEXT
        {
            assert(entry.Fence >= Context.Completed);
            Context.Completed = entry.Fence;
            WakeAllConditionVariable(&Context.Changed);
        }
    }
}

void RenderThreadStart(int bufferCount)
{
    assert(bufferCount > 0);
    assert(Context.Thread == NULL);

    Context.BufferCount = (uint32_t)bufferCount;

    InitializeCriticalSection(&Context.Lock);
    InitializeConditionVariable(&Context.Changed);

    Context.QueueHead = 0;
    Context.QueueSize = 0;

    Context.LastSubmitted = 0;
    Context.Completed = 0;

    Context.MainFrame = 0;
    Context.PresentedFrame = 0;

    memset(Context.FrameLastFence, 0, sizeof(Context.FrameLastFence));

    Context.InPresent = false;
    Context.PresentingFrame = 0;

    Context.BackendFrame = 0;
    Context.BackendFrameAcquired = false;

    Context.DrainRequested = false;
    Context.Stopping = false;

    Context.Thread = CreateThread(NULL, 0, RenderThreadProc, NULL, 0, &Context.ThreadId);

    CHECKED(Context.Thread != NULL);

    if (Context.Thread != NULL) {
        SetThreadDescription(Context.Thread, L"Render Thread");
    }
}

void RenderThreadStop()
{
    if (Context.Thread == NULL) {
        return;
    }

    WaitIdle();

    LOCK_CONTEXT
    {
        assert(!Context.InPresent);

        Context.Stopping = true;

        WakeAllConditionVariable(&Context.Changed);

        // Wait until there is room for the shutdown entry.
        while (Context.QueueSize == RENDER_QUEUE_SIZE) {
            SleepConditionVariableCS(&Context.Changed, &Context.Lock, INFINITE);
        }

        QueueEntry entry = {};
        entry.Type = QueueEntryType::SHUTDOWN;

        QueuePushLocked(entry);
    }

    const DWORD result = WaitForSingleObject(Context.Thread, INFINITE);

    CHECKED(result == WAIT_OBJECT_0);

    CloseHandle(Context.Thread);
    Context.Thread = NULL;
    Context.ThreadId = 0;

    DeleteCriticalSection(&Context.Lock);
}

FenceValue CommandListSubmit(CommandList* commandList)
{
    assert(commandList != NULL);

    if (commandList == NULL) {
        return GetLastSubmittedFence();
    }

    if (commandList->Overflowed)
    {
        Trace("command commandList overflowed (%zu bytes), cannot be submitted\n", commandList->Capacity);
        return GetLastSubmittedFence();
    }

    if (commandList->NumCommands == 0) {
        return GetLastSubmittedFence();
    }

    for (int i = 0; i < LIFETIME_ID_COUNT; ++i)
    {
        if ((commandList->ReferencedLifetimes & (1u << i)) == 0) {
            continue;
        }

        if (commandList->ReleaseCounts[i] != ResourcesGetReleaseCount((LifetimeId)i))
        {
            assert(false && "command commandList references a released resource lifetime");

            Trace("command commandList outlived a resource release, cannot be submitted\n");

            return GetLastSubmittedFence();
        }
    }

    QueueEntry entry = {};
    entry.Type = QueueEntryType::LIST;
    entry.CommandList = commandList;
    entry.End = commandList->Offset;
    entry.Settings = RasterGetExecuteSettings();

    FenceValue fence = 0;

    LOCK_CONTEXT
    {
        if (!QueueWaitForSpaceLocked()) {
            return Context.LastSubmitted;
        }

        fence = Context.LastSubmitted + 1;

        entry.Fence = fence;

        ResourcesNotUse(commandList->MemoryLifetime, fence);

        for (int i = 0; i < LIFETIME_ID_COUNT; ++i)
        {
            if ((commandList->ReferencedLifetimes & (1u << i)) != 0) {
                ResourcesNotUse((LifetimeId)i, fence);
            }
        }

        commandList->LastSubmit = fence;

        Context.LastSubmitted = fence;

        QueuePushLocked(entry);
    }

    return fence;
}

void RenderThreadBeginFrame()
{
    LOCK_CONTEXT
    {
        assert(!Context.InPresent && "BeginFrame between PresentBegin and PresentEnd");

        assert(!Context.Stopping && "BeginFrame after render thread shutdown");

        if (Context.Stopping) {
            return;
        }

        while (Context.MainFrame - Context.PresentedFrame >= MAX_UNPRESENTED_FRAMES)
        {
            SleepConditionVariableCS(&Context.Changed, &Context.Lock, INFINITE);

            if (Context.Stopping) {
                return;
            }
        }

        Context.FrameLastFence[Context.MainFrame % MAX_UNPRESENTED_FRAMES] = Context.LastSubmitted;

        QueueEntry entry = {};
        entry.Type = QueueEntryType::FRAME_BEGIN;

        if (EnqueueLocked(entry) == 0) {
            return;
        }

        ++Context.MainFrame;
    }
}

FenceValue GetLastSubmittedFence()
{
    LOCK_CONTEXT{
        return Context.LastSubmitted;
    }
}

bool FenceIsComplete(FenceValue fence)
{
    LOCK_CONTEXT{
        return FenceIsCompleteLocked(fence);
    }
}

void FenceWait(FenceValue fence)
{
    LOCK_CONTEXT 
    {
        assert(fence <= Context.LastSubmitted && "waiting for a fence that was never submitted");

        while (!FenceIsCompleteLocked(fence)) {
            SleepConditionVariableCS(&Context.Changed, &Context.Lock, INFINITE);
        }
    }
}

void WaitIdle()
{
    LOCK_CONTEXT
    {
        assert(!Context.InPresent && "WaitIdle between PresentBegin and PresentEnd");

        Context.DrainRequested = true;

        WakeAllConditionVariable(&Context.Changed);

        const FenceValue target = Context.LastSubmitted;

        while (Context.Completed < target) {
            SleepConditionVariableCS(&Context.Changed, &Context.Lock, INFINITE);
        }

        Context.DrainRequested = false;

        WakeAllConditionVariable(&Context.Changed);

    }
}

uint32_t RenderThreadPresentBegin()
{
    FenceValue fence = 0;
    uint32_t frame = 0;

    LOCK_CONTEXT
    {
        assert(!Context.InPresent && "PresentBegin called twice");

        if (Context.InPresent) {
            return UINT32_MAX;
        }

        frame = Context.PresentedFrame + 1;

        assert(frame <= Context.MainFrame &&
               "Every begun frame must be presented");

        if (frame > Context.MainFrame) {
            return UINT32_MAX;
        }

        Context.InPresent = true;
        Context.PresentingFrame = frame;

        if (frame == Context.MainFrame) {
            fence = Context.LastSubmitted;
        }
        else {
            fence = Context.FrameLastFence[frame % MAX_UNPRESENTED_FRAMES];
        }
    }

    FenceWait(fence);

    return frame;
}

void RenderThreadPresentEnd()
{
    LOCK_CONTEXT
    {
        if (!Context.InPresent) {
            return;
        }

        Context.PresentedFrame = max(Context.PresentedFrame, Context.PresentingFrame);

        Context.InPresent = false;

        WakeAllConditionVariable(&Context.Changed);
    }
}


bool RenderThreadIsPresenting()
{
    LOCK_CONTEXT{
        return Context.InPresent;
    }
}

uint32_t RenderThreadAcquireFrameBuffer()
{
    assert(GetCurrentThreadId() == Context.ThreadId);

    if (!Context.BackendFrameAcquired)
    {
        LOCK_CONTEXT
        {
            while (Context.PresentedFrame + Context.BufferCount < Context.BackendFrame && !Context.DrainRequested && !Context.Stopping) {
                SleepConditionVariableCS(&Context.Changed, &Context.Lock, INFINITE);
            }
        }

        Context.BackendFrameAcquired = true;
    }
    return Context.BackendFrame % Context.BufferCount;
}