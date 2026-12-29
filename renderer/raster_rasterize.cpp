#include "renderer/raster.h"
#include "common/profile.h"
#include "common/thread_pool.h"
#include "common/parallel_for.h"
#include "renderer/raster2d_internal.h"
#include "renderer/raster_internal.h"
#include "renderer/export_buffer.h"
#include "renderer/render_stats.h"

#include <float.h>

#define I(idx, attr) interpolants[idx].attr

#define HIZ_EPSILON 1e-5f

struct RasterStats
{
    int TilesHiZCulled;
    int BlocksHiZCulled;
    int TilesFull;
    int TilesPartial;
    int QuadsDepthRejected;
    int QuadsShaded;
};

#if PJD_USE_RENDER_STATS
#   define RASTER_STATS_ADD(stats, name, value) ((stats)->name += (value))
#else
#   define RASTER_STATS_ADD(stats, name, value)
#endif

using RasterQuadFunction = void (*)(const DrawCallState*, const TriSetup*, const TriEdges*, const ExportAttributes*, const ExportTexcoord1*, vec4i, int, int, uint64_t[HIZ_BLOCKS_PER_TILE], RasterStats*);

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

    const rgba8 color = state->PixelShader(mipLevel, interp, state->Constants, discard);
    assert((!*discard || state->ShaderCanDiscard) && "pixel shader discards, but ShaderDesc::CanDiscard is not set to true");
    return color;
}

template<bool opaque>
static PJD_INLINE void ShadeQuad(const DrawCallState* state, int tileCoverageMask, int quadIndex, float mipLevel, const Interpolants interpolants[4] DEBUG_VIEW_ONLY_ARG(DebugParams params), int bufferOffset = 0)
{
    float* depthBuffer = (float*)Ctx.Target.Depth;
    rgba8* colorBuffer = (rgba8*)Ctx.Target.Color;

    if constexpr (opaque)
    {
        for (int i = 0; i < 4; ++i)
        {
            const int writeIndex = quadIndex + i;
            if (!(tileCoverageMask & (1 << i))) {
                continue;
            }

            bool discard = false;
            rgba8 color = ShadePixel(state, mipLevel, &interpolants[i], &discard DEBUG_VIEW_ONLY_ARG(params));
            if (!discard)
            {
                if (state->DepthStencil->DepthWriteEnabled) {
                    depthBuffer[writeIndex] = I(i, z);
                }
                WriteFramebufferDirect(writeIndex, color);
            }
        }
    }
    else
    {
        PJD_ALIGN(16) rgba8 colors[4] = {};
        for (int i = 0; i < 4; ++i)
        {
            const int writeIndex = quadIndex + i;
            if (!(tileCoverageMask & (1 << i))) {
                continue;
            }

            bool discard = false;
            colors[i] = ShadePixel(state, mipLevel, &interpolants[i], &discard DEBUG_VIEW_ONLY_ARG(params));
            if (discard) {
                tileCoverageMask &= ~(1 << i);
            }
        }

        if (tileCoverageMask == 0) {
            return;
        }

        const int written = state->OutputMerger->MergeQuad(state, I(0, px), I(0, py), tileCoverageMask, colors, &colorBuffer[quadIndex]);
        if (state->DepthStencil->DepthWriteEnabled)
        {
            for (int i = 0; i < 4; ++i)
            {
                if (written & (1 << i)) {
                    depthBuffer[quadIndex + i] = I(i, z);
                }
            }
        }
    }
}

static PJD_INLINE __m128 PlaneEval4(const AttrPlane& plane, __m128 dx, __m128 dy)
{
    return _mm_add_ps(_mm_set1_ps(plane.Value), _mm_add_ps(_mm_mul_ps(_mm_set1_ps(plane.Ddx), dx), _mm_mul_ps(_mm_set1_ps(plane.Ddy), dy)));
}

