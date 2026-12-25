option(PJD_ENABLE_AVX2
    "Enable AVX2 instruction set"
    OFF
)

option(PJD_PROFILING_ENABLED
    "Enable profiling instrumentation in Debug and Profile configurations"
    OFF
)

add_library(pjd_compiler_options INTERFACE)

if(MSVC)

    target_compile_options(pjd_compiler_options INTERFACE
        /W3
        /permissive-

        $<$<BOOL:${PJD_ENABLE_AVX2}>:/arch:AVX2>

        # Debug
        $<$<CONFIG:Debug>:/Od>
        $<$<CONFIG:Debug>:/RTC1>

        # Profile
        $<$<CONFIG:Profile>:/O2>
        $<$<CONFIG:Profile>:/Ob2>
        $<$<CONFIG:Profile>:/Zi>
        $<$<CONFIG:Profile>:/Gy>
        $<$<CONFIG:Profile>:/Oi>

        # Release
        $<$<CONFIG:Release>:/O2>
        $<$<CONFIG:Release>:/Ob2>
        $<$<CONFIG:Release>:/Zi>
        $<$<CONFIG:Release>:/Gy>
        $<$<CONFIG:Release>:/Oi>
    )

    target_compile_definitions(pjd_compiler_options INTERFACE
        UNICODE
        _UNICODE
        _CRT_SECURE_NO_WARNINGS

        $<$<CONFIG:Profile>:NDEBUG>
        $<$<CONFIG:Profile>:PJD_PROFILING_BUILD>

        $<$<CONFIG:Release>:NDEBUG>

        # profiling enabled
        $<$<AND:$<BOOL:${PJD_PROFILING_ENABLED}>,$<OR:$<CONFIG:Debug>,$<CONFIG:Profile>>>:PJD_PROFILING_ENABLED>
    )

endif()
