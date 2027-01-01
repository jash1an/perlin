#include "render/chunk/GreedyMesher.hpp"

#include "render/chunk/GreedyJobs.hpp"
#include <bit>

namespace perlin::render {
    MeshStats GreedyMesh(const SectionBlocks& section, const FaceMask& mask, const BlockTable& table,
                         const FaceKeyFn& extra, std::vector<PackedQuad>& out) {
        MeshStats stats;
        stats.faces = mask.faceCount;
        const size_t first = out.size();
        uint32_t keys[16][16];
        std::array<uint16_t, 16> rows;

        for (int face = 0; face < FaceCount; face++) {
            const int axis = AxisOf(face);
            const auto& vis = mask.vis[static_cast<size_t>(face)];
            unsigned depths = 0;
            for (const auto column : vis)
                depths |= column;
            while (depths) {
                const int depth = std::countr_zero(depths);
                depths &= depths - 1;
                bool any = false;
                for (int q = 0; q < 16; q++) {
                    uint16_t row = 0;
                    for (int p = 0; p < 16; p++) {
                        if (!((vis[static_cast<size_t>(q * 16 + p)] >> depth) & 1))
                            continue;
                        int x, y, z;
                        ColumnCoords(axis, p, q, depth, x, y, z);
                        const uint16_t tile = table.Tile(section.At(x, y, z), face);
                        const uint16_t more = extra ? extra(x, y, z, face) : 0;
                        keys[q][p] = static_cast<uint32_t>(tile) | static_cast<uint32_t>(more) << 16;
                        row = static_cast<uint16_t>(row | (1u << p));
                    }
                    rows[q] = row;
                    any = any || row != 0;
                }
                if (!any)
                    continue;
                const auto plan = mesh::greedyJobs.Build(rows, [&](int a, int b, int, int) {
                    return keys[a / 16][a % 16] == keys[b / 16][b % 16];
                });
                for (unsigned i = 0; i < plan.count; ++i) {
                    const auto rect = plan.rectangles[i];
                    const int p = rect.cell % 16, q = rect.cell / 16;
                    const uint32_t key = keys[q][p];
                    int x, y, z;
                    ColumnCoords(axis, p, q, depth, x, y, z);
                    out.push_back(PackedQuad::Make(x, y, z, rect.width, rect.height, face,
                                                   static_cast<uint16_t>(key),
                                                   static_cast<uint16_t>(key >> 16)));
                }
            }
        }
        stats.quads = static_cast<uint32_t>(out.size() - first);
        return stats;
    }

    QuadCorners CornersOf(const PackedQuad& quad) {
        const int face = quad.FaceIndex();
        const int axis = AxisOf(face);
        const float x = static_cast<float>(quad.X()), y = static_cast<float>(quad.Y()),
                    z = static_cast<float>(quad.Z());
        const float w = static_cast<float>(quad.W()), h = static_cast<float>(quad.H());
        const float plane = Positive(face) ? 1.0f : 0.0f;

        const float pp[4] = {0, w, w, 0};
        const float qq[4] = {0, 0, h, h};

        const bool natural = axis == 1 ? !Positive(face) : Positive(face);
        const int order[2][4] = {{0, 3, 2, 1}, {0, 1, 2, 3}};
        QuadCorners c{};
        for (int i = 0; i < 4; i++) {
            const int k = order[natural ? 1 : 0][i];
            float px = x, py = y, pz = z;
            switch (axis) {
            case 0:
                px += plane;
                py += pp[k];
                pz += qq[k];
                break;
            case 1:
                px += pp[k];
                py += plane;
                pz += qq[k];
                break;
            default:
                px += pp[k];
                py += qq[k];
                pz += plane;
                break;
            }
            c.pos[i][0] = px;
            c.pos[i][1] = py;
            c.pos[i][2] = pz;
            c.uv[i][0] = pp[k];
            c.uv[i][1] = qq[k];
        }
        return c;
    }

    void AppendTriangles(const PackedQuad& quad, uint32_t baseIndex, std::vector<float>& positions,
                         std::vector<float>& uvs, std::vector<uint32_t>& indices) {
        const QuadCorners c = CornersOf(quad);
        for (int i = 0; i < 4; i++) {
            positions.insert(positions.end(), c.pos[i], c.pos[i] + 3);
            uvs.insert(uvs.end(), c.uv[i], c.uv[i] + 2);
        }
        const uint32_t idx[6] = {0, 1, 2, 0, 2, 3};
        for (uint32_t i : idx)
            indices.push_back(baseIndex + i);
    }
}