static_assert(offsetof(Interpolants, u) == offsetof(Interpolants, z) + 4 && offsetof(Interpolants, v) == offsetof(Interpolants, z) + 8
    && offsetof(Interpolants, nx) == offsetof(Interpolants, z) + 12, "quad raterizer stores z, u, v, nx with one 16 byte store");

static_assert(offsetof(Interpolants, nz) == offsetof(Interpolants, ny) + 4 && offsetof(Interpolants, r) == offsetof(Interpolants, ny) + 8
    && offsetof(Interpolants, g) == offsetof(Interpolants, ny) + 12, "quad raterizer stores ny, nz, r, g with one 16 byte store");

static_assert(offsetof(Interpolants, b) == offsetof(Interpolants, g) + 4 && offsetof(Interpolants, u1) == offsetof(Interpolants, g) + 8
    && offsetof(Interpolants, v1) == offsetof(Interpolants, g) + 12, "quad rasterizer stores r, g,u1, v1 with one 16 byte store");

static PJD_INLINE float PlaneOffsetX(const TriSetup* setup, int x)
{
    return (float)((x << SUBPIXEL_BITS) + (SUBPIXEL_SCALE >> 1) - setup->X[0]) * (1.0f / SUBPIXEL_SCALE);
}

static PJD_INLINE float PlaneOffsetY(const TriSetup* setup, int y)
{
    return (float)((y << SUBPIXEL_BITS) + (SUBPIXEL_SCALE >> 1) - setup->Y[0]) * (1.0f / SUBPIXEL_SCALE);
}

template<ComparisonFunc func>
static __forceinline __m128 DepthCompare(__m128 z, __m128 depth)
{
    if constexpr (func == ComparisonFunc::NEVER)
        return _mm_setzero_ps();

    else if constexpr (func == ComparisonFunc::LESS)
        return _mm_cmplt_ps(z, depth);

    else if constexpr (func == ComparisonFunc::EQUAL)
        return _mm_cmpeq_ps(z, depth);

    else if constexpr (func == ComparisonFunc::LESS_EQUAL)
        return _mm_cmple_ps(z, depth);

    else if constexpr (func == ComparisonFunc::GREATER)
        return _mm_cmpgt_ps(z, depth);

    else if constexpr (func == ComparisonFunc::NOT_EQUAL)
        return _mm_cmpneq_ps(z, depth);

    else if constexpr (func == ComparisonFunc::GREATER_EQUAL)
        return _mm_cmpge_ps(z, depth);

    else if constexpr (func == ComparisonFunc::ALWAYS)
        return _mm_castsi128_ps(_mm_set1_epi32(-1));

    else
        return _mm_setzero_ps();
}

