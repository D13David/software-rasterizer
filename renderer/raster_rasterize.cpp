#include "renderer/raster.h"
#include "common/profile.h"
#include "common/thread_pool.h"
#include "common/parallel_for.h"
#include "renderer/raster2d.h"
#include "renderer/raster_internal.h"
#include "renderer/export_buffer.h"
#include "renderer/render_stats.h"

#define I(idx, attr) interpolants[idx].attr

typedef enum TileCoverage : uint8_t
{
    TilePartialCoverage = 0,
    TileFullCoverage    = 1,
    TileNoCoverage      = 2,
} TileCoverage;

#if DEBUG_TILE_CLASSIFICATION
uint8_t* Coverage;
static void ResetCoverageBuffer()
{
    int numElements = TILE_COUNT_X * TILE_COUNT_Y;
    if (!Coverage) {
        Coverage = (uint8_t*)malloc(numElements * sizeof(uint8_t));
        assert(Coverage != NULL);
    }
    for (int i = 0; i < numElements; ++i) {
        Coverage[i] = 3;
    }
}
static void TouchTile(int tileIndex, TileCoverage coverage)
{
    if (!Coverage) {
        return;
    }

    if (coverage < Coverage[tileIndex]) {
        Coverage[tileIndex] = coverage;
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
        switch (Coverage[tileIndex])
        {
        case TilePartialCoverage: color = COLOR(0, 1, 0); break;
        case TileFullCoverage: color = COLOR(0, 0, 1); break;
        }
        FillTileWithColor(tileMinX, tileMinY, tileMaxX, tileMaxY, color);
    }

    ResetCoverageBuffer();
}
#endif

#if DEBUG_SCREENSPACE_DERIVATIVES
static rgba8 DebugViewScreenSpaceDerivatives(float dudx, float dudy, float dvdx, float dvdy)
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

static rgba8 DebugViewMipLevel(float mipLevel)
{
    vec3 mipDebugColor;
    int firstMipLevel = (int)mipLevel;
    Vec3Lerp(MipDebugColors[firstMipLevel + 0], MipDebugColors[firstMipLevel + 1], mipLevel - firstMipLevel, mipDebugColor);
    return COLOR(mipDebugColor[0], mipDebugColor[1], mipDebugColor[2]);
}
#endif

static TileCoverage ClassifyTile(int tileMinX, int tileMinY, int tileMaxX, int tileMaxY, const int edges[3][3])
{
    int allInside = 1;
    int allOutside = 0;

#define TEST_EDGE(index) do {                           \
        int A = edges[index][0];                        \
        int B = edges[index][1];                        \
        int C = edges[index][2];                        \
                                                        \
        int e0 = A * tileMinX + B * tileMinY + C;       \
        int e1 = A * tileMaxX + B * tileMinY + C;       \
        int e2 = A * tileMinX + B * tileMaxY + C;       \
        int e3 = A * tileMaxX + B * tileMaxY + C;       \
                                                        \
        allInside &= min(e0, min3(e1, e2, e3)) >= 0;    \
        allOutside |= max(e0, max3(e1, e2, e3)) < 0;    \
    } while(0)

    TEST_EDGE(0);
    TEST_EDGE(1);
    TEST_EDGE(2);

    assert(!(allOutside && allInside));

    return (TileCoverage)((allOutside << 1) | allInside);
}

static PJD_INLINE rgba8 ShadePixel(const DrawCallState* state, float mipLevel, const Interpolants* interp, bool* discard DEBUG_VIEW_ONLY_ARG(DebugParams params))
{
#if PJD_DEBUG_VIEW_ENABLED
    switch (Ctx.DebugMode)
    {
#if DEBUG_MIP_LEVELS
    case DebugMode::FACE_MIP_MAP_LEVEL: return DebugViewMipLevel(mipLevel);
#endif

#if DEBUG_SCREENSPACE_DERIVATIVES
    case DebugMode::FACE_DERIVATIVES: return DebugViewScreenSpaceDerivatives(params.dudx, params.dudy, params.dvdx, params.dvdy);
#endif 
    default:
        break;
    }
#endif

    return state->PixelShader(mipLevel, interp, discard);
}

