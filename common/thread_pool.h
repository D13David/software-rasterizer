#ifndef PJD_COMMON_THREAD_POOL_H
#define PJD_COMMON_THREAD_POOL_H

typedef struct ThreadPool* ThreadPoolHandle;

enum class ShutdownMode
{
    WAIT_FOR_JOBS,
    IMMEDIATE
};

size_t ThreadPoolMemorySize(int numWorkers, int maxJobs);
ThreadPoolHandle ThreadPoolCreate(struct Arena* allocator, int numWorkers, int maxJobs);
void ThreadPoolDestroy(ThreadPoolHandle pool, ShutdownMode mode);
void ThreadPoolWaitForJobs(ThreadPoolHandle pool);
int ThreadPoolAddJob(ThreadPoolHandle pool, void (*proc)(size_t, void*), void* arg);
int ThreadPoolAddJobs(ThreadPoolHandle pool, void (*proc)(size_t, void*), void* arg, int count);
int ThreadPoolGetNumWorkers(ThreadPoolHandle pool);

#endif // PJD_THREAD_POOL_H