#ifndef PJD_COMMON_HANDLE_POOL_H
#define PJD_COMMON_HANDLE_POOL_H

#include <stdint.h>
#include <assert.h>
#include <compare>

#define HANDLE_INDEX_BITS 16
#define HANDLE_INDEX_MASK ((1u << HANDLE_INDEX_BITS) - 1)
#define HANDLE_INVALID_INDEX UINT32_MAX

#define PJD_DEFINE_HANDLE(type)                                \
    struct type##Handle {                                      \
        uint32_t Value = 0;                                    \
        auto operator<=>(const type##Handle&) const = default; \
        static const type##Handle INVALID;                     \
    };                                                         \
    inline constexpr type##Handle type##Handle::INVALID{};

#define PJD_DECLARE_POOL(type)                                               \
    void type##Destroy(type##Handle handle);                                 \
    bool type##IsValid(type##Handle handle);                                 \
    void type##PoolReset();                                                  \
    void type##PoolReleaseLifetime(LifetimeId lifetime);                     \

#define PJD_DEFINE_POOL_2(type, capacity) PJD_DEFINE_POOL_3(type, capacity, nullptr)

#define PJD_DEFINE_POOL_3(type, capacity, destroyFn)                         \
    using type##HandlePool = HandlePool<type##Slot, type##Handle, capacity>; \
    type##HandlePool type##Pool;                                             \
    void type##Destroy(type##Handle handle) {                                \
        type##Pool.Free(handle);                                             \
    }                                                                        \
    bool type##IsValid(type##Handle handle) {                                \
        return type##Pool.Get(handle) != NULL;                               \
    }                                                                        \
    void type##PoolReset() {                                                 \
        type##Pool.Reset();                                                  \
    }                                                                        \
    void type##PoolReleaseLifetime(LifetimeId lifetime) {                    \
        type##Pool.ForEach([lifetime](type##Handle handle, type##Slot* slot) { \
            if (slot->AllocationType == lifetime) {                                \
                type##Pool.Free(handle);                                     \
            }                                                                \
        });                                                                  \
    }

#define PJD_DEFINE_POOL(...) PJD_MACRO_DISPATCH(PJD_DEFINE_POOL, __VA_ARGS__)

template<typename T, typename Handle, uint32_t Capacity>
struct HandlePool
{
    static_assert(Capacity > 0 && Capacity <= HANDLE_INDEX_MASK + 1, "pool too large for the handle index");

    static_assert(HANDLE_INDEX_BITS < 32, "invalid handle index bit count");

    static constexpr uint32_t INVALID_INDEX = HANDLE_INVALID_INDEX;

    using DestroyFn = void (*)(Handle, T*);

    T         Items[Capacity];
    uint16_t  Generations[Capacity];
    uint32_t  NextFree[Capacity];
    bool      Alive[Capacity];

    uint32_t  FreeHead;
    uint32_t  Used;
    uint32_t  NumAlive;

    DestroyFn Destroy = nullptr;

    explicit HandlePool(DestroyFn destroy = nullptr)
    : Destroy(destroy)
    {
        for (uint32_t i = 0; i < Capacity; ++i)
        {
            Generations[i] = 1;
            NextFree[i] = INVALID_INDEX;
            Alive[i] = false;
        }

        FreeHead = INVALID_INDEX;
        Used = 0;
        NumAlive = 0;
    }

   
    bool Full() const
    {
        return NumAlive == Capacity;
    }

    void Reset()
    {
        for (uint32_t i = 0; i < Used; ++i)
        {
            if (++Generations[i] == 0)
                Generations[i] = 1;
        }

        FreeHead = UINT32_MAX;
        Used = 0;
        NumAlive = 0;
    }

    Handle Allocate(T** item)
    {
        assert(item != NULL);

        *item = NULL;

        uint32_t index;

        if (FreeHead != INVALID_INDEX)
        {
            index = FreeHead;
            FreeHead = NextFree[index];
        }
        else if (Used < Capacity)
        {
            index = Used++;
        }
        else
        {
            return Handle::INVALID;
        }

        Alive[index] = true;
        ++NumAlive;

        *item = &Items[index];

        return Handle { ((uint32_t)Generations[index] << HANDLE_INDEX_BITS) | index };
    }

    T* Get(Handle handle)
    {
        if (handle == Handle::INVALID) {
            return nullptr;
        }

        uint32_t index = handle.Value & HANDLE_INDEX_MASK;
        uint32_t generation = handle.Value >> HANDLE_INDEX_BITS;

        if (index >= Used || !Alive[index] || Generations[index] != generation) {
            return NULL;
        }

        return &Items[index];
    }

    bool Free(Handle handle)
    {
        T* slot = Get(handle);
        if (slot == NULL) {
            return false;
        }

        if (Destroy) {
            Destroy(handle, slot);
        }

        FreeIndex(handle.Value & HANDLE_INDEX_MASK);

        return true;
    }

    template<typename F>
    void ForEach(F func)
    {
        for (uint32_t i = 0; i < Used; ++i)
        {
            Handle handle{ ((uint32_t)Generations[i] << HANDLE_INDEX_BITS) | i };
            if (Alive[i]) {
                func(handle, &Items[i]);
            }
        }
    }

private:
    void FreeIndex(uint32_t index)
    {
        Alive[index] = false;
        --NumAlive;

        if (++Generations[index] == 0) {
            Generations[index] = 1;
        }

        NextFree[index] = FreeHead;
        FreeHead = index;
    }
};

#endif // PJD_COMMON_HANDLE_POOL_H