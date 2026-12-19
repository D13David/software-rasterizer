#ifndef PJD_COMMON_PROFILE_H
#define PJD_COMMON_PROFILE_H

#include "common/common.h"

#if defined(DECLARE_INTERFACE)
#undef DECLARE_INTERFACE
#endif // DECLARE_INTERFACE

#if PJD_PROFILING_ENABLED
#define DECLARE_INTERFACE(function) function
#else
#define DECLARE_INTERFACE(function) static PJD_INLINE function {}
#endif

struct CommandList;

DECLARE_INTERFACE(void ProfilerInitialize());
DECLARE_INTERFACE(void ProfilerReset());
DECLARE_INTERFACE(void ProfilerDrawStats(CommandList* commandList, int posX, int posY, int width));
DECLARE_INTERFACE(size_t ProfileRegisterNode(const char* name));
DECLARE_INTERFACE(void ProfileStackPushId(size_t id));
DECLARE_INTERFACE(void ProfileStackPop());
DECLARE_INTERFACE(void ProfilerGetNodeName());

#if PJD_PROFILING_ENABLED
#define PROFILE_AUTO(name) \
    static size_t CONCAT(_ProfileId, __LINE__) = (size_t)-1; \
    if (CONCAT(_ProfileId, __LINE__) == (size_t)-1) \
        CONCAT(_ProfileId, __LINE__) = ProfileRegisterNode(name); \
    ProfileStackPushId(CONCAT(_ProfileId, __LINE__)); \
    auto CONCAT(_profile_guard_, __LINE__) = Scoped([](){ ProfileStackPop(); })

#define PROFILE_START(name) \
    static int CONCAT(_ProfileId, __LINE__) = -1; \
    if (CONCAT(_ProfileId, __LINE__) == -1) \
        CONCAT(_ProfileId, __LINE__) = ProfileRegisterNode(name); \
    ProfileStackPushId(CONCAT(_ProfileId, __LINE__))

#define PROFILE_END() ProfileStackPop()
#else
#define PROFILE_AUTO(name)
#define PROFILE_START(name)
#define PROFILE_END()
#endif // PJD_PROFILING_ENABLED

#endif // PJD_PROFILE_H