template<bool fullyCovered, bool opaque, bool depthEnabled, ComparisonFunc depthFunc>
static void RasterizeQuadLinearEdgeIncrement(const DrawCallState* state, const TriSetup* setup, const TriEdges* edges, 
    const ExportAttributes* planes, const ExportTexcoord1* texcoord1, vec4i bounds, int tileIndex, int visibleBlocks, uint64_t outCoverage[HIZ_BLOCKS_PER_TILE], RasterStats* stats)
{
    const int A12 = edges->Edges[0][0] * SUBPIXEL_SCALE, B12 = edges->Edges[0][1] * SUBPIXEL_SCALE;
    const int A20 = edges->Edges[1][0] * SUBPIXEL_SCALE, B20 = edges->Edges[1][1] * SUBPIXEL_SCALE;
    const int A01 = edges->Edges[2][0] * SUBPIXEL_SCALE, B01 = edges->Edges[2][1] * SUBPIXEL_SCALE;

    // (minx+0.5, miny+0.5)
    int startX = (bounds[0] << SUBPIXEL_BITS) + (SUBPIXEL_SCALE >> 1);
    int startY = (bounds[1] << SUBPIXEL_BITS) + (SUBPIXEL_SCALE >> 1);

    int cy0 = EvalEdge(edges->Edges[0], startX, startY) + edges->Bias[0];
    int cy1 = EvalEdge(edges->Edges[1], startX, startY) + edges->Bias[1];
    int cy2 = EvalEdge(edges->Edges[2], startX, startY) + edges->Bias[2];

    int tileOffset = tileIndex * (TILE_WIDTH * TILE_HEIGHT);
    int tileMinX = (tileIndex % TILE_COUNT_X) * TILE_WIDTH;
    int tileMinY = (tileIndex / TILE_COUNT_X) * TILE_HEIGHT;

    const float zScale1 = (planes->Z[1] - planes->Z[0]) * setup->InvArea;
    const float zScale2 = (planes->Z[2] - planes->Z[0]) * setup->InvArea;
    const float zBase   = planes->Z[0] - (float)edges->Bias[1] * zScale1 - (float)edges->Bias[2] * zScale2;
    const float zDdx    = (float)A20 * zScale1 + (float)A01 * zScale2;
    const float zDdy    = (float)B20 * zScale1 + (float)B01 * zScale2;

    const float originX = PlaneOffsetX(setup, bounds[0]);
    const float originY = PlaneOffsetY(setup, bounds[1]);
    const AttrPlane pw = PlaneRebase(planes->InvW, originX, originY);
    const AttrPlane pu = PlaneRebase(planes->UOverW, originX, originY);
    const AttrPlane pv = PlaneRebase(planes->VOverW, originX, originY);

    AttrPlane pu1 = {}, pv1 = {};
    if (texcoord1)
    {
        pu1 = PlaneRebase(texcoord1->UOverW, originX, originY);
        pv1 = PlaneRebase(texcoord1->VOverW, originX, originY);
    }

    AttrPlane colorAndNormal[6];
    PlanesFromHalfVertexAttributes(setup, edges, &planes->ColorAndNormal, originX, originY, colorAndNormal);
    const AttrPlane pr = colorAndNormal[0];
    const AttrPlane pg = colorAndNormal[1];
    const AttrPlane pb = colorAndNormal[2];
    const AttrPlane pnx = colorAndNormal[3];
    const AttrPlane pny = colorAndNormal[4];
    const AttrPlane pnz = colorAndNormal[5];

    const TextureBinding& texture = state->Textures[0];
    const float tw2 = (float)(texture.View.Width * texture.View.Width);
    const float th2 = (float)(texture.View.Height * texture.View.Height);

    const float* depthBuffer = (const float*)Ctx.Target.Depth;

    const __m128i edgeStep0 = _mm_setr_epi32(0, A12, B12, A12 + B12);
    const __m128i edgeStep1 = _mm_setr_epi32(0, A20, B20, A20 + B20);
    const __m128i edgeStep2 = _mm_setr_epi32(0, A01, B01, A01 + B01);
    const __m128 zStepX = _mm_setr_ps(0.0f, zDdx, 0.0f, zDdx);
    const __m128 zStepY = _mm_setr_ps(0.0f, 0.0f, zDdy, zDdy);
    const __m128 laneX = _mm_setr_ps(0.0f, 1.0f, 0.0f, 1.0f);
    const __m128 laneY = _mm_setr_ps(0.0f, 0.0f, 1.0f, 1.0f);

#if PJD_USE_RENDER_STATS
    int quadsDepthRejected = 0;
    int quadsShaded = 0;
#endif // PJD_USE_RENDER_STATS

    for (int y = bounds[1]; y < bounds[3]; y += 2)
    {
        int cx0Row = cy0;
        int cx1Row = cy1;
        int cx2Row = cy2;

        const float qy = (float)(y - bounds[1]);

        const int blockRowShift = ((y - tileMinY) / HIZ_BLOCK_SIZE) * 2;
        const int rowBlocks = (visibleBlocks >> blockRowShift) & 3;

        for (int x = bounds[0]; x < bounds[2]; x += 2, cx0Row += 2 * A12, cx1Row += 2 * A20, cx2Row += 2 * A01)
        {
            const int blockColumn = (x - tileMinX) / HIZ_BLOCK_SIZE;
            if (!(rowBlocks & (1 << blockColumn))) {
                continue;
            }

            int tileCoverageMask = 0xf;
            if constexpr (!fullyCovered)
            {
                const __m128i e0 = _mm_add_epi32(_mm_set1_epi32(cx0Row), edgeStep0);
                const __m128i e1 = _mm_add_epi32(_mm_set1_epi32(cx1Row), edgeStep1);
                const __m128i e2 = _mm_add_epi32(_mm_set1_epi32(cx2Row), edgeStep2);
                tileCoverageMask = ~_mm_movemask_ps(_mm_castsi128_ps(_mm_or_si128(_mm_or_si128(e0, e1), e2))) & 0xf;

                if (tileCoverageMask == 0) {
                    continue;
                }
            }
#if ENABLE_CHECKERBOARD_RENDERING
            tileCoverageMask &= (FrameRect & 1) ? 0b0110 : 0b1001;
#endif // ENABLE_CHECKERBOARD_RENDERING

            const int quadIndex = tileOffset + CoordToTileIndex[y - tileMinY][x - tileMinX];

            const float qx = (float)(x - bounds[0]);

            const float zQuad = zBase + (float)cx1Row * zScale1 + (float)cx2Row * zScale2;
            const __m128 z = _mm_add_ps(_mm_add_ps(_mm_set1_ps(zQuad), zStepX), zStepY);

            if constexpr (depthEnabled)
            {
                if constexpr (depthFunc != ComparisonFunc::ALWAYS) 
                {
                    tileCoverageMask &= _mm_movemask_ps(DepthCompare<depthFunc>(z, _mm_load_ps(depthBuffer + quadIndex)));
                }

                if (tileCoverageMask == 0)
                {
#if PJD_USE_RENDER_STATS
                    ++quadsDepthRejected;
#endif
                    continue;
                }
            }

            if (state->DepthStencil->DepthWriteEnabled)
            {
                const int quadInBlock = (quadIndex - tileOffset) & (HIZ_BLOCK_PIXELS - 1);
                outCoverage[(blockRowShift >> 1) * 2 + blockColumn] |= (uint64_t)tileCoverageMask << quadInBlock;
            }

            const float centerX = qx + 0.5f;
            const float centerY = qy + 0.5f;
            const float centerW = 1.0f / PlaneEval(pw, centerX, centerY);
            const float centerU = PlaneEval(pu, centerX, centerY) * centerW;
            const float centerV = PlaneEval(pv, centerX, centerY) * centerW;

            // calculate u/v derivatives and mip-level
            float dudx = (pu.Ddx - centerU * pw.Ddx) * centerW;
            float dudy = (pu.Ddy - centerU * pw.Ddy) * centerW;
            float dvdx = (pv.Ddx - centerV * pw.Ddx) * centerW;
            float dvdy = (pv.Ddy - centerV * pw.Ddy) * centerW;

            float dudx2 = dudx * dudx * tw2;
            float dudy2 = dudy * dudy * tw2;
            float dvdx2 = dvdx * dvdx * th2;
            float dvdy2 = dvdy * dvdy * th2;

            float rho2 = max(dudx2 + dvdx2, dudy2 + dvdy2);
            float mipLevel = min(max(0.5f * Log2Fast(rho2) + texture.Sampler.MipLODBias, texture.LodMin), texture.LodMax);

            const __m128 dx = _mm_add_ps(_mm_set1_ps(qx), laneX);
            const __m128 dy = _mm_add_ps(_mm_set1_ps(qy), laneY);

            const __m128 w = _mm_div_ps(_mm_set1_ps(1.0f), PlaneEval4(pw, dx, dy));
            __m128 u = _mm_mul_ps(PlaneEval4(pu, dx, dy), w);
            __m128 v = _mm_mul_ps(PlaneEval4(pv, dx, dy), w);
            __m128 nx = PlaneEval4(pnx, dx, dy);
            __m128 ny = PlaneEval4(pny, dx, dy);
            __m128 nz = PlaneEval4(pnz, dx, dy);
            __m128 r = PlaneEval4(pr, dx, dy);
            __m128 g = PlaneEval4(pg, dx, dy);
            __m128 b = PlaneEval4(pb, dx, dy);

            __m128 u1 = _mm_setzero_ps();
            __m128 v1 = _mm_setzero_ps();
            if (texcoord1)
            {
                u1 = _mm_mul_ps(PlaneEval4(pu1, dx, dy), w);
                v1 = _mm_mul_ps(PlaneEval4(pv1, dx, dy), w);
            }

            __m128 zt = z;
            __m128 gt = g;
            _MM_TRANSPOSE4_PS(zt, u, v, nx);
            _MM_TRANSPOSE4_PS(ny, nz, r, g);
            _MM_TRANSPOSE4_PS(gt, b, u1, v1);

            Interpolants interpolants[4];
            _mm_storeu_ps(&interpolants[0].z, zt); _mm_storeu_ps(&interpolants[0].ny, ny); _mm_storeu_ps(&interpolants[0].g, gt);
            _mm_storeu_ps(&interpolants[1].z, u);  _mm_storeu_ps(&interpolants[1].ny, nz); _mm_storeu_ps(&interpolants[1].g, b);
            _mm_storeu_ps(&interpolants[2].z, v);  _mm_storeu_ps(&interpolants[2].ny, r);  _mm_storeu_ps(&interpolants[2].g, u1);
            _mm_storeu_ps(&interpolants[3].z, nx); _mm_storeu_ps(&interpolants[3].ny, g);  _mm_storeu_ps(&interpolants[3].g, v1);

            for (int i = 0; i < 4; ++i)
            {
                I(i, px) = (uint16_t)(x + (i & 1));
                I(i, py) = (uint16_t)(y + (i >> 1));
            }

#if PJD_DEBUG_VIEW_ENABLED
            DebugParams debugParams = { dudx, dudy, dvdx, dvdy };
#endif

#if PJD_USE_RENDER_STATS
            ++quadsShaded;
#endif

            ShadeQuad<opaque>(state, tileCoverageMask, quadIndex, mipLevel, interpolants DEBUG_VIEW_ONLY_ARG(debugParams), tileOffset);
        }

        cy0 += 2 * B12;
        cy1 += 2 * B20;
        cy2 += 2 * B01;
    }

    RASTER_STATS_ADD(stats, QuadsDepthRejected, quadsDepthRejected);
    RASTER_STATS_ADD(stats, QuadsShaded, quadsShaded);
}