static PJD_INLINE void ShadeQuad(const DrawCallState* state, int tileCoverageMask, const int writeIndex[4], float mipLevel, const Interpolants interpolants[4] DEBUG_VIEW_ONLY_ARG(DebugParams params), int bufferOffset = 0)
{
    float* depthBuffer = (float*)Ctx.Out.DB;

    for (int i = 0; i < 4; ++i)
    {
        if (!(tileCoverageMask & (1 << i))) {
            continue;
        }

        bool discard = false;
        rgba8 color = ShadePixel(state, mipLevel, &interpolants[i], &discard DEBUG_VIEW_ONLY_ARG(params));
        if (!discard) 
        {
            if (state->DepthWriteEnabled) {
                depthBuffer[writeIndex[i]] = I(i, z);
            }
            WriteFramebufferDirect(writeIndex[i], color);
        }
    }
}

template<bool fullyCovered>
static void RasterizeQuadLinearEdgeIncrement(const DrawCallState* state, const TriSetup* setup, const ExportAttributes* v0, const ExportAttributes* v1, const ExportAttributes* v2, vec4i bounds, int tileIndex)
{
    const int A12 = setup->Edges[0][0] * SUBPIXEL_SCALE, B12 = setup->Edges[0][1] * SUBPIXEL_SCALE;
    const int A20 = setup->Edges[1][0] * SUBPIXEL_SCALE, B20 = setup->Edges[1][1] * SUBPIXEL_SCALE;
    const int A01 = setup->Edges[2][0] * SUBPIXEL_SCALE, B01 = setup->Edges[2][1] * SUBPIXEL_SCALE;

    // (minx+0.5, miny+0.5)
    int startX = (bounds[0] << SUBPIXEL_BITS) + (SUBPIXEL_SCALE >> 1);
    int startY = (bounds[1] << SUBPIXEL_BITS) + (SUBPIXEL_SCALE >> 1);

    int cy0 = EvalEdge(setup->Edges[0], startX, startY) + setup->Bias[0];
    int cy1 = EvalEdge(setup->Edges[1], startX, startY) + setup->Bias[1];
    int cy2 = EvalEdge(setup->Edges[2], startX, startY) + setup->Bias[2];

    int tileOffset = tileIndex * (TILE_WIDTH * TILE_HEIGHT);
    int tileMinX = (tileIndex % TILE_COUNT_X) * TILE_WIDTH;
    int tileMinY = (tileIndex / TILE_COUNT_X) * TILE_HEIGHT;

    const float invArea = setup->InvArea;

    const float* depthBuffer = (const float*)Ctx.Out.DB;

#if PJD_USE_RENDER_STATS
    int quadsDepthRejected = 0;
    int quadsShaded = 0;
#endif // PJD_USE_RENDER_STATS

    for (int y = bounds[1]; y < bounds[3]; y += 2)
    {
        int cx0Row = cy0;
        int cx1Row = cy1;
        int cx2Row = cy2;

        for (int x = bounds[0]; x < bounds[2]; x += 2, cx0Row += 2 * A12, cx1Row += 2 * A20, cx2Row += 2 * A01)
        {
            Interpolants interpolants[4];

            const int cx[4][3] =
            {
                { cx0Row,             cx1Row,             cx2Row             },
                { cx0Row + A12,       cx1Row + A20,       cx2Row + A01       },
                { cx0Row + B12,       cx1Row + B20,       cx2Row + B01       },
                { cx0Row + A12 + B12, cx1Row + A20 + B20, cx2Row + A01 + B01 }
            };

            int tileCoverageMask = 0xf;
            if constexpr (!fullyCovered)
            {
                tileCoverageMask = 0;
                for (int i = 0; i < 4; ++i) {
                    tileCoverageMask |= ((cx[i][0] | cx[i][1] | cx[i][2]) >= 0) << i;
                }
                if (tileCoverageMask == 0) {
                    continue;
                }
            }
#if ENABLE_CHECKERBOARD_RENDERING
            tileCoverageMask &= (FrameRect & 1) ? 0b0110 : 0b1001;
#endif // ENABLE_CHECKERBOARD_RENDERING

#if ENABLE_TILED_FRAMEBUFFER_LAYOUT
            const int quadIndex = tileOffset + CoordToTileIndex[y - tileMinY][x - tileMinX];
#endif // ENABLE_TILED_FRAMEBUFFER_LAYOUT

            float w[4][3];
            int index[4];
            for (int i = 0; i < 4; ++i)
            {
                w[i][0] = cx[i][0] * invArea;
                w[i][1] = cx[i][1] * invArea;
                w[i][2] = cx[i][2] * invArea;

                I(i,px) = x + (i & 1);
                I(i,py) = y + (i >> 1);

                I(i,z)      = (w[i][0] * v0->Z + w[i][1] * v1->Z + w[i][2] * v2->Z);

#if ENABLE_TILED_FRAMEBUFFER_LAYOUT
                index[i] = quadIndex + i;
#else
                index[i] = I(i, py) * PJD_FB_WIDTH + I(i, px);
#endif
                const bool tileCovered = (tileCoverageMask & (1 << i));
                if (tileCovered && !(I(i, z) < depthBuffer[index[i]])) {
                    tileCoverageMask &= ~(1 << i);
                }
            }

            if (tileCoverageMask == 0)
            {
#if PJD_USE_RENDER_STATS
                ++quadsDepthRejected;
#endif
                continue;
            }

            for (int i = 0; i < 4; ++i)
            {
                const float w0 = w[i][0];
                const float w1 = w[i][1];
                const float w2 = w[i][2];

                float depth = 1.0f / (w0 * v0->InvW + w1 * v1->InvW + w2 * v2->InvW);
                I(i,u)      = (w0 * v0->UOverW + w1 * v1->UOverW + w2 * v2->UOverW) * depth;
                I(i,v)      = (w0 * v0->VOverW + w1 * v1->VOverW + w2 * v2->VOverW) * depth;

                I(i, nx)    = (w0 * v0->Normal[0] + w1 * v1->Normal[0] + w2 * v2->Normal[0]);
                I(i, ny)    = (w0 * v0->Normal[1] + w1 * v1->Normal[1] + w2 * v2->Normal[1]);
                I(i, nz)    = (w0 * v0->Normal[2] + w1 * v1->Normal[2] + w2 * v2->Normal[2]);

                I(i, r)     = (w0 * v0->Color[0] + w1 * v1->Color[0] + w2 * v2->Color[0]);
                I(i, g)     = (w0 * v0->Color[1] + w1 * v1->Color[1] + w2 * v2->Color[1]);
                I(i, b)     = (w0 * v0->Color[2] + w1 * v1->Color[2] + w2 * v2->Color[2]);
            }

            // calculate u/v derivatives and mip-level
            float dudx = ((I(1,u) + I(3,u)) - (I(0,u) + I(2,u))) * 0.5f;
            float dudy = ((I(2,u) + I(3,u)) - (I(0,u) + I(1,u))) * 0.5f;
            float dvdx = ((I(1,v) + I(3,v)) - (I(0,v) + I(2,v))) * 0.5f;
            float dvdy = ((I(2,v) + I(3,v)) - (I(0,v) + I(1,v))) * 0.5f;

            const float tw2 = state->Texture.Width * state->Texture.Width;
            const float th2 = state->Texture.Height * state->Texture.Height;

            float dudx2 = dudx * dudx * tw2;
            float dudy2 = dudy * dudy * tw2;
            float dvdx2 = dvdx * dvdx * th2;
            float dvdy2 = dvdy * dvdy * th2;

            float rho2 = max(dudx2 + dvdx2, dudy2 + dvdy2);
            float mipLevel = 0.5f * Log2Fast(rho2);
            mipLevel = Clamp(mipLevel, 0.0f, (float)state->Texture.MipLevels - 1);

#if PJD_DEBUG_VIEW_ENABLED
            DebugParams debugParams = { dudx, dudy, dvdx, dvdy };
#endif

#if PJD_USE_RENDER_STATS
            ++quadsShaded;
#endif

            ShadeQuad(state, tileCoverageMask, index, mipLevel, interpolants DEBUG_VIEW_ONLY_ARG(debugParams), tileOffset);
        }

        cy0 += 2 * B12;
        cy1 += 2 * B20;
        cy2 += 2 * B01;
    }

    RENDER_STATS_ADD(QuadsDepthRejected, quadsDepthRejected);
    RENDER_STATS_ADD(QuadsShaded, quadsShaded);
}

