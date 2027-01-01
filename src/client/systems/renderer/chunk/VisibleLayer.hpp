#pragma once
#include <array>
#include <cstdint>
#if defined(__x86_64__) || (defined(_M_X64) && !defined(_M_ARM64EC))
#include <immintrin.h>
#ifdef _MSC_VER
#include <intrin.h>
#endif
#endif

namespace perlin::mesh_detail {
    // The first 320 cells of the padded slice contain all 16 interior
    // rows. Only bits [19 + z * 18, 34 + z * 18] will be consumed.
    struct VisibleLayer {
        std::array<uint64_t, 6> words{};
        unsigned Row(unsigned z) const {
            const unsigned offset = 19 + z * 18;
            const unsigned index = offset / 64, shift = offset % 64;
            uint64_t bits = words[index] >> shift;
            if (shift > 48)
                bits |= words[index + 1] << (64 - shift);
            return unsigned(bits) & 65535u;
        }
    };
    using LayerKernel = void (*)(const uint16_t*, const uint8_t*, VisibleLayer&);

#if defined(__x86_64__) || (defined(_M_X64) && !defined(_M_ARM64EC))
#if defined(__GNUC__) || defined(__clang__)
#define PERLIN_LAYER_TARGET(features) __attribute__((target(features), noinline))
#else
#define PERLIN_LAYER_TARGET(features) __declspec(noinline)
#endif

    PERLIN_LAYER_TARGET("avx2")
    inline void VisibleAvx2(const uint16_t* cells, const uint8_t* solid, VisibleLayer& out) {
        for (unsigned i = 0; i < 320; i += 32) {
            const auto* s = solid + i;
            auto buried = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(s));
            for (int d : {-324, 324, -18, 18, -1, 1})
                buried = _mm256_and_si256(buried, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(s + d)));
            const auto a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(cells + i));
            const auto b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(cells + i + 16));
            const auto packed = _mm256_permute4x64_epi64(_mm256_packs_epi16(a, b), 0xd8);
            const auto zero = _mm256_setzero_si256();
            const auto mask = _mm256_andnot_si256(_mm256_cmpeq_epi8(packed, zero), _mm256_cmpeq_epi8(buried, zero));
            const uint32_t bits = _mm256_movemask_epi8(mask);
            if ((i & 32) == 0)
                out.words[i / 64] = bits;
            else
                out.words[i / 64] |= uint64_t(bits) << 32;
        }
    }

    PERLIN_LAYER_TARGET("avx512f,avx512bw")
    inline void VisibleAvx512(const uint16_t* cells, const uint8_t* solid, VisibleLayer& out) {
        for (unsigned i = 0; i < 320; i += 64) {
            const auto* s = solid + i;
            auto buried = _mm512_loadu_si512(s);
            for (int d : {-324, 324, -18, 18, -1, 1})
                buried = _mm512_and_si512(buried, _mm512_loadu_si512(s + d));
            const auto zero = _mm512_setzero_si512();
            const uint64_t lo = _mm512_cmpneq_epi16_mask(_mm512_loadu_si512(cells + i), zero);
            const uint64_t hi = _mm512_cmpneq_epi16_mask(_mm512_loadu_si512(cells + i + 32), zero);
            out.words[i / 64] = (lo | (hi << 32)) & _mm512_cmpeq_epi8_mask(buried, zero);
        }
    }
#undef PERLIN_LAYER_TARGET

    inline LayerKernel PickLayerKernel(bool wide = true) {
#ifdef _MSC_VER
        int regs[4]{};
        __cpuid(regs, 0);
        if (regs[0] < 7)
            return nullptr;
        __cpuid(regs, 1);
        if ((regs[2] & 0x18000000) != 0x18000000)
            return nullptr;
        const auto state = _xgetbv(0);
        __cpuidex(regs, 7, 0);
        if (wide && (state & 0xe6) == 0xe6 && (regs[1] & 0x40010000) == 0x40010000)
            return VisibleAvx512;
        return (state & 6) == 6 && (regs[1] & 32) ? VisibleAvx2 : nullptr;
#else
        if (wide && __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512bw"))
            return VisibleAvx512;
        return __builtin_cpu_supports("avx2") ? VisibleAvx2 : nullptr;
#endif
    }
#else
    inline LayerKernel PickLayerKernel(bool = true) { return nullptr; }
#endif
}
