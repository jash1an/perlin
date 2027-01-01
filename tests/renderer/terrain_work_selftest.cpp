#include "render/chunk/GreedyRectangles.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainVertexPacking.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainWorkPolicy.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainIndexPattern.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainReplay.hpp"
#include <gtest/gtest.h>
#include <cmath>
#include <limits>
#include <random>
using namespace perlin;
using namespace perlin::gpu;
TEST(TerrainWork, MetalReplayOnlyTrialsSmallerViewsWithGpuTiming) {
    constexpr uint64_t pixels = 2560 * 1440;
    EXPECT_TRUE(TerrainReplay::CanTimeMetal(300, pixels, true));
    EXPECT_FALSE(TerrainReplay::CanTimeMetal(300, pixels, false));
    EXPECT_FALSE(TerrainReplay::CanTimeMetal(127, 720 * 480, true));
    EXPECT_FALSE(TerrainReplay::CanTimeMetal(200, pixels, true));
    EXPECT_FALSE(TerrainReplay::CanTimeMetal(TerrainReplay::metalProbeChunks, pixels, true));
}
TEST(TerrainWork, OnlyRepeatedSlowCaptureSubmitsChangeSelectionForThisView) {
    using Action = TerrainReplay::Action;
    TerrainReplay replay;
    TerrainReplay::Scene scene;
    TerrainReplay::Lighting light;
    for (int i = 0; i < 32 && !replay.CanCapture(); ++i)
        replay.Select(scene, light);
    auto refresh = [&](double ms) {
        ASSERT_TRUE(replay.CanCapture());
        replay.Captured();
        ASSERT_TRUE(replay.CapturePending());
        replay.ObserveGpuSubmit(ms);
        replay.EndFrame(true);
        ASSERT_FALSE(replay.CapturePending());
        ASSERT_EQ(replay.Select(scene, light), Action::Replay);
        replay.ObserveGpuSubmit(20.0); // Unrelated submit while drawing the cached image.
        ++light.atlas;
        for (int i = 0; i < 8 && !replay.CanCapture(); ++i)
            replay.Select(scene, light);
        ASSERT_TRUE(replay.CanCapture());
    };
    refresh(7);
    refresh(8);
    for (int i = 0; i < 64; ++i)
        refresh(0.1);
    refresh(6);
    refresh(5.9);
    refresh(10);
    EXPECT_FALSE(replay.PreferCpuRefresh());
    refresh(12);
    EXPECT_TRUE(replay.PreferCpuRefresh());
    scene.camera[0] += 1;
    EXPECT_EQ(replay.Select(scene, light), Action::Draw);
    for (int i = 0; i < 32 && !replay.CanCapture(); ++i)
        replay.Select(scene, light);
    EXPECT_TRUE(replay.CanCapture());
    EXPECT_FALSE(replay.PreferCpuRefresh());
}
TEST(TerrainWork, RetiredCaptureOnlyCountsOnceAndNeedsFrequentReuse) {
    using Action = TerrainReplay::Action;
    TerrainReplay replay;
    TerrainReplay::Scene scene;
    TerrainReplay::Lighting light;
    auto refresh = [&](int repeats, double wait, double submit = 0.1) {
        ++light.atlas;
        for (int i = 0; i < 32; ++i) {
            if (replay.Select(scene, light) == Action::Capture)
                break;
            replay.EndFrame(true);
        }
        ASSERT_TRUE(replay.CanCapture());
        replay.Captured();
        replay.ObserveGpuSubmit(0.1, 2);
        replay.EndFrame(true);
        for (int i = 0; i < repeats; ++i) {
            ASSERT_EQ(replay.Select(scene, light), Action::Replay);
            EXPECT_EQ(replay.WaitingForCapture(), i < 2);
            replay.ObserveReplay(i < 2 ? wait : 10.0, i < 2 ? submit : 10.0);
            replay.EndFrame(true);
        }
    };
    for (int i = 0; i < 5; ++i)
        refresh(16, 0.1);
    refresh(16, 8, 8);
    refresh(16, 9);
    ++light.atlas;
    ASSERT_EQ(replay.Select(scene, light), Action::Capture);
    EXPECT_FALSE(replay.PreferCpuRefresh());
    // The third stall is entirely inside a subsequent queue submission.
    refresh(16, 0.1, 10);
    ++light.atlas;
    ASSERT_EQ(replay.Select(scene, light), Action::Capture);
    EXPECT_TRUE(replay.PreferCpuRefresh());
    // Straddle the entry threshold for a few updates. A short cluster
    // should not switch paths twice while the camera remains still.
    for (int i = 0; i < 4; ++i)
        refresh(3, 10);
    auto afterBurst = replay;
    auto nextLight = light;
    ++nextLight.atlas;
    ASSERT_EQ(afterBurst.Select(scene, nextLight), Action::Capture);
    EXPECT_TRUE(afterBurst.PreferCpuRefresh());
    for (int i = 0; i < 6; ++i)
        refresh(3, 10);
    ++light.atlas;
    ASSERT_EQ(replay.Select(scene, light), Action::Capture);
    EXPECT_FALSE(replay.PreferCpuRefresh());
    replay.EndFrame(false);
    EXPECT_FALSE(replay.WaitingForCapture());
}
TEST(TerrainWork, StalledRefreshSurvivesAdjacentEditsButNeverReplaysStalePixels) {
    using Action = TerrainReplay::Action;
    TerrainReplay replay;
    TerrainReplay::Scene scene;
    TerrainReplay::Lighting light;
    for (int i = 0; i < 32 && !replay.CanCapture(); ++i)
        replay.Select(scene, light);
    for (int update = 0; update < 3; ++update) {
        ASSERT_TRUE(replay.CanCapture());
        EXPECT_FALSE(replay.PreferCpuRefresh());
        replay.Captured();
        replay.ObserveGpuSubmit(0.1, 2);
        replay.EndFrame(true);
        for (int i = 0; i < 32; ++i) {
            ASSERT_EQ(replay.Select(scene, light), Action::Replay);
            EXPECT_FALSE(replay.PreferCpuRefresh());
            replay.ObserveReplay(2.5, 2.0);
            replay.EndFrame(true);
        }
        ++light.atlas;
        ASSERT_EQ(replay.Select(scene, light), Action::Capture);
    }
    ASSERT_TRUE(replay.PreferCpuRefresh());
    replay.Captured();
    replay.EndFrame(true);
    ++light.lightmap;
    for (int i = 0; i < 3; ++i) {
        ASSERT_EQ(replay.Select(scene, light), Action::Draw);
        ASSERT_FALSE(replay.CanCapture());
        EXPECT_TRUE(replay.PreferCpuRefresh());
        replay.EndFrame(true);
    }
    EXPECT_EQ(replay.Select(scene, light), Action::Capture);
    EXPECT_TRUE(replay.PreferCpuRefresh());
    scene.camera[0] += 0.01f;
    EXPECT_EQ(replay.Select(scene, light), Action::Draw);
    EXPECT_FALSE(replay.PreferCpuRefresh());
}
TEST(TerrainWork, ReplayNeedsSubmittedMatchingColorAndDepth) {
    using Action = TerrainReplay::Action;
    TerrainReplay::Scene scene;
    TerrainReplay::Lighting light;
    TerrainReplay replay;
    auto warm = [&] {
        for (int i = 0; i < 32; ++i) {
            if (replay.Select(scene, light) == Action::Capture) {
                replay.Captured();
                return true;
            }
        }
        return false;
    };
    ASSERT_TRUE(warm());
    replay.EndFrame(false);
    EXPECT_EQ(replay.Select(scene, light), Action::Draw);
    ASSERT_TRUE(warm());
    replay.EndFrame(true);
    EXPECT_EQ(replay.Select(scene, light), Action::Replay);
    for (int i = 0; i < 64; ++i) {
        ++light.atlas;
        EXPECT_NE(replay.Select(scene, light), Action::Replay);
    }
    // Recover quickly after a tick. Continuously changing inputs never
    // spend a pass capturing an image that can't be reused.
    EXPECT_EQ(replay.Select(scene, light), Action::Draw);
    EXPECT_EQ(replay.Select(scene, light), Action::Draw);
    EXPECT_EQ(replay.Select(scene, light), Action::Capture);
    replay.Captured();
    replay.EndFrame(true);
    const auto invalidate = [&](auto change) {
        ASSERT_EQ(replay.Select(scene, light), Action::Replay);
        change();
        EXPECT_NE(replay.Select(scene, light), Action::Replay);
        ASSERT_TRUE(warm());
        replay.EndFrame(true);
    };
    invalidate([&] {
        ++light.lightmap;
    });
    for (float& component : light.fog)
        invalidate([&] {
            component = std::nextafter(component, 1.0f);
        });
    invalidate([&] {
        ++scene.mesh;
    });
    invalidate([&] {
        ++scene.cave;
    });
    invalidate([&] {
        ++scene.radius;
    });
    invalidate([&] {
        scene.cavesEnabled = true;
    });
    invalidate([&] {
        scene.planes[17] = 1.0f;
    });
    invalidate([&] {
        scene.camera[0] = 0.00001f;
    });
    invalidate([&] {
        scene.projection[11] = 0.00001f;
    });
    invalidate([&] {
        replay.Invalidate();
    });
}

