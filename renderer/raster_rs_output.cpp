#include "renderer/raster_internal.h"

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
    return _mm_or_ps(_mm_andnot_ps(mask, color), _mm_and_ps(mask, alpha));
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

bool MergeOutput(const DrawCallState* state, int x, int y, rgba8 color, rgba8* target)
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