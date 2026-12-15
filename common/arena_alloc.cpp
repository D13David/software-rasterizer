#include "common/arena_alloc.h"

static void DefaultArena(Arena* arena)
{
    memset(arena, 0, sizeof(Arena));
}

bool ArenaCreate(Arena* arena, const char* name, size_t capacity)
{
    DefaultArena(arena);

    arena->Name = name;

    if (capacity == 0) {
        return true;
    }

    arena->Base = (uint8_t*)VirtualAlloc(NULL, capacity, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (arena->Base == NULL) {
        return false;
    }

    arena->Capacity = capacity;

    return true;
}

void ArenaDestroy(Arena* arena)
{
    if (arena->Base) {
        VirtualFree(arena->Base, 0, MEM_RELEASE);
    }
    DefaultArena(arena);
}

void* ArenaPush(Arena* arena, size_t size, size_t alignment /*= ARENA_DEFAULT_ALIGNMENT*/)
{
    assert(alignment > 0 && (alignment & (alignment - 1)) == 0);

    uintptr_t base = (uintptr_t)arena->Base;
    uintptr_t start = (base + arena->Offset + alignment - 1) & ~(uintptr_t)(alignment - 1);
    size_t end = (start - base) + size;

    if (arena->Base == NULL || end > arena->Capacity)
    {
        Trace("arena '%s' out of memory: %zu bytes requested, %zu of %zu used\n", arena->Name, size, arena->Offset, arena->Capacity);
        return NULL;
    }

    arena->Offset = end;
    if (end > arena->Peak) {
        arena->Peak = end;
    }

    return (void*)start;
}

void* ArenaPushZero(Arena* arena, size_t size, size_t alignment /*= ARENA_DEFAULT_ALIGNMENT*/)
{
    void* ptr = ArenaPush(arena, size, alignment);
    if (ptr) {
        memset(ptr, 0, size);
    }
    return ptr;
}

size_t ArenaMark(const Arena* arena)
{
    return arena->Offset;
}

void ArenaPopTo(Arena* arena, size_t mark)
{
    assert(mark <= arena->Offset);
    arena->Offset = mark;
}

void ArenaReset(Arena* arena)
{
    arena->Offset = 0;
}