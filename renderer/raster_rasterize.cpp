#include "renderer/raster.h"
#include "common/profile.h"
#include "common/thread_pool.h"
#include "common/parallel_for.h"
#include "renderer/raster2d_internal.h"
#include "renderer/raster_internal.h"
#include "renderer/export_buffer.h"
#include "renderer/render_stats.h"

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

#if DEBUG_TILE_CLASSIFICATION
static uint8_t Coverage[MAX_TILES];
static void ResetCoverageBuffer()
{
    int numElements = TILE_COUNT_X * TILE_COUNT_Y;
    
    for (int i = 0; i < numElements; ++i) {
        Coverage[i] = 3;
    }
}
static void TouchTile(int tileIndex, TileCoverage coverage)
{
    if ((uint8_t)coverage < Coverage[tileIndex]) {
        Coverage[tileIndex] = (uint8_t)coverage;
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

    return state->PixelShader(mipLevel, interp, state->Constants, discard);
}

static const uint8_t AlphaToCoverageThreshold[4][4] =
{
    {   7, 135,  39, 167 },
    { 199,  71, 231, 103 }, 
    {  55, 183,  23, 151 },
    { 247, 119, 215,  87 }
};

static PJD_INLINE __m128 UnpackColor(rgba8 color)
{
#if defined (__AVX__)
    const __m128i lanes = _mm_cvtepu8_epi32(_mm_cvtsi32_si128((int)color));
#else
    const __m128i zero = _mm_setzero_si128();
    const __m128i lanes = _mm_unpacklo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)color), zero), zero);
#endif
    return _mm_mul_ps(_mm_cvtepi32_ps(lanes), _mm_set1_ps(1.0f / 255.0f));
}

static PJD_INLINE rgba8 PackColor(__m128 color)
{
    color = _mm_min_ps(_mm_max_ps(color, _mm_setzero_ps()), _mm_set1_ps(1.0f));
    __m128i lanes = _mm_cvtps_epi32(_mm_mul_ps(color, _mm_set1_ps(255.0f)));
#if defined (__AVX__)
    lanes = _mm_packus_epi32(lanes, lanes);
#else
    lanes = _mm_packs_epi32(lanes, lanes);
#endif
    lanes = _mm_packus_epi16(lanes, lanes);
    return (rgba8)_mm_cvtsi128_si32(lanes);
}

static PJD_INLINE __m128 SelectAlpha(__m128 color, __m128 alpha)
{
#if defined (__AVX__)
    return _mm_blend_ps(color, alpha, 0x8);
#else
    const __m128 mask = _mm_castsi128_ps(_mm_set_epi32(-1, 0, 0, 0));
    return _mm_or_ps(_mm_andnot_ps(mask, color), _mm_and_ps(mask_alpha));
#endif
}

static PJD_INLINE __m128 SplatAlpha(__m128 color)
{
    return _mm_shuffle_ps(color, color, _MM_SHUFFLE(3, 3, 3, 3));
}

static PJD_INLINE __m128 BlendFactorValue(BlendFactor factor, __m128 src, __m128 dst, __m128 constant)
{
    const __m128 one = _mm_set1_ps(1.0f);
    switch (factor)
    {
    case BlendFactor::ZERO:              return _mm_setzero_ps();
    case BlendFactor::ONE:               return one;
    case BlendFactor::SRC_COLOR:         return src;
    case BlendFactor::INV_SRC_COLOR:     return _mm_sub_ps(one, src);
    case BlendFactor::SRC_ALPHA:         return SplatAlpha(src);
    case BlendFactor::INV_SRC_ALPHA:     return _mm_sub_ps(one, SplatAlpha(src));
    case BlendFactor::DEST_ALPHA:        return SplatAlpha(dst);
    case BlendFactor::INV_DEST_ALPHA:    return _mm_sub_ps(one, SplatAlpha(dst));
    case BlendFactor::DEST_COLOR:        return dst;
    case BlendFactor::INV_DEST_COLOR:    return _mm_sub_ps(one, dst);
    case BlendFactor::SRC_ALPHA_SAT:     return SelectAlpha(_mm_min_ps(SplatAlpha(src), _mm_sub_ps(one, SplatAlpha(dst))), one);
    case BlendFactor::BLEND_FACTOR:      return constant;
    case BlendFactor::INV_BLEND_FACTOR:  return _mm_sub_ps(one, constant);
    }
    return one;
}

static PJD_INLINE __m128 BlendOperationValue(BlendOperation op, __m128 src, __m128 srcFactor, __m128 dst, __m128 dstFactor)
{
    switch (op)
    {
    case BlendOperation::ADD:            return _mm_add_ps(_mm_mul_ps(src, srcFactor), _mm_mul_ps(dst, dstFactor));
    case BlendOperation::SUBSTRACT:      return _mm_sub_ps(_mm_mul_ps(src, srcFactor), _mm_mul_ps(dst, dstFactor));
    case BlendOperation::REV_SUBSTRACT:  return _mm_sub_ps(_mm_mul_ps(dst, dstFactor), _mm_mul_ps(src, srcFactor));
    case BlendOperation::MIN:            return _mm_min_ps(src, dst);
    case BlendOperation::MAX:            return _mm_max_ps(src, dst);
    }
}