static PJD_INLINE float BoundsZMin(const TriSetup* setup, const TriEdges* edges, const float z[3], const vec4i bounds)
{
    const double scale1 = ((double)z[1] - z[0]) * setup->InvArea;
    const double scale2 = ((double)z[2] - z[0]) * setup->InvArea;
    const int64_t cornerX[2] = { ((int64_t)bounds[0] << SUBPIXEL_BITS) + (SUBPIXEL_SCALE >> 1), ((int64_t)(bounds[2] - 1) << SUBPIXEL_BITS) + (SUBPIXEL_SCALE >> 1) };
    const int64_t cornerY[2] = { ((int64_t)bounds[1] << SUBPIXEL_BITS) + (SUBPIXEL_SCALE >> 1), ((int64_t)(bounds[3] - 1) << SUBPIXEL_BITS) + (SUBPIXEL_SCALE >> 1) };

    double result = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        const int64_t x = cornerX[i & 1], y = cornerY[i >> 1];
        const int64_t e1 = edges->Edges[1][0] * x + edges->Edges[1][1] * y + edges->Edges[1][2];
        const int64_t e2 = edges->Edges[2][0] * x + edges->Edges[2][1] * y + edges->Edges[2][2];
        const double cornerZ = z[0] + (double)e1 * scale1 + (double)e2 * scale2;
        result = (i == 0) ? cornerZ : min(result, cornerZ);
    }

    return (float)result;
}

