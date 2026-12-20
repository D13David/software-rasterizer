#ifndef PJD_MATH_HALF_H
#define PJD_MATH_HALF_H

#include "math/mathlib_intrinsics.h"

#include <stdint.h>
#include <string.h>

#if defined (__F16C__) || (defined(_MSC_VER) && !defined(__clang__) && defined(__AVX2__))
#   include <immintrin.h>
#   define PJD_HALF_F16C 1
#else
#   define PJD_HALF_F16C 0
#endif

static inline uint16_t HalfFromFloat(float value)
{
#if PJD_HALF_F16C
    return (uint16_t)_cvtss_sh(value, _MM_FROUND_TO_NEAREST_INT);
#else
    // see https://gist.github.com/rygorous/2156668
    const uint32_t f32Infinity = 255u << 23;
    const uint32_t f16Max = (127u + 16u) << 23;
    const uint32_t denormMagicBits = ((127u - 15u) + (23u - 10u) + 1u) << 23;

    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    uint32_t sign = bits & 0x80000000u;
    bits ^= sign;

    uint16_t result;
    if (bits >= f16Max) { 
        // result is Inf or NaN (all exponent bits set)
        result = (bits > f32Infinity) ? 0x7e00 : 0x7c00;
    }
    else if (bits < (113u << 23)) 
    {
        // resulting FP16 is subnormal or zero
        float f, denormMagic;
        memcpy(&f, &bits, sizeof(f));
        memcpy(&denormMagic, &denormMagicBits, sizeof(denormMagic));
        f += denormMagic;
        memcpy(&bits, &f, sizeof(bits));
        result = (uint16_t)(bits - denormMagic);
    }
    else
    {
        uint32_t mantissaOdd = (bits >> 13) & 1;
        bits += ((uint32_t)(15 - 127) << 23) + 0xfff;
        bits += mantissaOdd;
        result = (uint16_t)(bits >> 13);
    }

    return (uint16_t)(result | (sign >> 16));
#endif
}

static float FloatFromHalf(uint16_t value)
{
#if PJD_HALF_F16C
    return _cvtsh_ss(value);
#else
    // see https://gist.github.com/rygorous/2144712
    const uint32_t magicBits = 113u << 23;
    const uint32_t shiftedExp = 0x7c00u << 13;

    uint32_t bits = (value & 0x7fff) << 13; // exponent/mantissa bits
    const uint32_t exp = shiftedExp & bits; // just the exponent
    bits += (127u - 15u) << 23;             // exponent adjust

    if (exp == shiftedExp) {
        // Inf/NaN?
        bits += (128 - 16) << 23;
    }
    else if (exp == 0)
    {
        // Zero/Denormal?
        float f, magic;
        bits += 1 << 23; // extra exp adjust
        memcpy(&f, &bits, sizeof(f));
        memcpy(&magic, &magicBits, sizeof(magic));
        f -= magic; // renormalize
        memcpy(&bits, &f, sizeof(bits));
    }

    bits |= (uint32_t)(value & 0x8000) << 16;    // sign bit

    float result;
    memcpy(&result, &bits, sizeof(result));
    return result;
#endif
}

#endif // PJD_MATH_HALF_H