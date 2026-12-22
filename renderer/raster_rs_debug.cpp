#include "renderer/raster_internal.h"

#if DEBUG_TILE_CLASSIFICATION
static uint8_t Coverage[MAX_TILES];
static void ResetCoverageBuffer()
{
    int numElements = TILE_COUNT_X * TILE_COUNT_Y;
    
    for (int i = 0; i < numElements; ++i) {
        Coverage[i] = 3;
    }
}
static void FillTileWithColor(int tileMinX, int tileMinY, int tileMaxX, int tileMaxY, rgba8 color)
{
    for (int y = tileMinY; y <= tileMaxY; ++y)
    {
        for (int x = tileMinX; x <= tileMaxX; ++x)
        {
            DrawPixel(x, y, color);
        }
    }
}

void TouchTile(int tileIndex, TileCoverage coverage)
{
    if ((uint8_t)coverage < Coverage[tileIndex]) {
        Coverage[tileIndex] = (uint8_t)coverage;
    }
}

void DebugViewTileCoverage()
{
    if (!Coverage) 
    {
        ResetCoverageBuffer();
        return;
    }

    for (int tileIndex = 0; tileIndex < TILE_COUNT_X*TILE_COUNT_Y; ++tileIndex)
    {
        int tileOffset = tileIndex * (TILE_WIDTH * TILE_HEIGHT);
        int tileMinX = (tileIndex % TILE_COUNT_X) * TILE_WIDTH;
        int tileMinY = (tileIndex / TILE_COUNT_X) * TILE_HEIGHT;
        int tileMaxX = min(tileMinX + TILE_WIDTH - 1, PJD_FB_WIDTH - 1);
        int tileMaxY = min(tileMinY + TILE_HEIGHT - 1, PJD_FB_HEIGHT - 1);

        if (Coverage[tileIndex] == 3) {
            continue;
        }

        rgba8 color = COLOR(1, 0, 0);
        switch ((TileCoverage)Coverage[tileIndex])
        {
        case TileCoverage::TILE_PARTIAL_COVERAGE: color = COLOR(0, 1, 0); break;
        case TileCoverage::TILE_FULL_COVERAGE: color = COLOR(0, 0, 1); break;
        }
        FillTileWithColor(tileMinX, tileMinY, tileMaxX, tileMaxY, color);
    }

    ResetCoverageBuffer();
}
#endif

#if DEBUG_SCREENSPACE_DERIVATIVES
rgba8 DebugViewScreenSpaceDerivatives(float dudx, float dudy, float dvdx, float dvdy)
{
    const float maxDeriv = 1.0f / 0.05f;
    float magU = sqrt(dudx * dudx + dudy * dudy);
    float magV = sqrt(dvdx * dvdx + dvdy * dvdy);
    float r = min(magU * maxDeriv, 1.0f);
    float g = min(magV * maxDeriv, 1.0f);
    return COLOR(r, g, 0.0f);
}
#endif

#if DEBUG_MIP_LEVELS
static const vec3 MipDebugColors[15] =
{
    {1.0f, 0.0f, 0.0f},     // red
    {0.0f, 1.0f, 0.0f},     // green
    {0.0f, 0.0f, 1.0f},     // blue
    {1.0f, 1.0f, 0.0f},     // yellow
    {1.0f, 0.0f, 1.0f},     // magenta
    {0.0f, 1.0f, 1.0f},     // cyan
    {1.0f, 0.5f, 0.0f},     // orange
    {0.5f, 0.0f, 1.0f},     // purple
    {0.0f, 0.5f, 1.0f},     // sky blue
    {0.5f, 1.0f, 0.0f},     // lime
    {1.0f, 0.0f, 0.5f},     // pink
    {0.0f, 0.5f, 0.0f},     // dark green
    {0.5f, 0.25f, 0.0f},    // brown
    {0.25f, 0.25f, 0.25f},  // gray
    {1.0f, 1.0f, 1.0f}      // white
};

rgba8 DebugViewMipLevel(float mipLevel)
{
    vec3 mipDebugColor;
    int firstMipLevel = (int)mipLevel;
    Vec3Lerp(MipDebugColors[firstMipLevel + 0], MipDebugColors[firstMipLevel + 1], mipLevel - firstMipLevel, mipDebugColor);
    return COLOR(mipDebugColor[0], mipDebugColor[1], mipDebugColor[2]);
}
#endif