static PJD_INLINE float BlockDepthMax(const float* depth)
{
#if defined(__AVX__)
    __m256 m0 = _mm256_max_ps(_mm256_load_ps(depth), _mm256_load_ps(depth + 8));
    __m256 m1 = _mm256_max_ps(_mm256_load_ps(depth + 16), _mm256_load_ps(depth + 24));
    __m256 m2 = _mm256_max_ps(_mm256_load_ps(depth + 32), _mm256_load_ps(depth + 40));
    __m256 m3 = _mm256_max_ps(_mm256_load_ps(depth + 48), _mm256_load_ps(depth + 56));
    
    m0 = _mm256_max_ps(_mm256_max_ps(m0, m1), _mm256_max_ps(m2, m3));

    __m128 r = _mm_max_ps(_mm256_castps256_ps128(m0), _mm256_extractf128_ps(m0, 1));

    r = _mm_max_ps(r, _mm_movehl_ps(r, r));
    r = _mm_max_ss(r, _mm_shuffle_ps(r, r, 1));

    return _mm_cvtss_f32(r);
#else
    float result = depth[0];
    for (int i = 1; i < HIZ_BLOCK_PIXELS; ++i) {
        result = max(result, depth[i]);
    }
    return result;
#endif
}

template<bool fullyCovered, bool opaque, bool depthEnabled>
static RasterQuadFunction SelectRasterQuadFunction(ComparisonFunc func)
{
    if constexpr (!depthEnabled) {
        return RasterizeQuadLinearEdgeIncrement<fullyCovered, opaque, false, ComparisonFunc::NONE>;
    }
    else
    {
        switch (func)
        {
        case ComparisonFunc::NONE: return RasterizeQuadLinearEdgeIncrement<fullyCovered, opaque, false, ComparisonFunc::NONE>;
        case ComparisonFunc::NEVER: return RasterizeQuadLinearEdgeIncrement<fullyCovered, opaque, true, ComparisonFunc::NEVER>;
        case ComparisonFunc::LESS: return RasterizeQuadLinearEdgeIncrement<fullyCovered, opaque, true, ComparisonFunc::LESS>;
        case ComparisonFunc::EQUAL: return RasterizeQuadLinearEdgeIncrement<fullyCovered, opaque, true, ComparisonFunc::EQUAL>;
        case ComparisonFunc::LESS_EQUAL: return RasterizeQuadLinearEdgeIncrement<fullyCovered, opaque, true, ComparisonFunc::LESS_EQUAL>;
        case ComparisonFunc::GREATER: return RasterizeQuadLinearEdgeIncrement<fullyCovered, opaque, true, ComparisonFunc::GREATER>;
        case ComparisonFunc::NOT_EQUAL: return RasterizeQuadLinearEdgeIncrement<fullyCovered, opaque, true, ComparisonFunc::NOT_EQUAL>;
        case ComparisonFunc::GREATER_EQUAL: return RasterizeQuadLinearEdgeIncrement<fullyCovered, opaque, true, ComparisonFunc::GREATER_EQUAL>;
        case ComparisonFunc::ALWAYS:return RasterizeQuadLinearEdgeIncrement<fullyCovered, opaque, true, ComparisonFunc::ALWAYS>;
        }

        return RasterizeQuadLinearEdgeIncrement<fullyCovered, opaque, true, ComparisonFunc::NEVER>;
    }
}