static void DrawTriangle(const ExportTriangle* triangle, const DrawCallState* state, int tileIndex)
{
    const TriSetup* setup = &triangle->Setup;
    const ExportAttributes* vertices = triangle->Vertex;

    // clamp bounds to screen tile
    int tileMinX = (tileIndex % TILE_COUNT_X) * TILE_WIDTH;
    int tileMinY = (tileIndex / TILE_COUNT_X) * TILE_HEIGHT;
    int tileMaxX = tileMinX + TILE_WIDTH;
    int tileMaxY = tileMinY + TILE_HEIGHT;

    TileCoverage coverage = ClassifyTile(tileMinX << SUBPIXEL_BITS, tileMinY << SUBPIXEL_BITS, tileMaxX << SUBPIXEL_BITS, tileMaxY << SUBPIXEL_BITS, setup->Edges);

#if DEBUG_TILE_CLASSIFICATION
    TouchTile(tileIndex, coverage);
#endif

    if (coverage == TileNoCoverage)
    {
        RENDER_STATS_ADD(TilesCulled, 1);
        return;
    }

    vec4i bounds;
    bounds[0] = max((int)setup->MinX, tileMinX);
    bounds[1] = max((int)setup->MinY, tileMinY);
    bounds[2] = min((int)setup->MaxX, tileMaxX);
    bounds[3] = min((int)setup->MaxY, tileMaxY);

    if (coverage == TileFullCoverage)
    {
        RENDER_STATS_ADD(TilesFull, 1);
        RasterizeQuadLinearEdgeIncrement<true>(state, setup, &vertices[0], &vertices[1], &vertices[2], bounds, tileIndex);
    }
    else
    {
        RENDER_STATS_ADD(TilesPartial, 1);
        RasterizeQuadLinearEdgeIncrement<false>(state, setup, &vertices[0], &vertices[1], &vertices[2], bounds, tileIndex);
    }
}

