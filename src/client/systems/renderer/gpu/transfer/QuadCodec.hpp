#pragma once
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace perlin::gpu {
    // Four 20-byte terrain vertices share a color and a light/tile word.
    // Preserve each half component as bits. This also handles a rotated UV
    // basis where the packed UV word itself has four different values.
    inline bool EncodeHalfFace(const uint32_t (&v)[4][5], uint32_t* dst) {
        for (unsigned i = 0; i < 4; ++i)
            if (v[i][2] != v[0][2] || v[i][4] != v[0][4] || (v[i][1] >> 16) != 0x3c00u)
                return false;
        uint32_t control = 0xffff0000u;
        for (unsigned j = 0; j < 5; ++j) {
            const unsigned word = j < 3 ? j / 2 : 3;
            const unsigned shift = 16 * (j < 3 ? j % 2 : j - 3);
            const uint32_t a = (v[0][word] >> shift) & 65535;
            uint32_t b = a;
            for (unsigned i = 1; i < 4; ++i) {
                const uint32_t value = (v[i][word] >> shift) & 65535;
                if (value == a)
                    continue;
                if (b != a && b != value)
                    return false;
                b = value;
                control |= 1u << (3 * j + i - 1);
            }
            dst[1 + j] = a | (b << 16);
        }
        dst[0] = control;
        dst[6] = v[0][2];
        dst[7] = v[0][4];
        return true;
    }

    // Encode the original words, including float bit patterns. A nibble
    // selects constant, two-value palette or literal mode for a column
    // of four vertices. A per-quad directory permits parallel expansion.
    template <unsigned N>
    void EncodeQuads(std::span<const uint8_t> src, std::vector<uint32_t>& out) {
        static_assert(N == 5 || N == 6 || N == 7 || N == 12);
        constexpr unsigned controls = (N + 7) / 8;
        const size_t quads = src.size() / (N * 16);
        out.resize(quads * (1 + controls + 4 * N));
        auto* dst = out.data() + quads;
        for (size_t i = 0; i < quads; ++i) {
            out[i] = static_cast<uint32_t>(dst - out.data());
            auto* header = dst;
            dst += controls;
            uint64_t modes = 0;
            uint32_t v[4][N];
            std::memcpy(v, src.data() + i * sizeof(v), sizeof(v));
            if constexpr (N == 5) {
                if (EncodeHalfFace(v, header)) {
                    dst = header + 8;
                    continue;
                }
            }
            for (unsigned c = 0; c < N; ++c) {
                const auto a = v[0][c], b = v[1][c], d = v[2][c], e = v[3][c];
                *dst++ = a;
                const unsigned mask = unsigned(b != a) | (unsigned(d != a) << 1) | (unsigned(e != a) << 2);
                if (!mask)
                    continue;
                const uint32_t other = b != a ? b : d != a ? d : e;
                if ((d == a || d == other) && (e == a || e == other)) {
                    modes |= uint64_t(mask) << (4 * c);
                    *dst++ = other;
                } else {
                    modes |= uint64_t(8) << (4 * c);
                    *dst++ = b;
                    *dst++ = d;
                    *dst++ = e;
                }
            }
            header[0] = uint32_t(modes);
            if constexpr (controls > 1)
                header[1] = uint32_t(modes >> 32);
        }
        out.resize(static_cast<size_t>(dst - out.data()));
    }

    inline bool CompressQuads(std::span<const uint8_t> src, unsigned stride, std::vector<uint32_t>& out) {
        if (src.empty() || !stride || src.size() > (64u << 20) || src.size() % (4ull * stride))
            return false;
        switch (stride) {
        case 20: EncodeQuads<5>(src, out); break;
        case 24: EncodeQuads<6>(src, out); break;
        case 28: EncodeQuads<7>(src, out); break;
        case 48: EncodeQuads<12>(src, out); break;
        default: return false;
        }
        return out.size() * sizeof(uint32_t) <= src.size() * 7 / 8;
    }
}