static RasterQuadFunction SelectRasterQuadFunction(bool fullyCovered, bool opaque, bool depthEnabled, ComparisonFunc depthFunc)
{
    if (fullyCovered)
    {
        if (opaque)
        {
            if (depthEnabled) return SelectRasterQuadFunction<true, true, true>(depthFunc);
            else return SelectRasterQuadFunction<true, true, false>(depthFunc);
        }
        else
        {
            if (depthEnabled) return SelectRasterQuadFunction<true, false, true>(depthFunc);
            else return SelectRasterQuadFunction<true, false, false>(depthFunc);
        }
    }
    else
    {
        if (opaque)
        {
            if (depthEnabled) return SelectRasterQuadFunction<false, true, true>(depthFunc);
            else return SelectRasterQuadFunction<false, true, false>(depthFunc);
        }
        else
        {
            if (depthEnabled) return SelectRasterQuadFunction<false, false, true>(depthFunc);
            else return SelectRasterQuadFunction<false, false, false>(depthFunc);
        }
    }
}

static void DrawTriangle(const ExportTriangle* triangle, const ExportTexcoord1* texcoord1, const DrawCallState* state, int tileIndex, bool fullCoverage, RasterStats* stats)
{
    const TriSetup* setup = &triangle->Setup;
    const ExportAttributes* planes = &triangle->Planes;

    // clamp bounds to screen tile
    int tileMinX = (tileIndex % TILE_COUNT_X) * TILE_WIDTH;
    int tileMinY = (tileIndex / TILE_COUNT_X) * TILE_HEIGHT;
    int tileMaxX = tileMinX + TILE_WIDTH;
    int tileMaxY = tileMinY + TILE_HEIGHT;

    vec4i bounds;
    bounds[0] = max((int)setup->MinX, tileMinX);
    bounds[1] = max((int)setup->MinY, tileMinY);
    bounds[2] = min((int)setup->MaxX, tileMaxX);
    bounds[3] = min((int)setup->MaxY, tileMaxY);

    TriEdges edges;
    TriSetupComputeEdges(setup, &edges);

    HiZTile* hiz = &Ctx.Target.HiZ[tileIndex];
    const uint32_t generation = *Ctx.Target.HiZGeneration;
    if (hiz->Generation != generation) {
        HiZTileClear(hiz, 1.0f, generation);
    }

    const float* tileDepth = Ctx.Target.Depth + tileIndex * (TILE_WIDTH * TILE_HEIGHT);

    const int blockMinX = (bounds[0] - tileMinX) / HIZ_BLOCK_SIZE, blockMaxX = (bounds[2] - 1 - tileMinX) / HIZ_BLOCK_SIZE;
    const int blockMinY = (bounds[1] - tileMinY) / HIZ_BLOCK_SIZE, blockMaxY = (bounds[3] - 1 - tileMinY) / HIZ_BLOCK_SIZE;
    const int blockColumns = (blockMinX == blockMaxX) ? (1 << blockMinX) : 3;
    const int touchedBlocks = ((blockMinY == 0) ? blockColumns : 0) | ((blockMaxY == 1) ? blockColumns << 2 : 0);

    const bool hizCull = state->DepthStencil->HiZCull;

    int visibleBlocks = touchedBlocks;
    if (int testBlocks = hizCull ? (touchedBlocks & hiz->FullBlocks) : 0)
    {
        const float vertexZMin = min3(planes->Z[0], planes->Z[1], planes->Z[2]);
        for (int block = 0; block < HIZ_BLOCKS_PER_TILE; ++block)
        {
            if (!(testBlocks & (1 << block))) {
                continue;
            }

            const int originX = tileMinX + (block & 1) * HIZ_BLOCK_SIZE;
            const int originY = tileMinY + (block >> 1) * HIZ_BLOCK_SIZE;

            vec4i blockBounds;
            blockBounds[0] = max(bounds[0], originX);
            blockBounds[1] = max(bounds[1], originY);
            blockBounds[2] = min(bounds[2], originX + HIZ_BLOCK_SIZE);
            blockBounds[3] = min(bounds[3], originY + HIZ_BLOCK_SIZE);

            const float zMin = max(BoundsZMin(setup, &edges, planes->Z, blockBounds), vertexZMin) - HIZ_EPSILON;
            if (zMin <= hiz->ZMax[block] && (hiz->DirtyBlocks & (1 << block)))
            {
                hiz->ZMax[block] = BlockDepthMax(tileDepth + block * HIZ_BLOCK_PIXELS);
                hiz->DirtyBlocks &= ~(1 << block);
            }

            if (zMin > hiz->ZMax[block]) {
                visibleBlocks &= ~(1 << block);
            }
        }

        if (visibleBlocks == 0)
        {
            RASTER_STATS_ADD(stats, TilesHiZCulled, 1);
            return;
        }
#if PJD_USE_RENDER_STATS
        const int culledBlocks = touchedBlocks & ~visibleBlocks;
        RASTER_STATS_ADD(stats, BlocksHiZCulled, (culledBlocks & 1) + ((culledBlocks >> 1) & 1) + ((culledBlocks >> 2) & 1) + ((culledBlocks >> 3) & 1));
#endif
    }

#if DEBUG_TILE_CLASSIFICATION
    TouchTile(tileIndex, fullCoverage ? TileCoverage::TILE_FULL_COVERAGE : TileCoverage::TILE_PARTIAL_COVERAGE);
#endif

    uint64_t coverage[HIZ_BLOCKS_PER_TILE] = {};
    RasterQuadFunction rasterFunc = SelectRasterQuadFunction(fullCoverage, state->OpaqueOutput, state->DepthStencil->DepthEnabled, state->DepthStencil->DepthFunc);
    rasterFunc(state, setup, &edges, planes, texcoord1, bounds, tileIndex, visibleBlocks, coverage, stats);

    for (int block = 0; block < HIZ_BLOCKS_PER_TILE; ++block)
    {
        if (coverage[block] == 0) {
            continue;
        }

        if (!(hiz->FullBlocks & (1 << block)))
        {
            hiz->Coverage[block] |= coverage[block];
            if (hiz->Coverage[block] != ~0ull) {
                continue;
            }

            hiz->FullBlocks |= 1 << block;
        }

        if (!hizCull) {
            hiz->ZMax[block] = FLT_MAX;
        }

        hiz->DirtyBlocks |= 1 << block;
    }
}

