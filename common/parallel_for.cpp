#include "common/parallel_for.h"
#include "common/common.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <immintrin.h>

#pragma comment(lib, "Synchronization.lib")

typedef struct ParallelForContext
{
    PJD_ALIGN(64)  AtomicInt64 NextIndex;
    PJD_ALIGN(64)  AtomicInt WorkersRemaining;
    PJD_ALIGN(64)  AtomicBool InUse;

    int             End;
    int             GrainSize;
    ParallelForFunc Func;
    void*           UserContext;
} ParallelForContext;

#define WORKER_NUM_SPIN_COUNT 256

#define MAX_ASYNC_PARALLEL_FOR 16

static ParallelForContext AsyncContexts[MAX_ASYNC_PARALLEL_FOR];

static ParallelForContext* AcquireAsyncContext()
{
    for (int i = 0; i < MAX_ASYNC_PARALLEL_FOR; ++i)
    {
        bool expected = false;

        if (AsyncContexts[i].InUse.compare_exchange_strong(expected, true, std::memory_order_acquire, std::memory_order_relaxed)) {
            return &AsyncContexts[i];
        }
    }

    return nullptr;
}

static void ReleaseAsyncContext(ParallelForContext* context)
{
    context->InUse.store(false, std::memory_order_release);
}

static void RunChunks(ParallelForContext* context, size_t id)
{
    while (true)
    {
        int64_t start = std::atomic_fetch_add_explicit(&context->NextIndex, context->GrainSize, std::memory_order_relaxed);

        if (start >= context->End) {
            break;
        }

        int64_t end = start + context->GrainSize;
        if (end >= context->End) {
            end = context->End;
        }

        context->Func(id, start, end, context->UserContext);
    }
}

static void ParallelForAsyncWorker(size_t id, void* arg)
{
    ParallelForContext* context = (ParallelForContext*)arg;

    RunChunks(context, id);

    if (context->WorkersRemaining.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        ReleaseAsyncContext(context);
    }
}

static void ParallelForSyncWorker(size_t id, void* arg)
{
    ParallelForContext* context = (ParallelForContext*)arg;

    RunChunks(context, id);

    if (context->WorkersRemaining.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        WakeByAddressAll(&context->WorkersRemaining);
    }
}

static void WaitForWorkers(ParallelForContext* context)
{
    for (int i = 0; i < WORKER_NUM_SPIN_COUNT; ++i)
    {
        if (context->WorkersRemaining.load(std::memory_order_acquire) == 0) {
            return;
        }
        _mm_pause();
    }

    while (true)
    {
        int remaining = context->WorkersRemaining.load(std::memory_order_acquire);
        if (remaining == 0) {
            return;
        }

        WaitOnAddress(&context->WorkersRemaining, &remaining, sizeof(remaining), INFINITE);
    }
}

void ParallelFor(ThreadPoolHandle pool, int begin, int end, int grainSize, ParallelForFunc func, bool syncWithTasks, void* userContext)
{
    if (pool == NULL || func == NULL || begin >= end) {
        return;
    }

    if (grainSize <= 0) {
        grainSize = 1;
    }

    int numWorkers = ThreadPoolGetNumWorkers(pool);

    const int64_t numChunks = (((int64_t)end - begin + grainSize - 1) / grainSize);
    const int numWorkerTasks = (int)min((int64_t)numWorkers, numChunks - 1);

    if (!syncWithTasks)
    {
        ParallelForContext* context = AcquireAsyncContext();

        if (context != nullptr)
        {
            context->NextIndex.store(begin, std::memory_order_relaxed);
            context->End = end;
            context->GrainSize = grainSize;
            context->Func = func;
            context->UserContext = userContext;
            context->WorkersRemaining.store(numWorkerTasks + 1, std::memory_order_relaxed);

            const int reserved = ThreadPoolAddJobs(pool, &ParallelForAsyncWorker, context, numWorkerTasks);
            context->WorkersRemaining.fetch_sub(numWorkerTasks - reserved, std::memory_order_acq_rel);

            if (context->WorkersRemaining.fetch_sub(1, std::memory_order_acq_rel) == 1)
            {
                ReleaseAsyncContext(context);
            }
            else
            {
                return;
            }
        }
    }

    ParallelForContext context = {};
    context.NextIndex.store(begin, std::memory_order_relaxed);
    context.End = end;
    context.GrainSize = grainSize;
    context.Func = func;
    context.UserContext = userContext;
    context.WorkersRemaining.store(numWorkerTasks, std::memory_order_relaxed);

    if (numWorkerTasks > 0)
    {
        const int reserved = ThreadPoolAddJobs(pool, &ParallelForSyncWorker, &context, numWorkerTasks);
        if (reserved < numWorkerTasks) {
            context.WorkersRemaining.fetch_sub(numWorkerTasks - reserved, std::memory_order_acq_rel);
        }
    }

    RunChunks(&context, (size_t)numWorkers);
    WaitForWorkers(&context);
}