static PJD_INLINE rgba8 BlendColor(const RenderTargetBlendDesc& blend, rgba8 srcColor, rgba8 dstColor, __m128 constant)
{
    const __m128 src = UnpackColor(srcColor);
    const __m128 dst = UnpackColor(dstColor);

    const __m128 color = BlendOperationValue(blend.BlendOp, src, BlendFactorValue(blend.SrcBlend, src, dst, constant),
        dst, BlendFactorValue(blend.DestBlend, src, dst, constant));

    const __m128 alpha = BlendOperationValue(blend.BlendOpAlpha, src, BlendFactorValue(blend.SrcBlendAlpha, src, dst, constant),
        dst, BlendFactorValue(blend.DestBlendAlpha, src, dst, constant));

    return PackColor(SelectAlpha(color, alpha));
}

static PJD_INLINE uint32_t LogicOperationValue(LogicOperation op, uint32_t s, uint32_t d)
{
    switch (op)
    {
    case LogicOperation::CLEAR:          return 0;
    case LogicOperation::SET:            return ~0;
    case LogicOperation::COPY:           return s;
    case LogicOperation::COPY_INVERTED:  return ~s;
    case LogicOperation::NOOP:           return d;
    case LogicOperation::INVERT:         return ~d;
    case LogicOperation::AND:            return s & d;
    case LogicOperation::NAND:           return ~(s & d);
    case LogicOperation::OR:             return s | d;
    case LogicOperation::NOR:            return ~(s | d);
    case LogicOperation::XOR:            return s ^ d;
    case LogicOperation::EQUIV:          return ~(s ^ d);
    case LogicOperation::AND_REVERSE:    return s & ~d;
    case LogicOperation::AND_INVERTED:   return ~s & d;
    case LogicOperation::OR_REVERSE:     return s | ~d;
    case LogicOperation::OR_INVERTED:    return ~s | d;
    }
    return s;
}

static PJD_INLINE bool MergeOutput(const DrawCallState* state, int x, int y, rgba8 color, rgba8* target)
{
    const OutputMergerState* om = state->OutputMerger;
    if (om->AlphaToCoverage && (color >> 24) < AlphaToCoverageThreshold[y & 3][x & 3]) {
        return false;
    }

    const rgba8 dst = *target;
    if (om->Blend.BlendEnable) {
        color = BlendColor(om->Blend, color, dst, _mm_load_ps(state->BlendFactor));
    }
    else if (om->Blend.LogicOpEnable) {
        color = LogicOperationValue(om->Blend.LogicOp, color, dst);
    }

    *target = (color & om->WriteMask) | (dst & ~om->WriteMask);

    return true;
}

template<bool opaque>
static PJD_INLINE void ShadeQuad(const DrawCallState* state, int tileCoverageMask, const int writeIndex[4], float mipLevel, const Interpolants interpolants[4] DEBUG_VIEW_ONLY_ARG(DebugParams params), int bufferOffset = 0)
{
    float* depthBuffer = (float*)Ctx.Target.Depth;

    for (int i = 0; i < 4; ++i)
    {
        if (!(tileCoverageMask & (1 << i))) {
            continue;
        }

        bool discard = false;
        rgba8 color = ShadePixel(state, mipLevel, &interpolants[i], &discard DEBUG_VIEW_ONLY_ARG(params));
        if constexpr (opaque)
        {
            if (!discard)
            {
                if (state->DepthWriteEnabled) {
                    depthBuffer[writeIndex[i]] = I(i, z);
                }
                WriteFramebufferDirect(writeIndex[i], color);
            }
        }
        else
        {
            rgba8* colorBuffer = (rgba8*)Ctx.Target.Color;
            if (!discard && MergeOutput(state, I(i, px), I(i, py), color, &colorBuffer[writeIndex[i]]))
            {
                if (state->DepthWriteEnabled) {
                    depthBuffer[writeIndex[i]] = I(i, z);
                }
            }
        }
    }
}

static PJD_INLINE float PlaneOffsetX(const TriSetup* setup, int x)
{
    return (float)((x << SUBPIXEL_BITS) + (SUBPIXEL_SCALE >> 1) - setup->X[0]) * (1.0f / SUBPIXEL_SCALE);
}

static PJD_INLINE float PlaneOffsetY(const TriSetup* setup, int y)
{
    return (float)((y << SUBPIXEL_BITS) + (SUBPIXEL_SCALE >> 1) - setup->Y[0]) * (1.0f / SUBPIXEL_SCALE);
}

