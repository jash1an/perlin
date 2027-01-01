#include "client/systems/renderer/gpu/transfer/QuadCodec.hpp"
#include "client/systems/renderer/gpu/terrain/SectionUpload.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainWire.hpp"
#include <cassert>
#include <cstdio>
#include <random>

using namespace perlin;
using namespace perlin::gpu;
struct Chunk {
    uint32_t page = 0, vOff = 0, vCount = 0;
    std::vector<MeshSection> sections, allSections;
    std::array<uint32_t, kRenderLayerCount> layerCount{}, iOff{};
};

int main() {
    std::mt19937 rng(77);
    for (unsigned stride : {5u, 6u, 7u, 12u}) {
        std::vector<uint32_t> words(2048 * 4 * stride), packed;
        const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(words.data()), words.size() * 4);
        for (auto& w : words)
            w = rng();
        assert(!CompressQuads(bytes, stride * 4, packed));
        for (unsigned q = 0; q < 2048; ++q)
            for (unsigned c = 0; c < stride; ++c) {
                const unsigned mask = (q + c) % 9;
                if (mask == 8)
                    continue;
                uint32_t other = rng();
                auto* p = &words[q * 4 * stride + c];
                for (int k = 1; k < 4; ++k)
                    p[k * stride] = mask & (1u << (k - 1)) ? other : *p;
            }
        assert(CompressQuads(bytes, stride * 4, packed));
        for (unsigned v = 0; v < 8192; ++v) {
            unsigned header = packed.at(v / 4), pos = header + (stride + 7) / 8;
            for (unsigned c = 0; c < stride; ++c) {
                const unsigned mode = (packed.at(header + c / 8) >> (4 * (c % 8))) & 15;
                const unsigned pick = mode == 8 ? v % 4 : ((mode << 1) >> (v % 4)) & 1;
                assert(packed.at(pos + pick) == words[v * stride + c]);
                pos += mode == 8 ? 4 : mode ? 2 : 1;
            }
        }
        printf("%u byte vertices round trip %zu to %zu bytes\n", stride * 4, bytes.size(), packed.size() * 4);
    }
    {
        std::vector<uint32_t> input, packed;
        for (unsigned q = 0; q < 4096; ++q) {
            const uint32_t color = rng(), light = rng();
            uint32_t values[5] = {uint32_t(rng()), uint32_t(rng()), uint32_t(rng()),
                                  uint32_t(rng()), uint32_t(rng())};
            for (unsigned i = 0; i < 4; ++i) {
                uint32_t parts[5];
                for (unsigned j = 0; j < 5; ++j)
                    parts[j] = (values[j] >> ((rng() & 1) * 16)) & 65535u;
                input.insert(input.end(), {parts[0] | parts[1] << 16, parts[2] | 0x3c000000u, color,
                                           parts[3] | parts[4] << 16, light});
            }
        }
        assert(CompressQuads({reinterpret_cast<const uint8_t*>(input.data()), input.size() * 4}, 20, packed));
        assert(packed.size() == 4096 * 9);
        for (unsigned v = 0; v < 4096 * 4; ++v) {
            const unsigned start = packed.at(v / 4);
            const auto modes = packed.at(start);
            assert((modes >> 16) == 65535);
            uint32_t f[5];
            for (unsigned j = 0; j < 5; ++j) {
                const unsigned bits = (modes >> (3 * j)) & 7;
                const unsigned pick = (bits << 1) >> (v % 4) & 1;
                f[j] = (packed.at(start + j + 1) >> (16 * pick)) & 65535;
            }
            const uint32_t words[] = {f[0] | f[1] << 16, f[2] | 0x3c000000u, packed.at(start + 6),
                                      f[3] | f[4] << 16, packed.at(start + 7)};
            assert(!std::memcmp(words, input.data() + 5 * v, sizeof(words)));
        }
        puts("4096 two-endpoint faces round trip 80 to 36 bytes per quad");
    }
    struct Record {
        float minY, maxY;
        uint32_t first, bucket, faces[7], flags;
        int32_t chunkX, chunkZ;
        float side;
        uint32_t caveSlot, caveBit;
    };
    for (int i = 0; i < 100000; ++i) {
        Record r{};
        r.chunkX = int(rng() % 4000001) - 2000000;
        r.chunkZ = -r.chunkX;
        r.side = float(16 << (i % 6));
        r.caveSlot = i % 5 ? rng() % 4000000 : ~0u;
        r.caveBit = i % 7 ? i % 32 : 255u;
        r.first = rng();
        r.bucket = rng();
        r.flags = rng();
        for (auto& face : r.faces)
            face = rng();
        const auto packed = TerrainWire::Pack(r);
        assert(packed.first == r.first && packed.bucket == r.bucket && packed.flags == r.flags);
        assert(!std::memcmp(packed.faces, r.faces, sizeof(r.faces)));
        assert(packed.chunkX == r.chunkX && packed.chunkZ == r.chunkZ && packed.side == r.side);
        if (r.caveSlot == ~0u || r.caveBit >= 32)
            assert(packed.cave == ~0u);
        else
            assert((packed.cave >> 5) == r.caveSlot && (packed.cave & 31u) == r.caveBit);
    }
    Chunk c;
    c.sections.resize(24);
    for (unsigned i = 0; i < 24; ++i) {
        auto& section = c.sections[i];
        section.sy = int(i) - 4;
        section.revision = 1 + i;
        section.start[0] = c.layerCount[0];
        section.count[0] = 6 * 256;
        c.layerCount[0] += section.count[0];
    }
    c.vCount = c.layerCount[0] / 6 * 4;
    for (unsigned i = 0; i < 24; ++i) {
        auto next = c;
        next.sections[i].revision += 100;
        auto changed = ChangedVertices(c, next, next.sections);
        assert(changed.begin == i * 1024 && changed.end == changed.begin + 1024);
        next.page++;
        changed = ChangedVertices(c, next, next.sections);
        assert(changed.begin == 0 && changed.end == c.vCount);
    }
    auto same = ChangedVertices(c, c, c.sections);
    assert(same.begin == same.end);
    c.layerCount[2] = 6;
    c.iOff[2] = c.layerCount[0];
    c.sections.back().count[2] = 6;
    c.vCount += 4;
    auto sorted = ChangedVertices(c, c, c.sections);
    assert(sorted.begin == c.vCount - 4 && sorted.end == c.vCount);
    puts("100000 packed records passed. One changed section in 24 equal solid sections staged 1024 of 24576 vertices.");
}
