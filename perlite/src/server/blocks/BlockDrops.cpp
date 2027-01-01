#include "server/blocks/BlockDrops.hpp"

#include "server/Config.hpp"
#include "server/blocks/LevelBlocks.hpp"
#include "server/level/ActorWorlds.hpp"
#include "server/level/DroppedItems.hpp"
#include "world/container/Containers.hpp"
#include "world/level/block/BlockCatalog.hpp"
#include "world/level/block/Blocks.hpp"
#include "world/loot/BedrockLoot.hpp"
#include "world/loot/Loot.hpp"

#include <algorithm>

namespace perlin::server {
    BlockDrops::BlockDrops(const ServerConfig& config, const LevelBlocks& blocks, DroppedItems& items,
                           ActorWorlds& actors, Containers& containers)
        : config(config), blocks(blocks), items(items), actors(actors), containers(containers) {}

    void BlockDrops::Harvest(const BlockPos& at, const char* name, int minimum, int extra) {
        const auto* item = BlockCatalog::Instance().ItemByName(name);
        if (!item)
            return;
        ItemStack stack;
        stack.networkId = item->networkId;
        stack.count = static_cast<uint16_t>(minimum + (extra ? std::uniform_int_distribution<int>(0, extra)(rng) : 0));
        items.Spawn(stack, {at.dimension, at.x + 0.5, at.y + 0.7, at.z + 0.5, 0, 0.2, 0});
    }

    void BlockDrops::Drop(const BlockPos& at, uint16_t block, const BreakTool& tool) {
        if (containers.DropPacked(at, block))
            return;
        const auto& registry = BlockRegistry::Instance();
        const auto& catalog = BlockCatalog::Instance();
        const std::string name = registry.Name(block);
        if (!LootTables::CanHarvest(name, tool.item) && tool.explosionRadius <= 0)
            return;
        const auto spill = [&](const ItemStack& stack) {
            std::uniform_real_distribution<double> jitter(-0.25, 0.25);
            const double x = at.x + 0.5 + jitter(rng), z = at.z + 0.5 + jitter(rng);
            const double vx = jitter(rng) * 0.4, vz = jitter(rng) * 0.4;
            items.Spawn(stack, {at.dimension, x, at.y + 0.25, z, vx, 0.2, vz});
        };
        // Breaking either half removes its partner without a second loot roll.
        if (name == "minecraft:bed" && tool.explosionRadius <= 0) {
            if (const auto* bed = catalog.ItemByName(name)) {
                ItemStack stack;
                stack.networkId = bed->networkId;
                stack.count = 1;
                stack.meta = containers.BedColor(at);
                spill(stack);
            }
            return;
        }
        if (config.Beta() && (name.ends_with("_leaves") || name == "minecraft:iron_ore" ||
                              name == "minecraft:gold_ore")) {
            std::string drop = name;
            if (name.ends_with("_leaves") && tool.item != "minecraft:shears") {
                if (std::uniform_int_distribution<int>(0, 19)(rng) != 0)
                    return;
                drop.replace(name.size() - 7, 7, "_sapling");
            }
            if (const auto* item = catalog.ItemByName(drop)) {
                ItemStack stack;
                stack.networkId = item->networkId;
                stack.count = 1;
                spill(stack);
            }
            return;
        }
        const LootBlock view = LootTables::ViewOf(name, registry.States(block));
        const std::string key = "blocks/" + view.java;
        bedrockloot::Context native;
        native.explosionRadius = tool.explosionRadius;
        native.difficulty = config.difficulty;
        native.killedByPlayer = tool.by != nullptr;
        std::string bedrockKey = "blocks/" + view.bedrock;
        if (view.bedrock == "shelf_mushroom") {
            int growth = 0;
            for (const auto& [state, value] : view.states)
                if (state == "growth" || state == "minecraft:growth")
                    growth = perlin::StateNumber(value).value_or(0);
            bedrockKey += growth >= 1 ? "_growth_1" : "_growth_0";
        }
        const auto stacks = bedrockloot::LegacyOverride(key)
                                ? std::nullopt
                                : bedrockloot::Roll(bedrockKey, native, rng);
        if (stacks) {
            for (const ItemStack& stack : *stacks)
                spill(stack);
        } else {
            std::vector<LootDrop> drops;
            const LootTables& loot = LootTables::Instance();
            if (loot.Has(key)) {
                LootContext ctx;
                ctx.rng = &rng;
                ctx.tool = tool.item;
                ctx.fortune = tool.fortune;
                ctx.silkTouch = tool.silkTouch;
                ctx.explosionRadius = tool.explosionRadius;
                ctx.block = view;
                ctx.attackerType = tool.by ? "minecraft:player" : "";
                ctx.neighbor = [&](int dx, int dy, int dz) {
                    const uint16_t id = blocks.Read(at.Offset(dx, dy, dz)).value_or(BlockRegistry::kAir);
                    return LootTables::ViewOf(registry.Name(id), registry.States(id));
                };
                drops = loot.Roll(key, ctx);
            } else if (const CatalogItem* item = catalog.ItemByName(name)) {
                drops.push_back({item->name, 1});
            }
            for (const LootDrop& drop : drops) {
                const CatalogItem* item = catalog.ItemByName(drop.item);
                if (!item)
                    continue;
                const int limit = std::max(1, MaxStack(item->networkId));
                for (int left = drop.count; left > 0; left -= limit) {
                    ItemStack stack;
                    stack.networkId = item->networkId;
                    stack.count = static_cast<uint16_t>(std::min(left, limit));
                    spill(stack);
                }
            }
        }
        if (!config.Beta() && tool.explosionRadius <= 0)
            actors.In(at.dimension)
                .Spawn()
                .experience(at.x + 0.5, at.y + 0.5, at.z + 0.5,
                            LootTables::BlockXp(view.java, tool.silkTouch, rng));
    }
}