template<bool fullyCovered, bool opaque>
static void RasterizeQuadLinearEdgeIncrement(const DrawCallState* state, const TriSetup* setup, const TriEdges* edges, 
    const ExportAttributes* planes, vec4i bounds, int tileIndex, int visibleBlocks, uint64_t outCoverage[HIZ_BLOCKS_PER_TILE], RasterStats* stats)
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

    AttrPlane colorAndNormal[6];
    PlanesFromHalfVertexAttributes(setup, edges, &planes->ColorAndNormal, originX, originY, colorAndNormal);
    const AttrPlane pr = colorAndNormal[0];
    const AttrPlane pg = colorAndNormal[1];
    const AttrPlane pb = colorAndNormal[2];
    const AttrPlane pnx = colorAndNormal[3];
    const AttrPlane pny = colorAndNormal[4];
    const AttrPlane pnz = colorAndNormal[5];

    const float tw2 = (float)(state->Texture.Width * state->Texture.Width);
    const float th2 = (float)(state->Texture.Height * state->Texture.Height);

    const float* depthBuffer = (const float*)Ctx.Target.Depth;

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

            Interpolants interpolants[4];

            int tileCoverageMask = 0xf;
            if constexpr (!fullyCovered)
            {
                const int cx[4][3] =
                {
                    { cx0Row,             cx1Row,             cx2Row             },
                    { cx0Row + A12,       cx1Row + A20,       cx2Row + A01       },
                    { cx0Row + B12,       cx1Row + B20,       cx2Row + B01       },
                    { cx0Row + A12 + B12, cx1Row + A20 + B20, cx2Row + A01 + B01 }
                };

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

            const float qx = (float)(x - bounds[0]);

            const float zQuad = zBase + (float)cx1Row * zScale1 + (float)cx2Row * zScale2;

            float ox[4], oy[4];
            int index[4];
            for (int i = 0; i < 4; ++i)
            {
                ox[i] = qx + (float)(i & 1);
                oy[i] = qy + (float)(i >> 1);

                I(i,px) = x + (i & 1);
                I(i,py) = y + (i >> 1);

                I(i, z) = zQuad + ((i & 1) ? zDdx : 0.0f) + ((i >> 1) ? zDdy : 0.0f);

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

            if (state->DepthWriteEnabled)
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

            const float tw2 = state->Texture.Width * state->Texture.Width;
            const float th2 = state->Texture.Height * state->Texture.Height;

            float dudx2 = dudx * dudx * tw2;
            float dudy2 = dudy * dudy * tw2;
            float dvdx2 = dvdx * dvdx * th2;
            float dvdy2 = dvdy * dvdy * th2;

            float rho2 = max(dudx2 + dvdx2, dudy2 + dvdy2);
            float mipLevel = 0.5f * Log2Fast(rho2);
            mipLevel = Clamp(mipLevel, 0.0f, (float)state->Texture.MipLevels - 1);

            for (int i = 0; i < 4; ++i)
            {
                if (!(tileCoverageMask & (1 << i))) {
                    continue;
                }

                const float dx = ox[i];
                const float dy = oy[i];

                const float w = 1.0f / PlaneEval(pw, dx, dy);
                I(i, u) = PlaneEval(pu, dx, dy) * w;
                I(i, v) = PlaneEval(pv, dx, dy) * w;

                I(i, nx) = PlaneEval(pnx, dx, dy);
                I(i, ny) = PlaneEval(pny, dx, dy);
                I(i, nz) = PlaneEval(pnz, dx, dy);

                I(i, r) = PlaneEval(pr, dx, dy);
                I(i, g) = PlaneEval(pg, dx, dy);
                I(i, b) = PlaneEval(pb, dx, dy);
            }

#if PJD_DEBUG_VIEW_ENABLED
            DebugParams debugParams = { dudx, dudy, dvdx, dvdy };
#endif

#if PJD_USE_RENDER_STATS
            ++quadsShaded;
#endif

            ShadeQuad<opaque>(state, tileCoverageMask, index, mipLevel, interpolants DEBUG_VIEW_ONLY_ARG(debugParams), tileOffset);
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

static void DrawTriangle(const ExportTriangle* triangle, const DrawCallState* state, int tileIndex, bool fullCoverage, RasterStats* stats)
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

    int visibleBlocks = touchedBlocks;
    if (int testBlocks = touchedBlocks & hiz->FullBlocks)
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

    if (fullCoverage)
    {
        if (state->OpaqueOutput) RasterizeQuadLinearEdgeIncrement<true, true>(state, setup, &edges, planes, bounds, tileIndex, visibleBlocks, coverage, stats);
        else RasterizeQuadLinearEdgeIncrement<true, false>(state, setup, &edges, planes, bounds, tileIndex, visibleBlocks, coverage, stats);
    }
    else
    {
        if (state->OpaqueOutput) RasterizeQuadLinearEdgeIncrement<false, true>(state, setup, &edges, planes, bounds, tileIndex, visibleBlocks, coverage, stats);
        else RasterizeQuadLinearEdgeIncrement<false, false>(state, setup, &edges, planes, bounds, tileIndex, visibleBlocks, coverage, stats);
    }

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
            const ExportTriangle* triangle = triangles + (entry & TILE_BIN_INDEX_MASK);

            const DrawCallState* triangleState = &DrawStates[triangle->DrawIndex];
            if (triangleState != state)
            {
                state = triangleState;
                CurrentDrawState = triangleState;
            }

            DrawTriangle(triangle, state, i, (entry & TILE_BIN_FULL_COVERAGE) != 0, &stats);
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