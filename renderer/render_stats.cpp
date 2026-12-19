#include "renderer/render_stats.h"
#include "renderer/raster.h"
#include "renderer/raster2d.h"
#include "renderer/commandlist.h"
#include "renderer/debughud.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#if PJD_USE_RENDER_STATS

RenderStats Stats;

#define RENDER_STAT_FIELDS(F)                               \
    F(TrianglesClipped, "Tris Clipped")                     \
    F(TrianglesCulled, "Tris Culled")                       \
    F(ZeroAreaTris, "Zero Area Tris")                       \
    F(TrianglesRendered, "Tris Rendered")                   \
    F(TilesHiZCulled, "Tiles (Hi-Z Culled)")                \
    F(TilesCulled, "Tiles (Culled)")                        \
    F(TilesFull, "Tiles (Full)")                            \
    F(TilesPartial, "Tiles (Partial)")                      \
    F(QuadsDepthRejected, "Quads (Depth Rejected)")         \
    F(QuadsShaded, "Quads (Shaded)")

static SRWLOCK PublishedLock = SRWLOCK_INIT;
static struct
{
#define F(name, label) int name;
    RENDER_STAT_FIELDS(F)
#undef F
} Published;

void RenderStatsPublish()
{
    AcquireSRWLockExclusive(&PublishedLock);
#define F(name, label) Published.QuadsDepthRejected = Stats.name.exchange(0, std::memory_order_relaxed);
    RENDER_STAT_FIELDS(F)
#undef F
    ReleaseSRWLockExclusive(&PublishedLock);
}

void RenderStatsDraw(CommandList* commandList, int posX, int posY, int width)
{
    AcquireSRWLockExclusive(&PublishedLock);
    const auto stats = Published;
    ReleaseSRWLockExclusive(&PublishedLock);

    int offsetY = posY;

#define F(name, label) CmdWriteString(commandList, Format(label ": %d", stats.name), posX, offsetY), offsetY += 10;
    RENDER_STAT_FIELDS(F)
#undef F
}

#endif // PJD_USE_RENDER_STATS