#pragma once
#include <cstdint>
#include <cstring>

namespace perlin::gpu {
    // The horizontal bounds are completely determined by the integer
    // chunk coordinates and the original side length (including LODs).
    struct TerrainWire {
        float minY, maxY;
        uint32_t first, bucket;
        uint32_t faces[7], flags;
        int32_t chunkX, chunkZ;
        float side;
        uint32_t cave;

        template <class Record>
        static TerrainWire Pack(const Record& r) {
            TerrainWire result{r.minY, r.maxY, r.first, r.bucket, {}, r.flags, r.chunkX, r.chunkZ, r.side, ~0u};
            std::memcpy(result.faces, r.faces, sizeof(result.faces));
            // Missing connectivity must retain the geometry. The top slot
            // is reserved so no valid (slot, bit) aliases the sentinel.
            if (r.caveSlot < 0x07ffffffu && r.caveBit < 32)
                result.cave = (r.caveSlot << 5) | r.caveBit;
            return result;
        }
    };
    static_assert(sizeof(TerrainWire) == 64);
}
