#pragma once
#include "util/Env.hpp"
#if __has_include(<conduit/indirect_policy.hpp>)
#include <conduit/indirect_policy.hpp>
#else
#include <conduit/device.hpp>
#endif

namespace perlin::gpu {
#if __has_include(<conduit/indirect_policy.hpp>)
    inline auto IndirectPolicy(const conduit::adapter_info& adapter) {
        static const bool disabled = PERLIN_ENV("PERLIN_NO_INDIRECT_TUNING") != nullptr;
        return disabled ? conduit::indirect_policy{} : conduit::choose_indirect_policy(adapter);
    }
#else
    struct DefaultIndirectPolicy {
        unsigned terrain_cpu = 256, entity_cpu = 512, tile_records = 4096, split_records = 512;
        bool fuse_depth = false;
    };
    inline auto IndirectPolicy(const conduit::adapter_info&) {
        return DefaultIndirectPolicy{};
    }
#endif
}
