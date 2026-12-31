#pragma once
#include "client/systems/gfx/RenderContext.hpp"
#include <functional>
#include <string>
#include <vector>

namespace perlin::entity {
    struct NametagLayout {
        struct Key {
            uint32_t version, revision;
            bool javaMetrics, background, shadow;
            uint32_t textRgb = 0xFFFFFFu, backgroundColour = 0;
            bool operator==(const Key&) const = default;
        };
        Key key{};
        uint64_t lastUse = 0;
        std::string text, badge;
        std::vector<UiVertex> bgV, glyphV, badgeV;
        MeshSphere bgSphere, glyphSphere, badgeSphere;

        bool Matches(Key current, const std::string& label, const std::string& name) const {
            return !text.empty() && key == current && text == label && badge == name;
        }

        static constexpr float TextOpacity(bool sneaking, bool java, bool seeThrough) {
            return seeThrough       ? 180.0f / 255.0f
                   : sneaking && java ? 32.0f / 255.0f
                   : sneaking         ? 127.0f / 255.0f
                                      : 1.0f;
        }
    };

    // Layout depends on text, badge and font settings, independent of actor ID.
    // Keep four choices per hash and compare full strings before sharing.
    inline NametagLayout& SelectNametagLayout(std::vector<NametagLayout>& cache, NametagLayout& overflow,
                                              NametagLayout::Key key, const std::string& text,
                                              const std::string& badge, uint64_t frame) {
        constexpr size_t ways = 4, sets = 64;
        if (text.size() > 256 || badge.size() > 128)
            return overflow;
        if (cache.empty())
            cache.resize(sets * ways);
        const size_t start = (std::hash<std::string>{}(text) % sets) * ways;
        auto* oldest = &cache[start];
        for (size_t i = start; i < start + ways; ++i) {
            auto& entry = cache[i];
            if (entry.Matches(key, text, badge)) {
                entry.lastUse = frame;
                return entry;
            }
            if (entry.lastUse < oldest->lastUse)
                oldest = &entry;
        }
        if (oldest->lastUse == frame)
            return overflow;
        oldest->lastUse = frame;
        return *oldest;
    }
}
