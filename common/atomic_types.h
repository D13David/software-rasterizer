#ifndef PJD_COMMON_ATOMIC_TYPES_H
#define PJD_COMMON_ATOMIC_TYPES_H

#include <atomic>

using AtomicBool   = std::atomic<bool>;
using AtomicChar   = std::atomic<char>;
using AtomicSChar  = std::atomic<signed char>;
using AtomicUChar  = std::atomic<unsigned char>;
using AtomicShort  = std::atomic<short>;
using AtomicUShort = std::atomic<unsigned short>;
using AtomicInt    = std::atomic<int>;
using AtomicUInt   = std::atomic<unsigned int>;
using AtomicLong   = std::atomic<long>;
using AtomicULong  = std::atomic<unsigned long>;
using AtomicSize   = std::atomic<size_t>;
using AtomicPtr    = std::atomic<void*>;
template<typename T>
using AtomicPtrT   = std::atomic<T*>;

using AtomicUInt32 = std::atomic<uint32_t>;
using AtomicInt32  = std::atomic<int32_t>;
using AtomicUInt64 = std::atomic<uint64_t>;
using AtomicInt64  = std::atomic<int64_t>;

#endif // PJD_COMMON_ATOMIC_TYPES_H