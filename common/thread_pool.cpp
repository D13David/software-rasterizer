#include "common/thread_pool.h"
#include "common/common.h"
#include "common/arena_alloc.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <immintrin.h>

#define WORKER_SPIN_US 20

typedef struct Job
{
    void (*Proc)(size_t id, void*);
    void* Arg;
} Job;

typedef struct Worker
{
    size_t      Id;
    HANDLE      Handle;
    struct ThreadPool* Pool;
} Worker;

typedef struct ThreadPool
{
    Worker*     Workers;
    int         NumWorkers;
    AtomicBool  StopRequested;
    bool        FinishRemainingJobs;
    int         WorkersActive;
    int64_t     SpinTicks;

    // job queue
    void*       Buffer;
    int         Capacity;
    int         Head;
    int         Tail;
    AtomicInt   Size;

    CRITICAL_SECTION QueueLock;
    CONDITION_VARIABLE WorkAvailable;
    CONDITION_VARIABLE WorkFinished;
} ThreadPool;

static DWORD WINAPI ThreadProc(LPVOID);

size_t ThreadPoolMemorySize(int numWorkers, int maxJobs)
{
    return ArenaPushSize(sizeof(ThreadPool))
        + ArenaPushSize(sizeof(Worker) * numWorkers)
        + ArenaPushSize(sizeof(Job) * maxJobs);
}

ThreadPoolHandle ThreadPoolCreate(Arena* allocator, int numWorkers, int maxJobs)
{
    int threadsCreated = 0;

    if (numWorkers <= 0 || maxJobs <= 0) {
        return NULL;
    }

    size_t mark = ArenaMark(allocator);

    // create thread pool
    ThreadPool* pool = (ThreadPool*)ArenaPushZero(allocator, sizeof(ThreadPool));
    if (pool == NULL) {
        goto failed;
    }

    // move this before any other fail path, so deleting the critical section doesn't need to be extra guarded
    InitializeCriticalSection(&pool->QueueLock);
    InitializeConditionVariable(&pool->WorkAvailable);
    InitializeConditionVariable(&pool->WorkFinished);

    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    pool->SpinTicks = frequency.QuadPart * WORKER_SPIN_US / 1000000;

    pool->NumWorkers = numWorkers;
    pool->StopRequested = false;
    pool->FinishRemainingJobs = true;
    pool->WorkersActive = 0;

    // initialize worker threads
    pool->Workers = (Worker*)ArenaPushZero(allocator, sizeof(Worker) * numWorkers);
    if (pool->Workers == NULL) {
        goto failed;
    }

    // initialize job queue
    pool->Buffer = ArenaPush(allocator, sizeof(Job) * maxJobs);
    if (!pool->Buffer) {
        goto failed;
    }

    pool->Capacity = maxJobs;
    pool->Head = 0;
    pool->Tail = 0;
    pool->Size = 0;

    for (int i = 0; i < numWorkers; ++i) 
    {
        pool->Workers[i].Id = i;
        pool->Workers[i].Pool = pool;
        pool->Workers[i].Handle = CreateThread(NULL, 0, &ThreadProc, &pool->Workers[i], CREATE_SUSPENDED, NULL);
        if (!pool->Workers[i].Handle) {
            break;
        }
#if _DEBUG
        WCHAR threadName[16];
        swprintf_s(threadName, L"worker-%d", i);
        SetThreadDescription(pool->Workers[i].Handle, threadName);
#endif // _DEBUG

        ++threadsCreated;
    }

    if (threadsCreated != numWorkers) {
        pool->StopRequested = true;
    }

    for (int i = 0; i < numWorkers; ++i) {
        ResumeThread(pool->Workers[i].Handle);
    }

    // if stop was requested we tear down the pool and fail
    if (pool->StopRequested)
    {
        for (int i = 0; i < threadsCreated; ++i) 
        {
            WaitForSingleObject(pool->Workers[i].Handle, INFINITE);
            CloseHandle(pool->Workers[i].Handle);
        }

        goto failed;
    }

    return pool;

failed:
    if (pool != NULL) {
        DeleteCriticalSection(&pool->QueueLock);
    }
    ArenaPopTo(allocator, mark);

    return NULL;
}

