#include "client/systems/gfx/GreedyJobs.hpp"
#include <cassert>
#include <cstdio>
#include <random>

using namespace perlin::mesh;

// Independent model of the eight orientations. Check the output using the
// production decoder, including coverage and all internal shading boundaries.
static unsigned Cell(unsigned dir, unsigned x, unsigned y) {
    if (dir & 1) x = 15 - x;
    if (dir & 2) y = 15 - y;
    return dir & 4 ? x * 16 + y : y * 16 + x;
}

static auto Model(const FacePlane& key, unsigned dir) {
    std::array<uint32_t, 129> output{};
    FaceMask16 rows{}, across{}, down{};
    auto edge = [&](unsigned a, unsigned b) {
        const unsigned i = std::min(a, b);
        return ((a / 16 == b / 16 ? key.right : key.down)[i / 16] >> (i % 16)) & 1u;
    };
    for (unsigned y = 0; y < 16; ++y)
        for (unsigned x = 0; x < 16; ++x) {
            const unsigned i = Cell(dir, x, y);
            rows[y] |= ((key.cells[i / 16] >> (i % 16)) & 1u) << x;
            if (x < 15) across[y] |= edge(i, Cell(dir, x + 1, y)) << x;
            if (y < 15) down[y] |= edge(i, Cell(dir, x, y + 1)) << x;
        }
    for (unsigned y = 0; y < 16; ++y) {
        while (rows[y]) {
            const unsigned x = std::countr_zero(rows[y]);
            const unsigned w = std::countr_zero(~(unsigned(rows[y]) >> x) | ((unsigned(across[y]) >> x) << 1));
            const unsigned mask = ((1u << w) - 1u) << x;
            unsigned h = 0;
            for (unsigned k = y; k < 16; ++k) {
                if ((rows[k] & mask) != mask || (across[k] & mask & (mask >> 1)))
                    break;
                rows[k] &= ~mask;
                ++h;
                if (down[k] & mask)
                    break;
            }
            assert(h && w && output[0] < 256);
            const unsigned a = Cell(dir, x, y), b = Cell(dir, x + w - 1, y + h - 1);
            const auto x0 = std::min(a % 16, b % 16), y0 = std::min(a / 16, b / 16);
            const auto dx = std::max(a % 16, b % 16) - x0, dy = std::max(a / 16, b / 16) - y0;
            const unsigned n = output[0]++;
            output[1 + n / 2] |= (x0 | (y0 << 4) | (dx << 8) | (dy << 12)) << (16 * (n % 2));
        }
    }
    RectanglePlan plan;
    assert(GreedyJobs::Decode(key, output.data(), plan));
    return output;
}

int main() {
    std::mt19937 rng(9070);
    greedyJobs.Enable(true);
    std::array<FacePlane, 128> jobs{};
    unsigned saved = 0;
    for (unsigned trial = 0; trial < 10000; ++trial) {
        FaceMask16 rows{};
        for (auto& row : rows)
            row = rng();
        if (trial == 0 || trial == 1)
            rows.fill(0xffff);
        std::array<unsigned, 256> material{};
        for (unsigned i = 0; i < 256; ++i)
            material[i] = trial == 0 ? i : trial % 3 ? 0 : rng() % 3;
        auto match = [&](int a, int b, int, int) { return material[a] == material[b]; };
        const auto key = FacePlane::Make(rows, match);
        greedyJobs.Build(rows, match);
        if (!greedyJobs.Drain(jobs)) {
            greedyJobs.Build(rows, match);
            assert(greedyJobs.Drain(jobs) == 1);
        }
        assert(jobs[0] == key);
        auto best = Model(key, 0);
        unsigned axes = best[0];
        for (unsigned dir = 1; dir < 8; ++dir) {
            const auto plan = Model(key, dir);
            if (dir == 4)
                axes = std::min(axes, plan[0]);
            if (plan[0] < best[0])
                best = plan;
        }
        saved += axes - best[0];
        assert(greedyJobs.Publish(key, best.data()));
        auto plan = greedyJobs.Build(rows, match);
        assert(plan.count == best[0]);
        for (unsigned i = 0; i < plan.count; ++i) {
            const auto r = plan.rectangles[i];
            for (unsigned y = 0; y < r.height; ++y)
                for (unsigned x = 0; x < r.width; ++x)
                    assert(material[r.cell] == material[r.cell + y * 16 + x]);
        }
        if (trial == 0) {
            assert(best[0] == 256);
            best[0] = 1;
            best[1] = 0xff00;
            assert(!greedyJobs.Publish(key, best.data()));
        }
        best[0] = 257;
        assert(!greedyJobs.Publish(key, best.data()));
    }
    greedyJobs.Enable(false);
    printf("80000 greedy orientations passed, %u fewer quads than two orientations\n", saved);
}
