#include "client/systems/gfx/Tessellator.hpp"
#include "client/systems/renderer/gpu/terrain/NearStreamGrid.hpp"
#include "client/systems/renderer/gpu/terrain/NearStreamPlan.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>
#include <vector>

namespace {
    using Clock = std::chrono::steady_clock;
    using namespace perlin;
    using namespace perlin::gpu;

    void Report(const char* name, std::vector<double>& times, uint64_t count) {
        std::sort(times.begin(), times.end());
        std::printf("%s count %llu, median %.3f us, p99 %.3f us\n", name,
                    static_cast<unsigned long long>(count), times[times.size() / 2],
                    times[times.size() * 99 / 100]);
    }

    void Tessellate() {
        Tessellator t;
        std::mt19937 rng(89);
        const float c[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
        constexpr float lo = (1.0f / 32) / 128, hi = (31.0f / 32) / 128;
        const float uv[4][2] = {{lo, lo}, {lo, hi}, {hi, hi}, {hi, lo}};
        std::vector<double> times;
        uint64_t emitted = 0;
        for (int n = 0; n < 20000; ++n) {
            t.Begin();
            t.EnterSection(0);
            for (int z = 0; z < 16; ++z) {
                for (int x = 0; x < 16; ++x) {
                    if (n % 3 && rng() % 100 >= unsigned(50 + n % 50))
                        continue;
                    const float a = float(x), b = float(z);
                    const float v[4][3] = {{a, 0, b}, {a, 0, b + 1}, {a + 1, 0, b + 1}, {a + 1, 0, b}};
                    t.AddQuad(v, c, uv, false, 0, 15);
                }
            }
            const auto start = Clock::now();
            t.End();
            times.push_back(std::chrono::duration<double, std::micro>(Clock::now() - start).count());
            emitted += t.Vertices().size() / 4;
        }
        Report("Tessellator::End quads", times, emitted);
    }

    void PlanCells() {
        std::vector<RecordBlock> blocks;
        blocks.reserve(40000);
        NearStreamGrid<RecordBlock> grid;
        for (int x = -96; x <= 96; ++x) {
            for (int z = -96; z <= 96; ++z) {
                if (x * x + z * z > 96 * 96)
                    continue;
                auto& b = blocks.emplace_back();
                b.lo = {float(x * 16), 0, float(z * 16)};
                b.hi = {b.lo[0] + 16, 128, b.lo[2] + 16};
                b.size = 1;
                b.runs[0] = {0, 1, unsigned((x + 96) / 4), 7};
                grid.Add(b);
            }
        }
        NearStreamPlan plan;
        float planes[6][4] = {{1, 0, 0, 0}, {0, 0, 1, 0}, {-1, 0, 0, 1400},
                              {0, 0, -1, 1400}, {0, 1, 0, 20}, {0, -1, 0, 160}};
        for (int moving : {0, 1}) {
            std::vector<double> times;
            uint64_t sum = 0;
            for (int i = 0; i <= 5000; ++i) {
                planes[0][3] = float(moving * (i % 512));
                const auto start = Clock::now();
                plan.LimitByCells(grid, planes, 60);
                for (unsigned b = 0; b < 60; ++b)
                    sum += plan.VisibleLimit(b, UINT32_MAX);
                if (i)
                    times.push_back(std::chrono::duration<double, std::micro>(Clock::now() - start).count());
            }
            Report(moving ? "Moving plane" : "Static plane", times, sum);
        }
    }
}

int main() {
    Tessellate();
    PlanCells();
}
