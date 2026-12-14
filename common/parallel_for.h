#ifndef PJD_COMMON_PARALLEL_FOR_H
#define PJD_COMMON_PARALLEL_FOR_H

#include "common/thread_pool.h"

typedef void (*ParallelForFunc)(size_t id, int start, int end, void* context);

void ParallelFor(ThreadPoolHandle pool, int begin, int end, int grainSize, ParallelForFunc func, bool syncWithTasks, void* userContext);

#endif // PJD_COMMON_PARALLEL_FOR_H