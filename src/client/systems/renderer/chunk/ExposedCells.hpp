#pragma once
#include <cstdint>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif

namespace perlin::mesh_detail {
    // One bit per nonair block whose solid pass can contribute geometry.
    // The caller supplies the 18 x 18 padded slice only at interior heights.
    inline unsigned ExposedCells(const uint16_t* cells, const uint8_t* solid) {
#if defined(__SSE2__) || defined(_M_X64)
        const auto zero = _mm_setzero_si128();
        const auto a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(cells));
        const auto b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(cells + 8));
        const auto empty = _mm_packs_epi16(_mm_cmpeq_epi16(a, zero), _mm_cmpeq_epi16(b, zero));
        const unsigned occupied = 0xffffu ^ static_cast<unsigned>(_mm_movemask_epi8(empty));
        if (!occupied || !solid)
            return occupied;
        const auto load = [&](int offset) {
            return _mm_loadu_si128(reinterpret_cast<const __m128i*>(solid + offset));
        };
        const auto x = _mm_and_si128(load(-1), load(1));
        const auto z = _mm_and_si128(load(-18), load(18));
        const auto y = _mm_and_si128(load(-324), load(324));
        const auto buried = _mm_and_si128(_mm_and_si128(x, z), _mm_and_si128(load(0), y));
        return occupied & static_cast<unsigned>(_mm_movemask_epi8(_mm_cmpeq_epi8(buried, zero)));
#else
        unsigned mask = 0;
        for (int i = 0; i < 16; ++i) {
            if (!cells[i])
                continue;
            if (solid && solid[i] && solid[i - 1] && solid[i + 1] && solid[i - 18] &&
                solid[i + 18] && solid[i - 324] && solid[i + 324])
                continue;
            mask |= 1u << i;
        }
        return mask;
#endif
    }
}
