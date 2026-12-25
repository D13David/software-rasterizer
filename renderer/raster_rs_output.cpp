#include "renderer/raster_internal.h"

PJD_ALIGN(16) static const uint8_t AlphaToCoverageQuadThreshold[2][2][4] =
{
    { {  7, 135, 199,  71 }, { 39, 167, 231, 103 } },
    { { 55, 183, 247, 119 }, { 23, 151, 215,  87 } }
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
    return _mm_setzero_ps();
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

#if defined(__AVX2__)
typedef __m256i ColorLanes;
#define LANES(op) _mm256_##op
#else
typedef __m128i ColorLanes;
#define LANES(op) _mm_##op
#endif

static PJD_INLINE ColorLanes LanesSet(int value) { return LANES(set1_epi16)((short)value); }
static PJD_INLINE ColorLanes LanesSub(ColorLanes a, ColorLanes b) { return LANES(sub_epi16)(a, b); }
static PJD_INLINE ColorLanes LanesMul(ColorLanes a, ColorLanes b) { return LANES(mullo_epi16)(a, b); }
static PJD_INLINE ColorLanes LanesAddSat(ColorLanes a, ColorLanes b) { return LANES(adds_epu16)(a, b); }
static PJD_INLINE ColorLanes LanesSubSat(ColorLanes a, ColorLanes b) { return LANES(subs_epu16)(a, b); }
static PJD_INLINE ColorLanes LanesMin(ColorLanes a, ColorLanes b) { return LANES(min_epu16)(a, b); }
static PJD_INLINE ColorLanes LanesMax(ColorLanes a, ColorLanes b) { return LANES(max_epu16)(a, b); }

#undef LANES

#if defined(__AVX2__)
static PJD_INLINE ColorLanes LanesSelect(ColorLanes mask, ColorLanes a, ColorLanes b) { return _mm256_blendv_epi8(b, a, mask); }
static PJD_INLINE ColorLanes LanesAlphaMask() { return _mm256_set1_epi64x((long long)0xffff000000000000ull); }
static PJD_INLINE ColorLanes LanesSplatAlpha(ColorLanes c) { return _mm256_shufflehi_epi16(_mm256_shufflelo_epi16(c, 0xff), 0xff); }
static PJD_INLINE ColorLanes LanesDiv255(ColorLanes p) { return _mm256_mulhi_epu16(_mm256_add_epi16(p, LanesSet(128)), LanesSet(257)); }
static PJD_INLINE ColorLanes LanesMinU(ColorLanes a, ColorLanes b) { return _mm256_min_epu16(a, b); }
#else
static PJD_INLINE ColorLanes LanesSelect(ColorLanes mask, ColorLanes a, ColorLanes b) { return _mm_or_si128(_mm_and_si128(mask, a), _mm_andnot_si128(mask, b)); }
static PJD_INLINE ColorLanes LanesAlphaMask() { return _mm_set_epi16(-1, 0, 0, 0, -1, 0, 0, 0); }
static PJD_INLINE ColorLanes LanesSplatAlpha(ColorLanes c) { return _mm_shufflehi_epi16(_mm_shufflelo_epi16(c, 0xff), 0xff); }
static PJD_INLINE ColorLanes LanesDiv255(ColorLanes p) { return _mm_mulhi_epu16(_mm_add_epi16(p, LanesSet(128)), LanesSet(257)); }
static PJD_INLINE ColorLanes LanesMinU(ColorLanes a, ColorLanes b) { return _mm_sub_epi16(a, _mm_subs_epu16(a, b)); }
#endif

static PJD_INLINE ColorLanes BlendFactorLanes(BlendFactor factor, ColorLanes src, ColorLanes dst)
{
    const ColorLanes one = LanesSet(255);
    switch (factor)
    {
    case BlendFactor::ZERO:            return LanesSet(0);
    case BlendFactor::ONE:             return one;
    case BlendFactor::SRC_COLOR:       return src;
    case BlendFactor::INV_SRC_COLOR:   return LanesSub(one, src);
    case BlendFactor::SRC_ALPHA:       return LanesSplatAlpha(src);
    case BlendFactor::INV_SRC_ALPHA:   return LanesSub(one, LanesSplatAlpha(src));
    case BlendFactor::DEST_ALPHA:      return LanesSplatAlpha(dst);
    case BlendFactor::INV_DEST_ALPHA:  return LanesSub(one, LanesSplatAlpha(dst));
    case BlendFactor::DEST_COLOR:      return dst;
    case BlendFactor::INV_DEST_COLOR:  return LanesSub(one, dst);
    case BlendFactor::SRC_ALPHA_SAT:   return LanesSelect(LanesAlphaMask(), one, LanesMin(LanesSplatAlpha(src), LanesSub(one, LanesSplatAlpha(dst))));
    }

    return one;
}

static PJD_INLINE bool BlendFactorsBounded(BlendFactor srcFactor, BlendFactor dstFactor)
{
    if (srcFactor == BlendFactor::ZERO || dstFactor == BlendFactor::ZERO) {
        return true;
    }

    switch (srcFactor)
    {
    case BlendFactor::SRC_COLOR:        return dstFactor == BlendFactor::INV_SRC_COLOR;
    case BlendFactor::INV_SRC_COLOR:    return dstFactor == BlendFactor::SRC_COLOR;
    case BlendFactor::SRC_ALPHA:        return dstFactor == BlendFactor::INV_SRC_ALPHA;
    case BlendFactor::INV_SRC_ALPHA:    return dstFactor == BlendFactor::SRC_ALPHA;
    case BlendFactor::DEST_ALPHA:       return dstFactor == BlendFactor::INV_DEST_ALPHA;
    case BlendFactor::INV_DEST_ALPHA:   return dstFactor == BlendFactor::DEST_ALPHA;
    case BlendFactor::DEST_COLOR:       return dstFactor == BlendFactor::INV_DEST_COLOR;
    case BlendFactor::INV_DEST_COLOR:   return dstFactor == BlendFactor::DEST_COLOR;
    }

    return false;
}

static PJD_INLINE ColorLanes BlendLanes(BlendOperation op, BlendFactor srcFactor, BlendFactor dstFactor, ColorLanes src, ColorLanes dst)
{
    switch (op)
    {
    case BlendOperation::MIN: return LanesMin(src, dst);
    case BlendOperation::MAX: return LanesMax(src, dst);
    }

    const ColorLanes srcTerm = LanesMul(src, BlendFactorLanes(srcFactor, src, dst));
    const ColorLanes dstTerm = LanesMul(dst, BlendFactorLanes(dstFactor, src, dst));

    switch (op)
    {
    case BlendOperation::SUBSTRACT:     return LanesDiv255(LanesSubSat(srcTerm, dstTerm));
    case BlendOperation::REV_SUBSTRACT: return LanesDiv255(LanesSubSat(dstTerm, srcTerm));
    }

    ColorLanes sum = LanesAddSat(srcTerm, dstTerm);
    if (!BlendFactorsBounded(srcFactor, dstFactor)) {
        sum = LanesMinU(sum, LanesSet(255 * 255));
    }

    return LanesDiv255(sum);
}

static PJD_INLINE ColorLanes BlendColorLanes(BlendOperation op, BlendFactor srcFactor, BlendFactor dstFactor, BlendOperation opAlpha,
    BlendFactor srcFactorAlpha, BlendFactor dstFactorAlpha, ColorLanes src, ColorLanes dst)
{
    const ColorLanes color = BlendLanes(op, srcFactor, dstFactor, src, dst);
    if (op == opAlpha && srcFactor == srcFactorAlpha && dstFactor == dstFactorAlpha) {
        return color;
    }

    const ColorLanes alpha = BlendLanes(opAlpha, srcFactorAlpha, dstFactorAlpha, src, dst);
    return LanesSelect(LanesAlphaMask(), alpha, color);
}

template<class Blend>
static PJD_INLINE __m128i BlendQuad(__m128i src, __m128i dst, Blend blend)
{
#if defined (__AVX2__)
    const __m256i packed = _mm256_packus_epi16(blend(_mm256_cvtepu8_epi16(src), _mm256_cvtepu8_epi16(dst)), _mm256_setzero_si256());
    return _mm256_castsi256_si128(_mm256_permute4x64_epi64(packed, _MM_SHUFFLE(3, 1, 2, 0)));
#else
    const __m128i zero = _mm_setzero_si128();
    const __m128i lo = blend(_mm_unpacklo_epi8(src, zero), _mm_unpacklo_epi8(dst, zero));
    const __m128i hi = blend(_mm_unpackhi_epi8(src, zero), _mm_unpackhi_epi8(dst, zero));
    return _mm_packus_epi16(lo, hi);
#endif
}

//-----------------------------------------------------------------------------
// Quad Combiners 
//-----------------------------------------------------------------------------
struct QuadCombinerCopy
{
    static PJD_INLINE __m128i Apply(const DrawCallState*, __m128i src, __m128i) { return src; }
};

template<LogicOperation Op>
struct QuadCombinerLogic
{
    static PJD_INLINE __m128i Apply(const DrawCallState*, __m128i src, __m128i dst) 
    { 
        const __m128i ones = _mm_set1_epi32(-1);
        switch (Op)
        {
        case LogicOperation::CLEAR:             return _mm_setzero_si128();
        case LogicOperation::SET:               return ones;
        case LogicOperation::COPY:              return src;
        case LogicOperation::COPY_INVERTED:     return _mm_xor_si128(src, ones);
        case LogicOperation::NOOP:              return dst;
        case LogicOperation::INVERT:            return _mm_xor_si128(dst, ones);
        case LogicOperation::AND:               return _mm_and_si128(src, dst);
        case LogicOperation::NAND:              return _mm_xor_si128(_mm_and_si128(src, dst), ones);
        case LogicOperation::OR:                return _mm_or_si128(src, dst);
        case LogicOperation::NOR:               return _mm_xor_si128(_mm_or_si128(src, dst), ones);
        case LogicOperation::XOR:               return _mm_xor_si128(src, dst);
        case LogicOperation::EQUIV:             return _mm_xor_si128(_mm_xor_si128(src, dst), ones);
        case LogicOperation::AND_REVERSE:       return _mm_andnot_si128(dst, src);
        case LogicOperation::AND_INVERTED:      return _mm_andnot_si128(src, dst);
        case LogicOperation::OR_REVERSE:        return _mm_or_si128(src, _mm_xor_si128(dst, ones));
        case LogicOperation::OR_INVERTED:       return _mm_or_si128(_mm_xor_si128(src, ones), dst);
        }
        return src;
    }
};

template<BlendOperation Op, BlendFactor Src, BlendFactor Dst, BlendOperation OpAlpha, BlendFactor SrcAlpha, BlendFactor DstAlpha>
struct QuadCombinerBlend
{
    static PJD_INLINE __m128i Apply(const DrawCallState*, __m128i src, __m128i dst) 
    { 
        return BlendQuad(src, dst, [](ColorLanes s, ColorLanes d) {
            return BlendColorLanes(Op, Src, Dst, OpAlpha, SrcAlpha, DstAlpha, s, d);
        });
    }
};

struct QuadCombinerBlendAny
{
    static PJD_INLINE __m128i Apply(const DrawCallState* state, __m128i src, __m128i dst)
    {
        const RenderTargetBlendDesc& desc = state->OutputMerger->Blend;
        return BlendQuad(src, dst, [&desc](ColorLanes s, ColorLanes d) {
            return BlendColorLanes(desc.BlendOp, desc.SrcBlend, desc.DestBlend, desc.BlendOpAlpha, desc.SrcBlendAlpha, desc.DestBlendAlpha, s, d);
        });
    }
};

struct QuadCombinerBlendFloat
{
    static PJD_INLINE __m128i Apply(const DrawCallState* state, __m128i src, __m128i dst)
    {
        PJD_ALIGN(16) rgba8 s[4];
        PJD_ALIGN(16) rgba8 d[4];
        _mm_store_si128((__m128i*)s, src);
        _mm_store_si128((__m128i*)d, dst);

        const __m128 constant = _mm_load_ps(state->BlendFactor);
        for (int i = 0; i < 4; ++i) {
            s[i] = BlendColor(state->OutputMerger->Blend, s[i], d[i], constant);
        }
        return _mm_load_si128((const __m128i*)s);
    }
};

template<class QuadCombiner>
static int MergeQuad(const DrawCallState* state, int x, int y, int mask, const rgba8 colors[4], rgba8* target)
{
    const OutputMergerState* om = state->OutputMerger;
    const __m128i src = _mm_loadu_si128((const __m128i*)colors);
    
    if (om->AlphaToCoverage)
    {
        const __m128i threshold = _mm_load_si128((const __m128i*)AlphaToCoverageQuadThreshold[(y >> 1) & 1][(x >> 1) & 1]);
        mask &= ~_mm_movemask_ps(_mm_castsi128_ps(_mm_cmplt_epi32(_mm_srli_epi32(src, 24), threshold)));
        if (mask == 0) {
            return 0;
        }
    }

    const __m128i dst = _mm_loadu_si128((const __m128i*)target);
    const __m128i color = QuadCombiner::Apply(state, src, dst);

    const __m128i laneBits = _mm_setr_epi32(1, 2, 4, 8);
    const __m128i lanes = _mm_cmpeq_epi32(_mm_and_si128(_mm_set1_epi32(mask), laneBits), laneBits);
    const __m128i write = _mm_and_si128(lanes, _mm_set1_epi32((int)om->WriteMask));

    _mm_storeu_si128((__m128i*)target, _mm_or_si128(_mm_and_si128(write, color), _mm_andnot_si128(write, dst)));

    return mask;
}

struct BlendSpecialization
{
    BlendOperation Op;
    BlendFactor    Src, Dst;
    BlendOperation OpAlpha;
    BlendFactor    SrcAlpha, DstAlpha;
    MergeQuadFn    Merge;
};

#define BLEND_SPECIALIZATION(op, src, dst, opAlpha, srcAlpha, dstAlpha) \
    { BlendOperation::op, BlendFactor::src, BlendFactor::dst, BlendOperation::opAlpha, BlendFactor::srcAlpha, BlendFactor::dstAlpha, \
      &MergeQuad<QuadCombinerBlend<BlendOperation::op, BlendFactor::src, BlendFactor::dst, BlendOperation::opAlpha, BlendFactor::srcAlpha, BlendFactor::dstAlpha>> }

static const BlendSpecialization BlendSpecializations[] =
{
    // alpha blending
    BLEND_SPECIALIZATION(ADD, SRC_ALPHA, INV_SRC_ALPHA, ADD, SRC_ALPHA, INV_SRC_ALPHA),
    BLEND_SPECIALIZATION(ADD, SRC_ALPHA, INV_SRC_ALPHA, ADD, ONE, INV_SRC_ALPHA),
    BLEND_SPECIALIZATION(ADD, SRC_ALPHA, INV_SRC_ALPHA, ADD, ONE, ZERO),
    BLEND_SPECIALIZATION(ADD, SRC_ALPHA, INV_SRC_ALPHA, ADD, ZERO, ONE),
    // premultiplied alpha
    BLEND_SPECIALIZATION(ADD, ONE, INV_SRC_ALPHA, ADD, ONE, INV_SRC_ALPHA),
    // additive
    BLEND_SPECIALIZATION(ADD, ONE, ONE, ADD, ONE, ONE),
    BLEND_SPECIALIZATION(ADD, ONE, ONE, ADD, ZERO, ONE),
    BLEND_SPECIALIZATION(ADD, SRC_ALPHA, ONE, ADD, SRC_ALPHA, ONE),
    BLEND_SPECIALIZATION(ADD, SRC_ALPHA, ONE, ADD, ZERO, ONE),
    // multiplicative
    BLEND_SPECIALIZATION(ADD, DEST_COLOR, ZERO, ADD, DEST_COLOR, ZERO),
    BLEND_SPECIALIZATION(ADD, ZERO, SRC_COLOR, ADD, ZERO, SRC_COLOR),
};
#undef BLEND_SPECIALIZATION

static bool IsConstantFactor(BlendFactor factor)
{
    return factor == BlendFactor::BLEND_FACTOR || factor == BlendFactor::INV_BLEND_FACTOR;
}

static MergeQuadFn SelectLogicMerge(LogicOperation op)
{
#define LOGIC_MERGE(name) case LogicOperation::name: return &MergeQuad<QuadCombinerLogic<LogicOperation::name>>
    switch (op)
    {
    LOGIC_MERGE(CLEAR);
    LOGIC_MERGE(SET);
    LOGIC_MERGE(COPY_INVERTED);
    LOGIC_MERGE(NOOP);
    LOGIC_MERGE(INVERT);
    LOGIC_MERGE(AND);
    LOGIC_MERGE(NAND);
    LOGIC_MERGE(OR);
    LOGIC_MERGE(NOR);
    LOGIC_MERGE(XOR);
    LOGIC_MERGE(EQUIV);
    LOGIC_MERGE(AND_REVERSE);
    LOGIC_MERGE(AND_INVERTED);
    LOGIC_MERGE(OR_REVERSE);
    LOGIC_MERGE(OR_INVERTED);
    }
    return &MergeQuad<QuadCombinerCopy>;
#undef LOGIC_MERGE
}

MergeQuadFn SelectMergeQuad(const OutputMergerState* om)
{
    const RenderTargetBlendDesc& desc = om->Blend;
    if (!desc.BlendEnable) {
        return desc.LogicOpEnable ? SelectLogicMerge(desc.LogicOp) : &MergeQuad<QuadCombinerCopy>;
    }

    if (IsConstantFactor(desc.SrcBlend) || IsConstantFactor(desc.DestBlend) || IsConstantFactor(desc.SrcBlendAlpha) || IsConstantFactor(desc.DestBlendAlpha)) {
        return &MergeQuad<QuadCombinerBlendFloat>;
    }

    for (const BlendSpecialization& spec: BlendSpecializations)
    {
        if (spec.Op == desc.BlendOp && spec.Src == desc.SrcBlend && spec.Dst == desc.DestBlend && spec.OpAlpha == desc.BlendOpAlpha &&
            spec.SrcAlpha == desc.SrcBlendAlpha && spec.DstAlpha == desc.DestBlendAlpha) {
            return spec.Merge;
        }
    }

    return &MergeQuad<QuadCombinerBlendAny>;
}