void ThreadPoolDestroy(ThreadPoolHandle pool, ShutdownMode mode)
{
    if (pool == NULL) {
        return;
    }

    // request threads to stop and wake all of the workers
    EnterCriticalSection(&pool->QueueLock);
    pool->StopRequested = true;
    pool->FinishRemainingJobs = mode == ShutdownMode::WAIT_FOR_JOBS;
    WakeAllConditionVariable(&pool->WorkAvailable);
    LeaveCriticalSection(&pool->QueueLock);

    // sync with all workers
    for (int i = 0; i < pool->NumWorkers; ++i)
    {
        WaitForSingleObject(pool->Workers[i].Handle, INFINITE);
        CloseHandle(pool->Workers[i].Handle);
    }

    DeleteCriticalSection(&pool->QueueLock);
}

void ThreadPoolWaitForJobs(ThreadPoolHandle pool)
{
    if (pool == NULL) {
        return;
    }

    EnterCriticalSection(&pool->QueueLock);
    
    assert(!pool->StopRequested);
    while (pool->Size > 0 || pool->WorkersActive > 0) {
        SleepConditionVariableCS(&pool->WorkFinished, &pool->QueueLock, INFINITE);
    }

    LeaveCriticalSection(&pool->QueueLock);
}

int ThreadPoolAddJob(ThreadPoolHandle pool, void (*proc)(size_t, void*), void* arg)
{
    return ThreadPoolAddJobs(pool, proc, arg, 1);
}

int ThreadPoolAddJobs(ThreadPoolHandle pool, void (*proc)(size_t, void*), void* arg, int count)
{
    if (pool == NULL || proc == NULL || count <= 0) {
        return 0;
    }

    EnterCriticalSection(&pool->QueueLock);

    // job queue is full, can't add another job
    const int reserved = pool->StopRequested ? 0 : min(count, pool->Capacity - pool->Size.load(std::memory_order_relaxed));
    for (int i = 0; i < reserved; ++i)
    {
        *((Job*)pool->Buffer + pool->Tail) = { .Proc = proc, .Arg = arg };
        pool->Tail = (pool->Tail + 1) % pool->Capacity;
    }

    pool->Size.store(pool->Size.load(std::memory_order_relaxed) + reserved, std::memory_order_release);

    if (reserved == 1) {
        WakeConditionVariable(&pool->WorkAvailable);
    } 
    else {
        WakeAllConditionVariable(&pool->WorkAvailable);
    }

    LeaveCriticalSection(&pool->QueueLock);

    return reserved;
}

int ThreadPoolGetNumWorkers(ThreadPoolHandle pool)
{
    return pool ? pool->NumWorkers : 0;
}

static void SpinWaitForWork(ThreadPool* pool)
{
    LARGE_INTEGER start, now;
    QueryPerformanceCounter(&start);

    while (pool->Size.load(std::memory_order_relaxed) == 0 && !pool->StopRequested.load(std::memory_order_relaxed))
    {
        QueryPerformanceCounter(&now);

        if (now.QuadPart - start.QuadPart >= pool->SpinTicks)
            return;

        _mm_pause();
    }
}

static DWORD WINAPI ThreadProc(LPVOID arg)
{
    Worker* worker = (Worker*)arg;
    ThreadPool* pool = worker->Pool;

    while (true)
    {
        SpinWaitForWork(pool);

        EnterCriticalSection(&pool->QueueLock);

        // sleep until we get work
        while (pool->Size == 0 && !pool->StopRequested) {
            SleepConditionVariableCS(&pool->WorkAvailable, &pool->QueueLock, INFINITE);
        }

        // pool wants to tear down... so we leave
        if (pool->StopRequested && (!pool->FinishRemainingJobs || pool->Size == 0))
        {
            LeaveCriticalSection(&pool->QueueLock);
            break;
        }

        // dequeue next job
        Job job = *((Job*)pool->Buffer + pool->Head);
        pool->Head = (pool->Head + 1) % pool->Capacity;
        pool->Size = pool->Size - 1;

        pool->WorkersActive = pool->WorkersActive + 1;

        LeaveCriticalSection(&pool->QueueLock);

        job.Proc(worker->Id, job.Arg);

        EnterCriticalSection(&pool->QueueLock);

        pool->WorkersActive = pool->WorkersActive - 1;

        // wake up threads which wait for job to finish
        if (pool->Size == 0 && pool->WorkersActive == 0) {
            WakeAllConditionVariable(&pool->WorkFinished);
        }

        LeaveCriticalSection(&pool->QueueLock);
    }

    return 0;
}