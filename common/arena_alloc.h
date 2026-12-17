#ifndef PJD_COMMON_ARENA_ALLOC_H
#define PJD_COMMON_ARENA_ALLOC_H

#include "common/common.h"

#include <stddef.h>
#include <stdint.h>

#define ARENA_DEFAULT_ALIGNMENT 16

struct Arena
{
    const char* Name;
    uint8_t*    Base;
    size_t      Capacity;
    size_t      Offset;
    size_t      Peak;
};

bool ArenaCreate(Arena* arena, const char* name, size_t capacity);
void ArenaDestroy(Arena* arena);

void* ArenaPush(Arena* arena, size_t size, size_t alignment = ARENA_DEFAULT_ALIGNMENT);
void* ArenaPushZero(Arena* arena, size_t size, size_t alignment = ARENA_DEFAULT_ALIGNMENT);
size_t ArenaMark(const Arena* arena);
void ArenaPopTo(Arena* arena, size_t mark);
void ArenaReset(Arena* arena);

PJD_INLINE size_t ArenaPushSize(size_t size, size_t alignment = ARENA_DEFAULT_ALIGNMENT)
{
    return size + alignment - 1;
}

template<typename T>
T* ArenaPushArray(Arena* arena, size_t count, size_t alignment = alignof(T) > ARENA_DEFAULT_ALIGNMENT ? alignof(T) : ARENA_DEFAULT_ALIGNMENT)
{
    return (T*)ArenaPush(arena, sizeof(T) * count, alignment);
}

struct ArenaScope
{
    Arena* Target;
    size_t Mark;

    explicit ArenaScope(Arena* allocator)
        : Target(allocator), Mark(ArenaMark(allocator))
    {}
    ~ArenaScope()
    {
        ArenaPopTo(Target, Mark);
    }
    ArenaScope(const ArenaScope&) = delete;
    ArenaScope& operator=(const ArenaScope&) = delete;
};

#endif // PJD_COMMON_ARENA_ALLOC_H