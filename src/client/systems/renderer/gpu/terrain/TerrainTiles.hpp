#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>

namespace perlin::gpu {
    // One 48-byte binding for 32 records. Each group of eight owns a
    // complete box and occupancy byte. A zero extent disables rejection.
    struct TerrainTile {
        uint32_t x[4], z[4], y[4];

        uint32_t Live() const {
            return (y[0] >> 24) | ((y[1] >> 24) << 8) | ((y[2] >> 24) << 16) | (y[3] & 0xff000000u);
        }

        static uint32_t PackAxis(float low, float high) {
            if (!(low >= -33554432.f && low < 33554432.f && high >= low && high < 33554432.f))
                return 0;
            const int origin = static_cast<int>(std::floor(low));
            const int end = static_cast<int>(std::ceil(high));
            const unsigned span = std::max(1, (end - origin + 7) / 8);
            if (span > 63)
                return 0;
            return uint32_t(origin + 33554432) | (span << 26);
        }
    };
    static_assert(sizeof(TerrainTile) == 48);

    template <class Record> TerrainTile BuildTerrainTile(std::span<const Record> records) {
        TerrainTile tile{};
        for (unsigned g = 0; g < 4; ++g) {
            const size_t end = std::min<size_t>(records.size(), 8 * (g + 1));
            float x0 = 0, y0 = 0, z0 = 0, x1 = 0, y1 = 0, z1 = 0;
            uint32_t live = 0;
            bool valid = true;
            for (size_t i = 8 * g; i < end; ++i) {
                const auto& r = records[i];
                if (r.bucket == ~0u)
                    continue;
                valid &= r.minX <= r.maxX && r.minZ <= r.maxZ && r.minY <= r.maxY;
                x0 = live ? std::min(x0, r.minX) : r.minX;
                z0 = live ? std::min(z0, r.minZ) : r.minZ;
                y0 = live ? std::min(y0, r.minY) : r.minY;
                x1 = live ? std::max(x1, r.maxX) : r.maxX;
                z1 = live ? std::max(z1, r.maxZ) : r.maxZ;
                y1 = live ? std::max(y1, r.maxY) : r.maxY;
                live |= 1u << (i % 8);
            }
            tile.y[g] = live << 24;
            if (!live || !valid || !(y0 >= -2048 && y1 <= 2047))
                continue;
            tile.x[g] = TerrainTile::PackAxis(x0, x1);
            tile.z[g] = TerrainTile::PackAxis(z0, z1);
            tile.y[g] |= uint32_t(int(std::floor(y0)) + 2048) |
                         (uint32_t(int(std::ceil(y1)) + 2048) << 12);
        }
        return tile;
    }
}
