#pragma once
#include <algorithm>
#include <cstdint>
#include "client/systems/gfx/Tessellator.hpp"

namespace perlin::gpu {
    struct VertexInterval {
        uint32_t begin, end;
    };

    // Keep the update in one staging reservation. On allocation failure
    // the previous chunk remains intact. Units are vertices, not indices.
    template <class Chunk, class Sections>
    VertexInterval ChangedVertices(const Chunk& previous, const Chunk& next, const Sections& sections) {
        const VertexInterval full{0, next.vCount};
        if (sections.empty() || previous.sections.empty() || !previous.allSections.empty() ||
            previous.vOff != next.vOff || previous.page != next.page)
            return full;
        uint32_t first = next.vCount, last = 0, base = 0;
        for (size_t l = 0; l < kRenderLayerCount; ++l) {
            if (!next.layerCount[l])
                continue;
            uint32_t covered = 0;
            const bool sorted = l == static_cast<size_t>(RenderLayer::Translucent) ||
                                l == static_cast<size_t>(RenderLayer::TranslucentCull);
            size_t old = 0;
            for (const auto& section : sections) {
                const uint32_t count = section.count[l];
                if (!count)
                    continue;
                if (section.start[l] != covered || count % 6 || count > next.layerCount[l] - covered)
                    return full;
                covered += count;
                while (old < previous.sections.size() && previous.sections[old].sy < section.sy)
                    ++old;
                bool same = false;
                if (!sorted && section.revision && old < previous.sections.size()) {
                    const auto& before = previous.sections[old];
                    same = before.sy == section.sy && before.revision == section.revision &&
                           before.count[l] == count &&
                           uint64_t(previous.iOff[l]) + before.start[l] == uint64_t(next.iOff[l]) + section.start[l];
                }
                if (!same) {
                    first = std::min(first, base + section.start[l] / 6 * 4);
                    last = base + covered / 6 * 4;
                }
            }
            if (covered != next.layerCount[l])
                return full;
            base += covered / 6 * 4;
        }
        if (base != next.vCount)
            return full;
        return {std::min(first, last), last};
    }
}
