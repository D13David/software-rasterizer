#ifndef PJD_COMMON_COMMON_H
#define PJD_COMMON_COMMON_H

#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <assert.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>

#ifndef PJD_PROFILING_BUILD
#   define PJD_USE_RENDER_STATS 1
#   define PJD_DEBUG_VIEW_ENABLED 1
#endif

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include "common/atomic_types.h"

#if defined(_MSC_VER)
#   define PJD_INLINE      __forceinline
#   define PJD_ALIGN(x)    __declspec(align(x))
#elif defined(__clang__) || defined(__GNUC__)
#   define PJD_INLINE      inline __attribute__((always_inline))
#   define PJD_ALIGN(x)    __attribute__((aligned(x)))
#else
#   error "Compiler not supported"
#endif

#define PJD_THREAD_LOCAL thread_local

#define CONCAT_(a, b) a##b
#define CONCAT(a, b) CONCAT_(a, b)

#define CHECKED(expr) do {  \
        if (!(expr)) {      \
            assert(false && "FAILED: " #expr); \
        }                   \
    } while(0)

template<typename F>
struct Scoped { F f; ~Scoped() { f(); } };

template<typename F>
Scoped<F> makeScoped(F f) {
    return { f };
}

PJD_INLINE const char* Format(const char* fmt, ...)
{
    PJD_THREAD_LOCAL char buffer[8192];
    va_list args;
    va_start(args, fmt);
    vsprintf_s(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    return buffer;
}

#define Trace(fmt, ...) OutputDebugStringA(Format(fmt, __VA_ARGS__))

template<typename T>
PJD_INLINE void Swap(T& a, T& b) noexcept
{
    if constexpr (std::is_trivially_copyable_v<T>)
    {
        T tmp = a;
        a = b;
        b = tmp;
    }
    else
    {
        T tmp = std::move(a);
        a = std::move(b);
        b = std::move(tmp);
    }
}

template<class T, size_t N>
PJD_INLINE constexpr auto ArraySize(T(&arr)[N]) noexcept {
    return N;
}

#define PJD_ARRAY_SIZE(arr) ArraySize(arr)

#define PJD_MACRO_GET(_1, _2, _3, _4, _5, NAME, ...) NAME

#define PJD_MACRO_DISPATCH(macro, ...) \
    PJD_MACRO_GET(__VA_ARGS__, macro##_5, macro##_4, macro##_3, macro##_2, macro##_1)(__VA_ARGS__)

#define PJD_DEFINE_FLAGS(Enum) \
    constexpr Enum operator|(Enum a, Enum b) noexcept { using T = std::underlying_type_t<Enum>; return static_cast<Enum>(static_cast<T>(a) | static_cast<T>(b)); } \
    constexpr Enum operator&(Enum a, Enum b) noexcept { using T = std::underlying_type_t<Enum>; return static_cast<Enum>(static_cast<T>(a) & static_cast<T>(b)); } \
    constexpr Enum operator^(Enum a, Enum b) noexcept { using T = std::underlying_type_t<Enum>; return static_cast<Enum>(static_cast<T>(a) ^ static_cast<T>(b)); } \
    constexpr Enum operator~(Enum a) noexcept { using T = std::underlying_type_t<Enum>; return static_cast<Enum>(~static_cast<T>(a)); } \
    constexpr Enum& operator|=(Enum& a, Enum b) noexcept { return a = a | b; } \
    constexpr Enum& operator&=(Enum& a, Enum b) noexcept { return a = a & b; } \
    constexpr Enum& operator^=(Enum& a, Enum b) noexcept { return a = a ^ b; }

#endif // PJD_COMMON_COMMON_H