TEST(TerrainWork, ReplayTracksEditsSeparatelyFromCameraMotion) {
    using Action = TerrainReplay::Action;
    TerrainReplay replay;
    TerrainReplay::Scene scene;
    unsigned hits = 0;
    for (unsigned frame = 0; frame < 360; ++frame) {
        scene.mesh = frame / 6;
        scene.cave = frame / 12;
        const auto action = replay.Select(scene, {});
        if (action == Action::Capture)
            replay.Captured();
        if (action == Action::Replay) {
            EXPECT_NE(frame % 6, 0u);
            ++hits;
        }
        replay.EndFrame(true);
    }
    EXPECT_GT(hits, 270u);
    for (int frame = 0; frame < 30; ++frame) {
        ++scene.cave;
        const auto action = replay.Select(scene, {});
        EXPECT_NE(action, Action::Replay);
        if (frame > 0)
            EXPECT_EQ(action, Action::Draw);
        replay.EndFrame(true);
    }
    for (int frame = 0; frame < 30; ++frame) {
        scene.camera[0] += 0.001f;
        EXPECT_EQ(replay.Select(scene, {}), Action::Draw);
        replay.EndFrame(true);
    }
}

TEST(TerrainWork, ReplayAvoidsRecapturingShortAnimationTicks) {
    using Action = TerrainReplay::Action;
    for (const int interval : {1, 2, 3, 4, 6, 12}) {
        TerrainReplay replay;
        TerrainReplay::Lighting light;
        int captures = 0, hits = 0;
        for (int i = 0; i < 600; ++i) {
            light.atlas = i / interval;
            const auto action = replay.Select({}, light);
            if (action == Action::Capture) {
                ++captures;
                replay.Captured();
            } else if (action == Action::Replay) {
                EXPECT_NE(i % interval, 0);
                ++hits;
            }
            replay.EndFrame(true);
        }
        if (interval <= 3) {
            EXPECT_EQ(captures, 0);
            EXPECT_EQ(hits, 0);
        } else {
            EXPECT_GT(hits, 2 * captures);
        }
    }
}

