#pragma once
#include "render/chunk/GreedyRectangles.hpp"
#include <atomic>
#include <mutex>
#include <span>

namespace perlin::mesh {
    using FaceMask16 = std::array<uint16_t, 16>;

    struct FacePlane {
        FaceMask16 cells{}, right{}, down{};
        bool operator==(const FacePlane&) const = default;

        template <class Match> static FacePlane Make(const FaceMask16& cells, Match match) {
            FacePlane key{cells};
            for (unsigned y = 0; y < 16; ++y) {
                unsigned across = cells[y] & (cells[y] >> 1);
                unsigned below = y == 15 ? 0 : cells[y] & cells[y + 1];
                while (across) {
                    const unsigned x = std::countr_zero(across), cell = y * 16 + x;
                    if (!match(cell, cell + 1, 1, 0))
                        key.right[y] |= 1u << x;
                    across &= across - 1;
                }
                while (below) {
                    const unsigned x = std::countr_zero(below), cell = y * 16 + x;
                    if (!match(cell, cell + 16, 0, 1))
                        key.down[y] |= 1u << x;
                    below &= below - 1;
                }
            }
            return key;
        }
    };
    static_assert(sizeof(FacePlane) == 96);

    // Exact edge masks let different materials reuse the same topology.
    class GreedyJobs {
        struct Slot {
            FacePlane key{};
            RectanglePlan plan;
        };
        std::array<Slot, 2048> slots{};
        std::array<FacePlane, 512> requests{};
        std::array<FaceMask16, 2048> recent{};
        std::mutex lock;
        unsigned count = 0;
        std::atomic<bool> active{false};

        Slot& Find(const FacePlane& key) {
            uint32_t hash = 2166136261u;
            for (unsigned i = 0; i < 16; ++i) {
                hash = (hash ^ (key.cells[i] | uint32_t(key.right[i]) << 16)) * 16777619u;
                hash = (hash ^ key.down[i]) * 16777619u;
            }
            return slots[(hash ^ (hash >> 16)) % slots.size()];
        }

    public:
        // Written out, so that it is no constant expression: MSVC runs out of memory when it works out the
        // tables in every file that includes this one.
        GreedyJobs() {}

        void Enable(bool enabled) {
            std::lock_guard guard(lock);
            count = 0;
            recent.fill({});
            for (auto& s : slots) {
                s.key = {};
                s.plan.count = 0;
            }
            active.store(enabled);
        }

        unsigned Drain(std::span<FacePlane> out) {
            std::unique_lock guard(lock, std::try_to_lock);
            if (!guard)
                return 0;
            const unsigned n = std::min<unsigned>(count, out.size());
            count -= n;
            std::copy_n(requests.begin() + count, n, out.begin());
            return n;
        }

        static bool Decode(const FacePlane& key, const uint32_t* words, RectanglePlan& plan) {
            auto remaining = key.cells;
            if (!words[0] || words[0] > 256)
                return false;
            plan.count = words[0];
            for (unsigned i = 0; i < plan.count; ++i) {
                const auto v = (words[1 + i / 2] >> (16 * (i % 2))) & 65535u;
                const unsigned x = v & 15, y = (v >> 4) & 15, w = 1 + ((v >> 8) & 15), h = 1 + (v >> 12);
                if (x + w > 16 || y + h > 16)
                    return false;
                const unsigned mask = ((1u << w) - 1) << x;
                for (unsigned j = y; j < y + h; ++j) {
                    if ((remaining[j] & mask) != mask || (key.right[j] & mask & (mask >> 1)) ||
                        (j + 1 < y + h && (key.down[j] & mask)))
                        return false;
                    remaining[j] &= static_cast<uint16_t>(~mask);
                }
                plan.rectangles[i] = {uint16_t(v & 255), uint8_t(w), uint8_t(h)};
            }
            return remaining == FaceMask16{};
        }

        bool Publish(const FacePlane& key, const uint32_t* data) {
            RectanglePlan best;
            if (!Decode(key, data, best))
                return false;
            std::lock_guard guard(lock);
            auto& s = Find(key);
            if (s.key == key)
                s.plan = best;
            return true;
        }

        template <class Match> RectanglePlan Build(const FaceMask16& cells, Match match) {
            if (!active.load(std::memory_order_relaxed))
                return GreedyRectangles(cells, match);
            bool repeated = false;
            {
                uint32_t hash = 2166136261u;
                for (auto row : cells)
                    hash = (hash ^ row) * 16777619u;
                std::unique_lock guard(lock, std::try_to_lock);
                if (guard) {
                    auto& last = recent[(hash ^ (hash >> 16)) % recent.size()];
                    repeated = last == cells;
                    last = cells;
                }
            }
            if (!repeated)
                return GreedyRectangles(cells, match);
            const auto key = FacePlane::Make(cells, match);
            RectanglePlan plan;
            {
                std::unique_lock guard(lock, std::try_to_lock);
                if (guard && active.load(std::memory_order_relaxed)) {
                    auto& s = Find(key);
                    if (s.key == key) {
                        plan.count = s.plan.count;
                        std::copy_n(s.plan.rectangles.begin(), plan.count, plan.rectangles.begin());
                    } else if (count < requests.size()) {
                        s.key = requests[count++] = key;
                        s.plan.count = 0;
                    }
                }
            }
            if (!plan.count)
                return GreedyRectangles(cells, match);
            for (unsigned i = 0; i < plan.count; ++i) {
                const auto r = plan.rectangles[i];
                for (int y = 0; y < r.height; ++y)
                    for (int x = 0; x < r.width; ++x)
                        if ((x || y) && !match(r.cell, r.cell + y * 16 + x, x, y))
                            return GreedyRectangles(cells, match);
            }
            return plan;
        }
    };
    inline GreedyJobs greedyJobs;
}
