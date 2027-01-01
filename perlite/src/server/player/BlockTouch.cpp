#include "server/player/BlockTouch.hpp"

#include "world/actor/BlockShape.hpp"
#include "world/level/block/BlockCatalog.hpp"
#include "world/level/block/Blocks.hpp"

#include "server/blocks/BlockWorld.hpp"
#include "world/level/levelgen/bedrock/BlockTraits.hpp"
#include <algorithm>
#include <string>

namespace perlin::server {
    std::optional<uint32_t> BlockTouches::At(const BlockWorld& blocks, int dimension, double x, double y,
                                             double z) const {
        const auto at = BlockPos::Containing(dimension, x, y, z);
        const auto main = blocks.Read(at);
        if (!main)
            return std::nullopt;
        uint32_t result = (*this)[*main];
        constexpr uint32_t fluids = touch::Water | touch::Lava;
        const uint16_t liquid = (result & fluids) ? *main : blocks.ReadLiquid(at);
        const uint32_t wet = (*this)[liquid] & fluids;
        if (!wet)
            return result;
        const int depth = bedrock::Blocks::Get().Int(liquid, "liquid_depth").value_or(0);
        const double surface = depth >= 8 ? 1.0 : (8 - depth) / 9.0;
        if (y - at.y >= surface) {
            const auto above = blocks.Read(at.Up());
            if (!above || (((*this)[*above] | (*this)[blocks.ReadLiquid(at.Up())]) & wet) == 0)
                return result & ~(fluids | touch::BreaksFall);
        }
        return result | wet | ((wet & touch::Water) ? touch::BreaksFall : 0u);
    }

    uint32_t BlockTouches::Resolve(uint16_t block) {
        const std::string name = BlockRegistry::Instance().Name(block);
        const auto any = [&](std::initializer_list<const char*> parts) {
            return std::ranges::any_of(parts, [&](const char* part) {
                return name.contains(part);
            });
        };
        const bool campfire = any({"campfire"}), soulCampfire = any({"soul_campfire"});
        const bool open =
            any({"glass", "leaves", "slab", "stairs", "fence", "door", "wall", "pane", "chest"});
        uint32_t out = 0;
        const auto add = [&](touch::Flag flag, bool on) {
            out |= on ? flag : 0u;
        };
        const bool water = name == "minecraft:water" || name == "minecraft:flowing_water";
        add(touch::Water, water);
        add(touch::Bubbles, any({"bubble_column"}));
        add(touch::Lava, name == "minecraft:lava" || name == "minecraft:flowing_lava");
        add(touch::Fire, any({"fire"}) && !campfire);
        add(touch::Campfire, campfire && !soulCampfire);
        add(touch::SoulCampfire, soulCampfire);
        add(touch::Cactus, any({"cactus"}));
        add(touch::BerryBush, any({"sweet_berry_bush"}));
        add(touch::Magma, any({"magma"}));
        add(touch::Suffocates,
            block != BlockRegistry::kAir && BlockSolid(block) && !BlockLiquid(block) && !open);
        add(touch::HoldsUp, any({"ladder", "vine", "scaffolding", "web", "powder_snow", "sweet_berry"}));
        add(touch::Cushion, any({"hay_block", "honey_block"}));
        add(touch::Bouncy, any({"slime", "shelf_mushroom"}));
        add(touch::Bed, any({"_bed"}) || name == "minecraft:bed");
        add(touch::BreaksFall, water || any({"powder_snow", "cobweb", ":web"}));
        add(touch::Spikes, any({"pointed_dripstone"}));
        return out;
    }
}
