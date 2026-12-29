#include "renderer/raster_internal.h"

struct MipView
{
    const rgba8* Data;
    int          Width;
    int          Height;
};

static PJD_INLINE int FloorToInt(float x)
{
    const int i = (int)x;
    return i - (x < (float)i);
}

static PJD_INLINE float ReduceCoordinate(float u, TextureAddressMode mode)
{
    switch (mode)
    {
    case TextureAddressMode::WRAP:   return u - floorf(u);
    case TextureAddressMode::MIRROR: return u - 2.0f * floorf(0.5f * u);
    default:                         return Clamp(u, -2.0f, 2.0f);
    }
}

static PJD_INLINE int AddressTexel(int t, int size, TextureAddressMode mode)
{
    switch (mode)
    {
    case TextureAddressMode::WRAP:
        return t < 0 ? t + size : (t >= size ? t - size : t);
    case TextureAddressMode::MIRROR:
    {
        const int period = 2 * size;
        t = t < 0 ? t + period : (t >= period ? t - period : t);
        return t < size ? t : period - 1 - t;
    }
    case TextureAddressMode::CLAMP:
        return Clamp(t, 0, size - 1);
    case TextureAddressMode::BORDER:
        return (unsigned)t < (unsigned)size ? t : -1;
    case TextureAddressMode::MIRROR_ONCE:
        return min(t < 0 ? -t - 1 : t, size - 1);
    }
    return 0;
}

static PJD_INLINE MipView GetMip(const TextureView& texture, int mip)
{
    return { (const rgba8*)((const uint8_t*)texture.Data + texture.MipOffsets[mip]), max(1, texture.Width >> mip), max(1,texture.Height >> mip) };
}

static PJD_INLINE rgba8 FetchTexel(const MipView& mip, int x, int y, rgba8 border)
{
    return (x | y) < 0 ? border : mip.Data[y * mip.Width + x];
}

static PJD_INLINE rgba8 LerpRGBA8(rgba8 a, rgba8 b, uint32_t f)
{
    const uint32_t g = 256 - f;
    const uint32_t rb = (((a & 0x00ff00ffu) * g + (b & 0x00ff00ffu) * f) >> 8) & 0x00ff00ffu;
    const uint32_t ag = (((a >> 8) & 0x00ff00ffu) * g + ((b >> 8) & 0x00ff00ffu) * f) & 0xff00ff00u;
    return rb | ag;
}

static PJD_INLINE rgba8 SamplePoint(const MipView& mip, float u, float v, const Sampler& sampler)
{
    const int x = AddressTexel(FloorToInt(u * mip.Width), mip.Width, sampler.AddressU);
    const int y = AddressTexel(FloorToInt(v * mip.Height), mip.Height, sampler.AddressV);
    return FetchTexel(mip, x, y, sampler.BorderColor);
}

static PJD_INLINE rgba8 SampleBilinear(const MipView& mip, float u, float v, const Sampler& sampler)
{
    const float tx = u * mip.Width - 0.5f;
    const float ty = v * mip.Height - 0.5f;

    const int x0 = FloorToInt(tx);
    const int y0 = FloorToInt(ty);

    const uint32_t fx = (uint32_t)((tx - (float)x0) * 256.0f);
    const uint32_t fy = (uint32_t)((ty - (float)y0) * 256.0f);

    const int xa = AddressTexel(x0, mip.Width, sampler.AddressU);
    const int xb = AddressTexel(x0 + 1, mip.Width, sampler.AddressU);
    const int ya = AddressTexel(y0, mip.Height, sampler.AddressV);
    const int yb = AddressTexel(y0 + 1, mip.Height, sampler.AddressV);

    const rgba8 top = LerpRGBA8(FetchTexel(mip, xa, ya, sampler.BorderColor), FetchTexel(mip, xb, ya, sampler.BorderColor), fx);
    const rgba8 bottom = LerpRGBA8(FetchTexel(mip, xa, yb, sampler.BorderColor), FetchTexel(mip, xb, yb, sampler.BorderColor), fx);
    return LerpRGBA8(top, bottom, fy);
}

