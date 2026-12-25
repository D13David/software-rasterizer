
cmake_minimum_required(VERSION 3.25)

# --------------------------------------------------
# Project
# --------------------------------------------------

set(CMAKE_CONFIGURATION_TYPES "Debug;Profile;Release"
    CACHE STRING "Available configurations" FORCE
)

set(CMAKE_SUPPRESS_REGENERATION ON)

project(pjd_engine LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "pjd_engine currently supports Windows only")
endif()

# --------------------------------------------------
# C++ Standard
# --------------------------------------------------

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# --------------------------------------------------
# Build Options
# --------------------------------------------------

option(PJD_ENABLE_AVX2 "Enable AVX2 optimizations" ON)

# --------------------------------------------------
# Compiler Configuration
# --------------------------------------------------

include(cmake/CompilerOptions.cmake)

# --------------------------------------------------
# Engine Source
# --------------------------------------------------

file(GLOB_RECURSE ENGINE_SOURCES CONFIGURE_DEPENDS
    common/*.cpp
    math/*.cpp
    renderer/*.cpp
    test_scenes/*.cpp
)

file(GLOB_RECURSE ENGINE_HEADERS CONFIGURE_DEPENDS
    common/*.h common/*.hpp
    math/*.h math/*.hpp
    renderer/*.h renderer/*.hpp
    test_scenes/*.h test_scenes/*.hpp
)

add_library(pjd_engine STATIC
    ${ENGINE_SOURCES}
    ${ENGINE_HEADERS}
)

target_include_directories(pjd_engine PUBLIC
    ${PROJECT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/external
)

target_link_libraries(pjd_engine PRIVATE
    pjd_compiler_options
)

# Visual Studio filters
source_group(TREE ${PROJECT_SOURCE_DIR}
    FILES
        ${ENGINE_SOURCES}
        ${ENGINE_HEADERS}
)

# --------------------------------------------------
# Application
# --------------------------------------------------

add_executable(software_rasterizer WIN32
    main.cpp
    shared.h
)

target_include_directories(software_rasterizer PRIVATE
    ${PROJECT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/external
)

target_link_libraries(software_rasterizer PRIVATE
    pjd_engine
    pjd_compiler_options
)

# --------------------------------------------------
# Linker Options
# --------------------------------------------------

if(MSVC)

    target_link_options(software_rasterizer PRIVATE
        # Debug
        $<$<CONFIG:Debug>:/DEBUG:FULL>

        # Profile
        $<$<CONFIG:Profile>:/DEBUG:FULL>
        $<$<CONFIG:Profile>:/OPT:REF>
        $<$<CONFIG:Profile>:/OPT:ICF>
        $<$<CONFIG:Profile>:/INCREMENTAL:NO>

        # Release
        $<$<CONFIG:Release>:/DEBUG:FULL>
        $<$<CONFIG:Release>:/OPT:REF>
        $<$<CONFIG:Release>:/OPT:ICF>
        $<$<CONFIG:Release>:/INCREMENTAL:NO>
    )

endif()

# --------------------------------------------------
# Interprocedural Optimization (LTO)
# --------------------------------------------------

include(CheckIPOSupported)

check_ipo_supported(RESULT IPO_SUPPORTED)

if(IPO_SUPPORTED)
    set_property(TARGET pjd_engine PROPERTY
        INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE
    )
    
    set_property(TARGET software_rasterizer PROPERTY
        INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE
    )
endif()

# --------------------------------------------------
# Visual Studio
# --------------------------------------------------

set_target_properties(software_rasterizer PROPERTIES
    VS_DEBUGGER_WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
)

set_property(DIRECTORY ${PROJECT_SOURCE_DIR}
    PROPERTY VS_STARTUP_PROJECT software_rasterizer
)
