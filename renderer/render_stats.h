#ifndef PJD_RENDERER_RENDER_STATS_H
#define PJD_RENDERER_RENDER_STATS_H

#include "common/common.h"

struct RenderStats
{
    PJD_ALIGN(16) AtomicInt TrianglesClipped;
    PJD_ALIGN(16) AtomicInt TrianglesCulled;
    PJD_ALIGN(16) AtomicInt ZeroAreaTris;
    PJD_ALIGN(16) AtomicInt TrianglesRendered;
    PJD_ALIGN(16) AtomicInt TilesHiZCulled;
    PJD_ALIGN(16) AtomicInt BlocksHiZCulled;
    PJD_ALIGN(16) AtomicInt TilesCulled;
    PJD_ALIGN(16) AtomicInt TilesFull;
    PJD_ALIGN(16) AtomicInt TilesPartial;
    PJD_ALIGN(16) AtomicInt QuadsDepthRejected;
    PJD_ALIGN(16) AtomicInt QuadsShaded;
};

extern RenderStats Stats;

#if PJD_USE_RENDER_STATS
#   define RENDER_STATS_ADD(name, value) do { std::atomic_fetch_add_explicit(&Stats.name, (value), std::memory_order_relaxed); } while(0)
#   define RENDER_STATS_ONLY(code) code
#   define RENDER_STATS_ONLY_ARG(...) ,__VA_ARGS__
#else
#   define RENDER_STATS_ADD(name, value)
#   define RENDER_STATS_ONLY(code)
#   define RENDER_STATS_ONLY_ARG(...)
#endif

#if PJD_USE_RENDER_STATS
void RenderStatsPublish();
void RenderStatsDraw(struct CommandList* commandList, int posX, int posY, int width);
#endif // PJD_USE_RENDER_STATS

#endif // PJD_RENDERER_RENDER_STATS_H