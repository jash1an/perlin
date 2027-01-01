#include "client/systems/renderer/chunk/VisibleLayer.hpp"
#include "client/systems/renderer/chunk/ExposedCells.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainTiles.hpp"
#include "client/systems/renderer/gpu/terrain/DepthPyramidPlan.hpp"
#include "client/systems/renderer/gpu/device/SecondaryProbe.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainPlan.hpp"
#include <conduit/indirect_policy.hpp>
#include "render/chunk/GreedyMesher.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include <cassert>
#include <random>
#include <cstdio>

using namespace perlin;
using namespace perlin::gpu;

namespace {
    struct Record {
        float minX, minY, minZ;
        uint32_t first;
        float maxX, maxY, maxZ;
        uint32_t bucket, rest[12];
    };

    void CheckRows(std::mt19937& rng) {
        std::array<uint8_t, 972> solid{};
        uint16_t row[16]{};
        auto* center = solid.data() + 343;
        for (unsigned trial = 0; trial < 50000; ++trial) {
            for (auto& v : solid)
                v = rng() % 100 < trial % 101;
            unsigned expected = 0, filled = 0;
            for (int i = 0; i < 16; ++i) {
                row[i] = rng() % 3 ? static_cast<uint16_t>(rng()) : 0;
                bool hidden = true;
                for (int delta : {0, 1, -1, 18, -18, 324, -324})
                    hidden &= center[i + delta] != 0;
                if (row[i]) {
                    filled |= 1u << i;
                    if (!hidden)
                        expected |= 1u << i;
                }
            }
            assert(mesh_detail::ExposedCells(row, center) == expected);
            assert(mesh_detail::ExposedCells(row, nullptr) == filled);
        }
    }

    void CheckTiles(std::mt19937& rng) {
        Record records[32]{};
        for (unsigned test = 0; test < 10000; ++test) {
            const auto count = test % 33;
            for (unsigned i = 0; i < count; ++i) {
                auto& r = records[i];
                r.bucket = rng() % 4 ? 1 : ~0u;
                r.minX = float((i / 8) * 1024 + rng() % 192) + (test % 2 ? -29999000.f : -900.5f);
                r.minZ = float(rng() % 128) + (test % 2 ? 29999000.f : 0.25f);
                r.minY = float(int(rng() % 384) - 64);
                r.maxX = r.minX + 16;
                r.maxY = r.minY + 16;
                r.maxZ = r.minZ + 16;
            }
            const auto t = BuildTerrainTile(std::span<const Record>(records, count));
            for (unsigned i = 0; i < 32; ++i) {
                const auto& r = records[i];
                const bool live = i < count && r.bucket != ~0u;
                assert(bool(t.Live() & (1u << i)) == live);
                if (!live)
                    continue;
                unsigned g = i / 8;
                const auto check = [](uint32_t packed, float lo, float hi) {
                    const int start = int(packed & 0x3ffffffu) - 33554432;
                    const int size = int(packed >> 26) * 8;
                    assert(size > 0 && float(start) <= lo && float(start + size) >= hi);
                };
                check(t.x[g], r.minX, r.maxX);
                check(t.z[g], r.minZ, r.maxZ);
                assert(int(t.y[g] & 4095u) - 2048 <= r.minY);
                assert(int((t.y[g] >> 12) & 4095u) - 2048 >= r.maxY);
            }
        }
    }

    void CheckMesh(std::mt19937& rng) {
        using namespace render;
        BlockTable table;
        table.Set(1, 3, 21);
        table.Set(2, 3, 22);
        table.Set(3, 2, 23);
        std::array<uint16_t, 4096> data{};
        SectionBlocks section{data.data()};
        SectionNeighbours neighbors;
        neighbors.known = 63;
        std::vector<PackedQuad> quads;
        for (unsigned trial = 0; trial < 120; ++trial) {
            for (auto& v : data)
                v = trial % 3 ? rng() % 4 : 1;
            auto mask = ComputeFaceMask(section, neighbors, table);
            quads.clear();
            GreedyMesh(section, mask, table, {}, quads);
            if (trial % 3 == 0)
                assert(quads.size() == 6);
            unsigned cells = 0;
            for (auto q : quads) {
                const int axis = AxisOf(q.FaceIndex());
                const int depth = axis == 0 ? q.X() : axis == 1 ? q.Y() : q.Z();
                for (int i = 0; i < q.W(); ++i)
                    for (int j = 0; j < q.H(); ++j) {
                        const int a = (axis == 0 ? q.Y() : q.X()) + i;
                        const int b = (axis == 2 ? q.Y() : q.Z()) + j;
                        assert(a < 16 && b < 16);
                        int x, y, z;
                        ColumnCoords(axis, a, b, depth, x, y, z);
                        assert(q.Tile() == table.Tile(section.At(x, y, z), q.FaceIndex()));
                        auto& bits = mask.vis[q.FaceIndex()][b * 16 + a];
                        assert(bits & (1u << depth));
                        bits ^= uint16_t(1u << depth);
                        ++cells;
                    }
            }
            assert(cells == mask.faceCount);
        }
    }
}