static void RunRasterizeTriangles_(size_t id, int tileIndexStart, int tileIndexEnd, void* context)
{
    const ExportTriangle* triangles = (const ExportTriangle*)context;
    const DrawCallState* state = NULL;
    RasterStats stats = {};

    for (int i = tileIndexStart; i < tileIndexEnd; ++i)
    {
        ScreenTile* tile = &TileBins[i];
        const int count = tile->NumTriangles;

        for (int j = 0; j < count; ++j)
        {
            const uint32_t entry = tile->BinnedTriangles[j];
            const uint32_t triangleIndex = (entry & TILE_BIN_INDEX_MASK);
            const ExportTriangle* triangle = triangles + triangleIndex;

            const DrawCallState* triangleState = &DrawStates[triangle->DrawIndex];
            if (triangleState != state)
            {
                state = triangleState;
                CurrentDrawState = triangleState;
            }

            const ExportTexcoord1* texcoord1 = state->HasTexcoord1 ? &ExportTexcoords1[triangleIndex] : NULL;
            DrawTriangle(triangle, texcoord1, state, i, (entry & TILE_BIN_FULL_COVERAGE) != 0, &stats);
        }
    }

    RENDER_STATS_ADD(TilesHiZCulled, stats.TilesHiZCulled);
    RENDER_STATS_ADD(BlocksHiZCulled, stats.BlocksHiZCulled);
    RENDER_STATS_ADD(TilesFull, stats.TilesFull);
    RENDER_STATS_ADD(TilesPartial, stats.TilesPartial);
    RENDER_STATS_ADD(QuadsDepthRejected, stats.QuadsDepthRejected);
    RENDER_STATS_ADD(QuadsShaded, stats.QuadsShaded);
}

void RunRasterizeTriangles(bool parallelize, const ExportTriangle* triangles)
{
    PROFILE_AUTO("Rasterize");
    const int numTiles = TILE_COUNT_X * TILE_COUNT_Y;
    if (parallelize) ParallelFor(ThreadPool, 0, numTiles, THREAD_GROUP_SIZE_RASTERIZE, &RunRasterizeTriangles_, true, (void*)triangles);
    else RunRasterizeTriangles_(0, 0, numTiles, (void*)triangles);
}