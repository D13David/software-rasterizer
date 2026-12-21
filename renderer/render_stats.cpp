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
    F(BlocksHiZCulled, "Blocks (Hi-Z Culled)")              \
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
#define F(name, label) Published.name = Stats.name.exchange(0, std::memory_order_relaxed);
    RENDER_STAT_FIELDS(F)
#undef F
    ReleaseSRWLockExclusive(&PublishedLock);
}

void RenderStatsDraw(CommandList* commandList, int posX, int posY, int width)
{
    AcquireSRWLockExclusive(&PublishedLock);
    const auto stats = Published;
    ReleaseSRWLockExclusive(&PublishedLock);

    int numFields = 0;
#define F(name, label) numFields++;
        RENDER_STAT_FIELDS(F)
#undef F

    int offsetY = HudPanel(commandList, posX, posY, width, HudPanelHeight(numFields * HUD_LINE_HEIGHT), "RENDER STATS");
    const int textX = posX + HUD_PADDING;
    const int valueRight = posX + width - HUD_PADDING;

    const char* value;
#define F(name, label) \
    CmdWriteString(commandList, label, textX, offsetY, HUD_COLOR_LABEL); \
    value = Format("%d", stats.name); \
    CmdWriteString(commandList, value, valueRight - (int)strlen(value) * 8, offsetY, HUD_COLOR_TEXT); \
    offsetY += HUD_LINE_HEIGHT;
    RENDER_STAT_FIELDS(F)
#undef F
}

#endif // PJD_USE_RENDER_STATS