TEST(TerrainWork, GreedyRectanglesCoverEveryCell) {
    std::mt19937 random(8675309);
    unsigned long long baseline = 0, optimized = 0;
    unsigned improved = 0;
    for (int trial = 0; trial < 20000; ++trial) {
        std::array<uint16_t, 16> cells{};
        std::array<int, 256> material{};
        for (int i = 0; i < 256; ++i) {
            if (random() % 100 < unsigned(35 + trial % 65))
                cells[i / 16] |= uint16_t(1u << (i % 16));
            material[i] = (trial % 3 == 0) ? int(random() % 3) : (trial % 3 == 1 ? i / 64 : 0);
        }
        auto same = [&](int a, int b, int, int) {
            return material[a] == material[b];
        };
        const auto old = mesh::GreedyRectangles(cells, same, false);
        const auto next = mesh::GreedyRectangles(cells, same, true);
        ASSERT_LE(next.count, old.count);
        auto pending = cells;
        for (unsigned i = 0; i < next.count; ++i) {
            const auto r = next.rectangles[i];
            const int x = r.cell % 16, y = r.cell / 16;
            ASSERT_TRUE(r.width);
            ASSERT_TRUE(r.height);
            ASSERT_LE(x + r.width, 16);
            ASSERT_LE(y + r.height, 16);
            for (int dy = 0; dy < r.height; ++dy)
                for (int dx = 0; dx < r.width; ++dx) {
                    const unsigned bit = 1u << (x + dx);
                    ASSERT_TRUE(pending[y + dy] & bit);
                    ASSERT_TRUE(same(r.cell, (y + dy) * 16 + x + dx, dx, dy));
                    pending[y + dy] &= static_cast<uint16_t>(~bit);
                }
        }
        for (auto r : pending)
            ASSERT_FALSE(r);
        baseline += old.count;
        optimized += next.count;
        improved += next.count < old.count;
    }
    EXPECT_TRUE(improved);
}