static void CheckTessellator() {
    std::array<uint16_t, 16> cells{};
    for (int z = 0; z < 2; ++z)
        cells[z] = 0x000c;
    for (int z = 2; z < 4; ++z)
        cells[z] = 0x003f;
    for (int z = 8; z < 14; ++z)
        cells[z] |= 0x0c00;
    for (int z = 10; z < 12; ++z)
        cells[z] |= 0x0300;
    Tessellator tess;
    tess.Begin();
    tess.EnterSection(0);
    const float c[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
    constexpr float lo = (1.0f / 32) / 128, hi = (31.0f / 32) / 128;
    const float uv[4][2] = {{lo, lo}, {lo, hi}, {hi, hi}, {hi, lo}};
    for (int z = 0; z < 16; ++z) {
        for (int x = 0; x < 16; ++x) {
            if (!(cells[z] & (1u << x)))
                continue;
            const float a = float(x), b = float(z);
            const float v[4][3] = {{a, 0, b}, {a, 0, b + 1}, {a + 1, 0, b + 1}, {a + 1, 0, b}};
            tess.AddQuad(v, c, uv, false, 0, 15);
        }
    }
    tess.End();
    const auto& vertices = tess.Vertices();
    const auto& indices = tess.Indices(RenderLayer::Solid);
    assert(vertices.size() == 16);
    assert(indices.size() == 24);
    assert(tess.MergedAway() == 28);
    auto pending = cells;
    for (size_t i = 0; i < vertices.size(); i += 4) {
        float x0 = vertices[i].x, x1 = x0, z0 = vertices[i].z, z1 = z0;
        for (size_t j = i; j < i + 4; ++j) {
            x0 = std::min(x0, vertices[j].x);
            x1 = std::max(x1, vertices[j].x);
            z0 = std::min(z0, vertices[j].z);
            z1 = std::max(z1, vertices[j].z);
            assert(vertices[j].rgba == 0xffffffffu);
            assert(vertices[j].light == PackLight(0, 15));
        }
        for (int z = int(z0); z < int(z1); ++z)
            for (int x = int(x0); x < int(x1); ++x) {
                const auto bit = uint16_t(1u << x);
                assert(pending[z] & bit);
                pending[z] &= uint16_t(~bit);
            }
    }
    for (const auto row : pending)
        assert(row == 0);
    for (const auto index : indices)
        assert(index < vertices.size());

    for (int mode = 0; mode < 4; ++mode) {
        tess.Begin();
        tess.EnterSection(0);
        for (int x = 0; x < 2; ++x) {
            const float a = float(x);
            const float v[4][3] = {{a, 0, 0}, {a, 0, 1}, {a + 1, 0, 1}, {a + 1, 0, 0}};
            const float dim = mode == 1 && x ? 0.5f : 1.0f;
            const float color[4][3] = {{dim, 1, 1}, {dim, 1, 1}, {dim, 1, 1}, {dim, 1, 1}};
            const float light = mode == 2 && x ? 6.0f : 15.0f;
            const float levels[4][2] = {{0, light}, {0, light}, {0, light}, {0, light}};
            const float ao[4] = {1, 1, 1, (mode == 3 && x) ? 0.25f : 1.0f};
            tess.AddQuad(v, color, uv, false, levels, ao);
        }
        tess.End();
        assert(tess.Vertices().size() == (mode == 0 ? 4u : 8u));
    }
}

int main() {
    CheckTessellator();
    std::mt19937 rng(986);
    CheckRows(rng);
    for (const bool wide : {true, false}) {
        const auto kernel = mesh_detail::PickLayerKernel(wide);
        if (!kernel)
            continue;
        for (unsigned i = 0; i < 10000; ++i) {
            uint8_t solid[972];
            uint16_t cells[324];
            for (auto& b : solid)
                b = rng() % 100 <= i % 100;
            for (auto& c : cells)
                c = rng() % 3 ? static_cast<uint16_t>(rng()) : 0;
            mesh_detail::VisibleLayer layer;
            kernel(cells, solid + 324, layer);
            for (unsigned z = 0; z < 16; ++z) {
                const unsigned offset = z * 18 + 19;
                assert(layer.Row(z) == mesh_detail::ExposedCells(cells + offset, solid + 324 + offset));
            }
        }
    }
    CheckTiles(rng);
    assert(!TerrainTile::PackAxis(-1000, 1000));
    assert(!TerrainTile::PackAxis(12, 11));
    assert(!TerrainTile::PackAxis(0, 1e10f));
    CheckMesh(rng);
    for (unsigned width : {1920, 2560, 3840, 7680}) {
        DepthPyramidPlan plan;
        assert(DepthPyramidPlan::Build(width, width * 9 / 16, UINT64_MAX, plan));
        assert(plan.PackCorners());
        plan.LimitToTwoBatches();
        plan.LimitToTwoBatches(true);
        assert(plan.levels == (width <= 2560 ? 8u : width == 7680 ? 13u : 9u));
    }
    conduit::adapter_info a;
    a.api = conduit::api::vulkan;
    a.type = conduit::adapter_type::discrete;
    a.dedicated_vram = 16ull << 30;
    for (unsigned vendor : {0x1002, 0x10de, 0x8086}) {
        a.vendor_id = vendor;
        auto policy = conduit::choose_indirect_policy(a);
        assert(policy.fuse_depth && policy.entity_cpu < 512);
        assert(!planTerrain({true, true}, {512, false, false, true, true, false, policy.terrain_cpu}).baselineCpu);
    }
    a.luid = 1;
    std::vector<conduit::adapter_info> devices(2, a);
    devices[1].index = 1;
    assert(!SecondaryProbe::Select(devices, a));
    devices[1].luid = 2;
    devices[1].type = conduit::adapter_type::integrated;
    assert(SecondaryProbe::Select(devices, a) == &devices[1]);
    assert(!conduit::choose_indirect_policy(devices[1]).fuse_depth);
    devices[1].usable = false;
    assert(!SecondaryProbe::Select(devices, a));
    std::puts("Row, tile, greedy mesh, depth plan, GPU policy and adapter checks passed");
}