static PJD_INLINE rgba8 SampleBilinearClamp(const MipView& mip, float u, float v)
{
    const float tx = Clamp(u, -2.0f, 2.0f) * mip.Width - 0.5f;
    const float ty = Clamp(v, -2.0f, 2.0f) * mip.Height - 0.5f;

    const int x0 = FloorToInt(tx);
    const int y0 = FloorToInt(ty);

    const __m128i fx = _mm_set1_epi16((short)(int)((tx - (float)x0) * 256.0f));
    const __m128i fy = _mm_set1_epi16((short)(int)((ty - (float)y0) * 256.0f));
    const __m128i one = _mm_set1_epi16(256);

    const rgba8* row0 = mip.Data + min(max(y0 + 0, 0), mip.Height - 1) * mip.Width;
    const rgba8* row1 = mip.Data + min(max(y0 + 1, 0), mip.Height - 1) * mip.Width;

    __m128i left, right;
    if (x0 >= 0 && x0 + 1 < mip.Width)
    {
        const __m128i texels = _mm_unpacklo_epi32(_mm_loadl_epi64((const __m128i*)(row0 + x0)), _mm_loadl_epi64((const __m128i*)(row1 + x0)));
        left = _mm_unpacklo_epi8(texels, _mm_setzero_si128());
        right = _mm_unpackhi_epi8(texels, _mm_setzero_si128());
    }
    else
    {
        const int x = x0 < 0 ? 0 : mip.Width - 1;
        left = right = _mm_unpacklo_epi8(_mm_unpacklo_epi32(_mm_cvtsi32_si128((int)row0[x]), _mm_cvtsi32_si128((int)row1[x])), _mm_setzero_si128());
    }

    const __m128i rows = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(left, _mm_sub_epi16(one, fx)), _mm_mullo_epi16(right, fx)), 8);
    const __m128i color = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(rows, _mm_sub_epi16(one, fy)), _mm_mullo_epi16(_mm_unpackhi_epi64(rows, rows), fy)), 8);
    return (rgba8)_mm_cvtsi128_si32(_mm_packus_epi16(color, color));
}

static PJD_INLINE void ApplyUnrealShift(const TextureView& texture, int sx, int sy, float* u, float* v)
{
    static constexpr float shift[2][4] =
    {
        { -0.5f, -1.0f,  0.0f,  0.5f },
        { -1.0f,  0.0f,  0.5f, -0.5f }
    };

    const int index = ((sx & 1) << 1) | (sy & 1);
    *u += shift[0][index] / texture.Width;
    *v += shift[1][index] / texture.Height;
}

static PJD_INLINE rgba8 SampleTextureFiltered(const TextureView& texture, const Sampler& sampler, int sx, int sy, float u, float v, float lod)
{
    if (sampler.Filter == SamplerFilter::UNREAL) {
        ApplyUnrealShift(texture, sx, sy, &u, &v);
    }

    u = ReduceCoordinate(u, sampler.AddressU);
    v = ReduceCoordinate(v, sampler.AddressV);

    switch (sampler.Filter)
    {
    case SamplerFilter::BILINEAR:
        return SampleBilinear(GetMip(texture, (int)(lod + 0.5f)), u, v, sampler);
    case SamplerFilter::TRILINEAR:
    {
        const int mip = (int)lod;
        const uint32_t f = (uint32_t)((lod - (float)mip) * 256.0f);
        const rgba8 c0 = SampleBilinear(GetMip(texture, mip), u, v, sampler);
        if (f == 0 || mip + 1 >= (int)texture.MipLevels) {
            return c0;
        }
        return LerpRGBA8(c0, SampleBilinear(GetMip(texture, mip + 1), u, v, sampler), f);
    }
    case SamplerFilter::POINT:
    case SamplerFilter::UNREAL:
        break;
    default:
        assert(false && "bad filter");
    }
    return SamplePoint(GetMip(texture, (int)(lod + 0.5f)), u, v, sampler);
}

rgba8 SampleTextureLod(int sx, int sy, float u, float v, float mipLevel, int slot /*= 0*/)
{
    const DrawCallState* state = CurrentDrawState;
    assert(state != NULL);
    assert(slot >= 0 && slot < MAX_TEXTURE_SLOTS);
    const TextureBinding& binding = state->Textures[slot];
    const TextureView& texture = binding.View;
    const Sampler& sampler = binding.Sampler;

    assert(texture.Data != NULL);

    const float lod = min(max(mipLevel, binding.LodMin), binding.LodMax);

    switch (sampler.Path)
    {
    case SamplePath::BILINEAR_CLAMP:
        return SampleBilinearClamp(GetMip(texture, (int)(lod + 0.5f)), u, v);
    case SamplePath::GENERIC:
        return SampleTextureFiltered(texture, sampler, sx, sy, u, v, lod);
    case SamplePath::UNREAL_WRAP:
        ApplyUnrealShift(texture, sx, sy, &u, &v);
        break;
    case SamplePath::POINT_WRAP:
        break;
    }

    const MipView mip = GetMip(texture, (int)(lod + 0.5f));
    u -= floorf(u);
    v -= floorf(v);

    const int x = min((int)(u * mip.Width), mip.Width - 1);
    const int y = min((int)(v * mip.Height), mip.Height - 1);
    return mip.Data[y * mip.Width + x];
}