TEST(TerrainWork, HalfFloats) {
    for (unsigned h = 0; h < 65536; ++h) {
        const int e = (h >> 10) & 31, frac = h & 1023;
        if (e == 31)
            continue;
        float f = e == 0 ? std::ldexp(float(frac), -24) : std::ldexp(float(1024 + frac), e - 25);
        if (h & 0x8000)
            f = -f;
        uint16_t result = 0;
        ASSERT_TRUE(ExactHalf(f, result));
        ASSERT_EQ(result, h);
    }
    Vertex v{};
    v.x = 123.75f;
    v.y = -3.f;
    v.z = 17.f;
    v.rgba = 0x12345678u;
    v.u = 1.25f;
    v.v = 16.f;
    v.light = 0x10203040u;
    std::array<uint8_t, 24> bytes{};
    EXPECT_TRUE(HalfUv(v));
    PackHalfUv(v, bytes.data());
    uint16_t uv[2];
    uint32_t light;
    std::memcpy(uv, bytes.data() + 16, 4);
    std::memcpy(&light, bytes.data() + 20, 4);
    EXPECT_FALSE(std::memcmp(&v, bytes.data(), 16));
    EXPECT_EQ(uv[0], 0x3d00);
    EXPECT_EQ(uv[1], 0x4c00);
    EXPECT_EQ(light, v.light);
    for (float x : {.1f, 65536.f, std::numeric_limits<float>::infinity(),
                    std::numeric_limits<float>::quiet_NaN(), 0x1p-25f}) {
        uint16_t h = 0;
        ASSERT_FALSE(ExactHalf(x, h));
    }
    v.u = 0x1p-24f;
    EXPECT_FALSE(HalfUv(v));
    EXPECT_FALSE(TerrainOcclusionWorthwhile(true, false, 239999, 1280, 720));
    EXPECT_TRUE(TerrainOcclusionWorthwhile(true, false, 307200, 1280, 720));
    EXPECT_TRUE(TerrainOcclusionWorthwhile(true, true, 240000, 1280, 720));
    EXPECT_FALSE(TerrainOcclusionWorthwhile(true, true, 200000, 1280, 720));
    EXPECT_FALSE(TerrainOcclusionWorthwhile(false, true, 5000000, 0, 720));
}

TEST(TerrainWork, SparseDiscreteViewsAvoidAnUnprofitableDepthPyramid) {
    EXPECT_FALSE(TerrainOcclusionWorthwhile(false, false, 119999, 960, 540));
    EXPECT_TRUE(TerrainOcclusionWorthwhile(false, false, 120000, 960, 540));
    EXPECT_FALSE(TerrainOcclusionWorthwhile(false, false, 259199, 1920, 1080));
    EXPECT_TRUE(TerrainOcclusionWorthwhile(false, false, 259200, 1920, 1080));
    EXPECT_TRUE(TerrainOcclusionWorthwhile(false, true, 194400, 1920, 1080));
    EXPECT_FALSE(TerrainOcclusionWorthwhile(false, true, 194399, 1920, 1080));
    EXPECT_FALSE(TerrainOcclusionWorthwhile(false, true, 259200, 3840, 2160));
}

TEST(TerrainWork, LocalRunsMatchTheGlobalIndices) {
    std::mt19937 random(8675309);

    constexpr unsigned corners[] = {0, 1, 2, 0, 2, 3};
    for (unsigned trial = 0; trial < 20000; ++trial) {
        uint32_t first = (random() % 1000000) * 6u;
        uint32_t total = 0, commands = 0;
        const uint32_t runs = 1u + random() % 4;
        for (uint32_t run = 0; run < runs; ++run) {
            uint32_t count = (1u + random() % 100000) * 6u;
            total += count;
            const uint32_t expected = LocalRunCount(count);
            uint32_t emitted = 0;
            while (count) {
                const uint32_t n = LocalRunLength(count), base = LocalVertexBase(first);
                ASSERT_FALSE(n % 6);
                ASSERT_LE(n, kLocalIndexCount);
                ASSERT_FALSE(base % 4);
                // Check both end quads, and a random interior quad.
                for (uint32_t q : {0u, n / 6 - 1, uint32_t(random() % (n / 6))}) {
                    for (unsigned corner : corners) {
                        const uint32_t local = q * 4 + corner;
                        ASSERT_LT(local, 65535);
                        ASSERT_EQ(base + uint16_t(local), (first / 6 + q) * 4 + corner);
                    }
                }
                first += n;
                count -= n;
                ++emitted;
            }
            ASSERT_EQ(emitted, expected);
            commands += emitted;
            first += (random() % 16) * 6;
        }
        ASSERT_LE(commands, LocalRunBound(total, runs));
    }
}