static void RunRasterizeTriangles_(size_t id, int tileIndexStart, int tileIndexEnd, void* context)
{
    const Range* range = (const Range*)context;
    const DrawCallState* state = NULL;

    for (int i = tileIndexStart; i < tileIndexEnd; ++i)
    {
        ScreenTile* tile = &TileBins[i];
        const int count = tile->NumTriangles.load(std::memory_order_relaxed);

        for (int j = 0; j < count; ++j)
        {
            const ExportTriangle* triangle = (const ExportTriangle*)range->Ptr + tile->BinnedTriangles[j];

            const DrawCallState* triangleState = &DrawStates[triangle->DrawIndex];
            if (triangleState != state)
            {
                state = triangleState;
                CurrentDrawState = triangleState;
            }

            DrawTriangle(triangle, state, i);
        }
    }
}

void RunRasterizeTriangles(bool parallelize, const Range* range)
{
    PROFILE_AUTO("Rasterize");
    const int numTiles = TILE_COUNT_X * TILE_COUNT_Y;
    if (parallelize) ParallelFor(ThreadPool, 0, numTiles, THREAD_GROUP_SIZE_RASTERIZE, &RunRasterizeTriangles_, true, (void*)range);
    else RunRasterizeTriangles_(0, 0, numTiles, (void*)range);
}