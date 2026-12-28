#include "client/screen/PauseNavigation.hpp"
#include "client/features/mods/ModHost.hpp"
#include "client/features/mods/ModViews.hpp"
#include "client/features/mods/ModSlots.hpp"
#include "client/systems/bindings/KeyMapping.hpp"
#include "client/systems/config/AntiAliasing.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/systems/mods/ModManager.hpp"
#include "client/systems/multiplayer/InventorySlots.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/resources/ShaderPack.hpp"
#include "network/Transport.hpp"
#include "util/JsonValue.hpp"
#include "util/Platform.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace perlin {
    using abi::Status;
    namespace {

        struct OptionAccess {
            std::string key;
            std::function<std::string()> get;
            std::function<bool(const std::string&)> set;
        };
    }
    abi::Screen ModHost::CurrentScreen() const {
        {
            std::lock_guard lock(modHooks.mutex);
            if (modHooks.customOpen)
                return abi::Screen::Custom;
        }
        const ScreenFlags s = deps.screenFlags();
        if (s.death)
            return abi::Screen::Death;
        if (s.inventory)
            return s.workbench ? abi::Screen::Workbench : abi::Screen::Inventory;
        if (s.pause) {
            switch (s.pauseView) {
            case pause_view::kOptions:
                return abi::Screen::Options;
            case pause_view::kMods:
                return abi::Screen::Mods;
            case pause_view::kWardrobe:
                return abi::Screen::Wardrobe;
            default:
                return abi::Screen::Pause;
            }
        }
        if (deps.chat.IsOpen())
            return abi::Screen::Chat;
        if (s.disconnect || s.form)
            return abi::Screen::Other;
        return abi::Screen::None;
    }

    void ModHost::SetupMods() {
        deps.manager.SetEnvironment(kBedrockVersion, platform::kName);
        SetupModPlayerApi();
        SetupModWorldApi();
        SetupModClientApi();
        SetupModActions();
        SetupModAdvanced();
        SetupModAutomation();
        SetupModLighting();
        SetupModHooks();
        SetupModExtra();
        SetupModExtensions();
        SetupModRev2();
        SetupModRev22();
        SetupModInteractionApi();
    }

    void ModHost::SetupModPlayerApi() {
        using abi::Op;
        using mods::CallContext;
        scope.Register(Op::PlayerState, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            abi::PlayerState p;
            const physics::State& st = deps.player.State();
            p.x = modLive ? st.x : deps.camera.x;
            p.y = modLive ? st.y : deps.camera.y - 1.62;
            p.z = modLive ? st.z : deps.camera.z;
            p.vx = st.vx;
            p.vy = st.vy;
            p.vz = st.vz;
            p.yaw = deps.camera.yaw - 90.0f;
            p.pitch = -deps.camera.pitch;
            p.headYaw = p.yaw;
            p.onGround = st.onGround;
            p.sprinting = deps.player.Sprinting();
            p.sneaking = deps.player.Sneaking();
            p.swimming = deps.player.Swimming();
            p.gliding = deps.player.Gliding();
            p.eyeHeight = modLive ? deps.player.EyeHeight(*modLive) : 1.62f;
            p.selectedSlot = deps.player.Equipped().selected;
            if (modLive) {
                const session::Vitals& v = modLive->Player().vitals;
                p.runtimeId = modLive->Movement().RuntimeId();
                p.name = modLive->Connection().playerName;
                p.flying = modLive->Player().IsFlying();
                p.mayFly = modLive->Player().MayFly();
                p.spectator = modLive->Spectator();
                p.riding = modLive->Movement().RidingUid() != 0;
                p.connected = modLive->Connection().InGame();
                p.gameMode = static_cast<abi::GameMode>(modLive->GameType());
                p.dimension = static_cast<abi::Dimension>(modLive->World().DimensionId());
                p.permission = static_cast<abi::PermissionLevel>(
                    modLive->ServerUi().Permission(modLive->Movement().SelfUid()));
                p.walkSpeed = modLive->Player().WalkSpeed();
                p.health = v.health;
                p.maxHealth = v.maxHealth;
                p.absorption = v.absorption;
                p.hunger = v.hunger;
                p.saturation = v.saturation;
                p.xpProgress = v.xpProgress;
                p.xpLevel = v.level;
                p.air = v.air;
                p.maxAir = v.maxAir;
                p.onFire = v.onFire;
            } else {
                p.name = deps.options.playerName;
                p.health = session::Vitals{}.health;
            }
            w.write(p);
            return Status::Ok;
        });

        scope.Register(Op::PlayerEffects, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            if (!modLive)
                return Status::Unavailable;
            const auto list = modLive->Player().EffectsAt(modLive->Movement().LastAuthTick());
            w.put<uint32_t>(static_cast<uint32_t>(list.size()));
            for (const auto& e : list) {
                abi::Effect out;
                out.id = static_cast<abi::EffectId>(e.id);
                out.amplifier = e.amplifier;
                out.ticks = e.ticks;
                out.ambient = e.ambient;
                out.particles = e.particles;
                w.write(out);
            }
            return Status::Ok;
        });

        scope.Register(Op::ScoreboardGet, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            if (!modLive)
                return Status::Unavailable;
            const auto snapshot = modLive->ScoreboardSnapshot();
            const auto& board = *snapshot;
            abi::ScoreboardInfo info;
            info.visible = board.visible;
            info.title = board.title;
            info.descending = board.descending;
            for (const auto& row : board.rows)
                info.rows.push_back({row.name, row.score});
            w.write(info);
            return Status::Ok;
        });

        scope.Register(Op::BossbarList, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            if (!modLive)
                return Status::Unavailable;
            const auto bars = modLive->BossBars();
            w.put<uint32_t>(static_cast<uint32_t>(bars.size()));
            for (const auto& bar : bars) {
                abi::Bossbar out;
                out.id = bar.id;
                out.title = bar.title;
                out.progress = bar.progress;
                out.color = bar.color;
                out.overlay = bar.overlay;
                w.write(out);
            }
            return Status::Ok;
        });

        scope.Register(Op::PlayerLook, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            w.put(deps.camera.yaw - 90.0f).put(-deps.camera.pitch);
            return Status::Ok;
        });

        scope.Register(Op::Inventory, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            abi::Inventory inv;
            if (!modLive) {
                for (int i = 0; i < 9; i++)
                    inv.slots[static_cast<size_t>(i)] = mods::ToItem(deps.player.Equipped().hotbar[i]);
                inv.offhand = mods::ToItem(deps.player.Equipped().offhand);
                inv.selected = deps.player.Equipped().selected;
                w.write(inv);
                return Status::Ok;
            }
            const session::InventoryView view = modLive->Carried().inventory;
            for (int i = 0; i < 9; i++)
                inv.slots[static_cast<size_t>(i)] = mods::ToItem(view.hotbar[i]);
            for (int i = 0; i < 27; i++)
                inv.slots[static_cast<size_t>(9 + i)] = mods::ToItem(view.main[i]);
            for (int i = 0; i < 4; i++)
                inv.armor[static_cast<size_t>(i)] = mods::ToItem(view.armor[i]);
            inv.offhand = mods::ToItem(view.offhand);
            inv.cursor = mods::ToItem(view.cursor);
            inv.selected = view.selected;
            inv.open = modLive->Carried().window.open;
            w.write(inv);
            return Status::Ok;
        });

        scope.Register(Op::InventorySelect, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const int32_t slot = r.get<int32_t>();
            if (!r.Ok() || slot < 0 || slot > 8)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            deps.player.Equipped().selected = slot;
            modLive->Inventory().SelectHotbarSlot(slot);
            return Status::Ok;
        });

        scope.Register(Op::InventoryDrop, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const int32_t count = r.get<int32_t>();
            if (!r.Ok() || count < 1 || count > 64)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            modLive->Actions().DropSelected(count);
            return Status::Ok;
        });

        scope.Register(Op::InventorySwap, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const int32_t a = r.get<int32_t>(), b = r.get<int32_t>();
            if (!r.Ok() || a < 0 || b < 0 || a >= perlin::inventory::kPlayerSlots ||
                b >= perlin::inventory::kPlayerSlots)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            return modLive->Inventory().SwapSlots(a, b) ? Status::Ok : Status::Failed;
        });

        scope.Register(Op::InventoryClick, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const int32_t slot = r.get<int32_t>();
            const bool right = r.boolean();
            const bool shift = r.boolean();
            if (!r.Ok() || r.Remaining() || slot < 0 || slot >= perlin::inventory::kTotal)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            if (!mods::ValidSlot(modLive->Carried().inventory, slot))
                return Status::BadArguments;
            if (shift)
                modLive->Inventory().ShiftClick(slot);
            else
                modLive->Inventory().ClickSlot(slot, right);
            return Status::Ok;
        });

        scope.Register(Op::InventoryOpen, [this](CallContext&, abi::Reader&, abi::Writer&) {
            if (!modLive)
                return Status::Unavailable;
            return modLive->Inventory().Open() ? Status::Ok : Status::Failed;
        });

        scope.Register(Op::InventoryClose, [this](CallContext&, abi::Reader&, abi::Writer&) {
            if (!modLive)
                return Status::Unavailable;
            return modLive->Inventory().Close() ? Status::Ok : Status::Failed;
        });
    }

    void ModHost::SetupModWorldApi() {
        RegisterClientAccess();
        RegisterExtendedAccess();
        RegisterBlockOps();
        RegisterTerrainOps();
        RegisterEntityOps();
    }

    void ModHost::SetupModClientApi() {
        using abi::Op;
        using mods::CallContext;
        const auto optionTable = [this](std::string_view requested = {}) {
            std::vector<OptionAccess> t;
            const auto boolean = [&](const char* key, bool& ref) {
                if (!requested.empty() && requested != key)
                    return;
                t.push_back({key,
                             [&ref] {
                                 return std::string(ref ? "true" : "false");
                             },
                             [&ref](const std::string& v) {
                                 if (v != "true" && v != "false")
                                     return false;
                                 ref = v == "true";
                                 return true;
                             }});
            };
            const auto integer = [&](const char* key, int& ref, int lo, int hi) {
                if (!requested.empty() && requested != key)
                    return;
                t.push_back({key,
                             [&ref] {
                                 return std::to_string(ref);
                             },
                             [&ref, lo, hi](const std::string& v) {
                                 char* end = nullptr;
                                 const long n = std::strtol(v.c_str(), &end, 10);
                                 if (end != v.data() + v.size() || v.empty())
                                     return false;
                                 ref = static_cast<int>(std::clamp<long>(n, lo, hi));
                                 return true;
                             }});
            };
            const auto real = [&](const char* key, float& ref, float lo, float hi) {
                if (!requested.empty() && requested != key)
                    return;
                t.push_back({key,
                             [&ref] {
                                 return std::to_string(ref);
                             },
                             [&ref, lo, hi](const std::string& v) {
                                 char* end = nullptr;
                                 const float n = std::strtof(v.c_str(), &end);
                                 if (end != v.data() + v.size() || v.empty() || !std::isfinite(n))
                                     return false;
                                 ref = std::clamp(n, lo, hi);
                                 return true;
                             }});
            };
            const auto choice = [&](const char* key, std::string& ref, std::vector<std::string> allowed) {
                if (!requested.empty() && requested != key)
                    return;
                t.push_back({key,
                             [&ref] {
                                 return ref;
                             },
                             [&ref, allowed](const std::string& v) {
                                 if (std::ranges::find(allowed, v) == allowed.end())
                                     return false;
                                 ref = v;
                                 return true;
                             }});
            };
            boolean("centerCursor", deps.options.centerCursor);
            boolean("mouseWheelHotbar", deps.options.mouseWheelHotbar);
            boolean("clouds", deps.options.clouds);
            boolean("nametagBackground", deps.options.nametagBackground);
            boolean("nametagShadow", deps.options.nametagShadow);
            boolean("customSkies", deps.options.customSkies);
            boolean("bedrockAnimations", deps.options.bedrockAnimations);
            boolean("shadowEntities", deps.options.shadowEntities);
            boolean("jumpTilt", deps.options.jumpTilt);
            boolean("cullInnerLeaves", deps.options.cullInnerLeaves);
            boolean("forceUnicode", deps.options.forceUnicode);
            boolean("packParticles", deps.options.packParticles);
            boolean("skins3d", deps.options.skins3d);
            boolean("paperDoll", deps.options.paperDoll);
            boolean("paperDollAlways", deps.options.paperDollAlways);
            boolean("padInvertY", deps.options.padInvertY);
            boolean("padVibration", deps.options.padVibration);
            boolean("touchDpad", deps.options.touchDpad);
            boolean("touchAutoSprint", deps.options.touchAutoSprint);
            boolean("touchFloatingStick", deps.options.touchFloatingStick);
            boolean("touchDebugButtons", deps.options.touchDebugButtons);
            boolean("touchLeftHanded", deps.options.touchLeftHanded);
            boolean("touchInvertY", deps.options.touchInvertY);
            boolean("touchCircle", deps.options.touchCircle);
            boolean("hudPreferences.showFps", deps.options.hudPreferences.showFps);
            boolean("hudPreferences.highContrast", deps.options.hudPreferences.highContrast);
            boolean("hudPreferences.textBackground", deps.options.hudPreferences.textBackground);
            boolean("hudPreferences.reduceMotion", deps.options.hudPreferences.reduceMotion);
            boolean("sound.directional", deps.options.sound.directional);
            boolean("sound.subtitles", deps.options.sound.subtitles);
            boolean("sound.muteUnfocused", deps.options.sound.muteUnfocused);
            boolean("chat.bottom", deps.options.chat.bottom);
            boolean("hand.show", deps.options.hand.show);
            boolean("hand.viewBobbing", deps.options.hand.viewBobbing);
            boolean("hand.bobCamera", deps.options.hand.bobCamera);
            boolean("hand.bobHand", deps.options.hand.bobHand);
            boolean("hand.swing", deps.options.hand.swing);
            boolean("hand.equipAnimation", deps.options.hand.equipAnimation);
            boolean("hand.sway", deps.options.hand.sway);
            boolean("hand.leftHanded", deps.options.hand.leftHanded);
            boolean("hand.showOffhand", deps.options.hand.showOffhand);
            boolean("hand.bedrockRig", deps.options.hand.bedrockRig);
            boolean("hand.attachables", deps.options.hand.attachables);
            boolean("zoom.resetOnPress", deps.options.zoom.resetOnPress);
            boolean("zoom.cinematic", deps.options.zoom.cinematic);
            boolean("zoom.scaleSensitivity", deps.options.zoom.scaleSensitivity);
            integer("hudPreferences.notificationSeconds", deps.options.hudPreferences.notificationSeconds, 2,
                    15);
            integer("hudPreferences.opacity", deps.options.hudPreferences.opacity, 0, 100);
            integer("hudPreferences.backgroundOpacity", deps.options.hudPreferences.backgroundOpacity, 0,
                    100);
            integer("upscaleSharpness", deps.options.upscaleSharpness, 0, 100);
            integer("renderResolution", deps.options.renderResolution, 25, 100);
            integer("backgroundFps", deps.options.backgroundFps, 0, 240);
            integer("upscaleTargetFps", deps.options.upscaleTargetFps, 0, 360);
            integer("shadowDistance", deps.options.shadowDistance, 0, 256);
            integer("shadowQuality", deps.options.shadowQuality, 0, 4);
            integer("particleAmount", deps.options.particleAmount, 0, 200);
            real("glintSpeed", deps.options.glintSpeed, 0.0f, 1.0f);
            real("glintStrength", deps.options.glintStrength, 0.0f, 1.0f);
            real("bloom", deps.options.bloom, 0.0f, 1.0f);
            real("chat.textOpacity", deps.options.chat.textOpacity, 0.0f, 1.0f);
            real("chat.backgroundOpacity", deps.options.chat.backgroundOpacity, 0.0f, 1.0f);
            real("chat.lineSpacing", deps.options.chat.lineSpacing, 0.0f, 1.0f);
            real("sound.master", deps.options.sound.master, 0.0f, 1.0f);
            real("sound.music", deps.options.sound.music, 0.0f, 1.0f);
            real("sound.record", deps.options.sound.record, 0.0f, 1.0f);
            real("sound.weather", deps.options.sound.weather, 0.0f, 1.0f);
            real("sound.block", deps.options.sound.block, 0.0f, 1.0f);
            real("sound.hostile", deps.options.sound.hostile, 0.0f, 1.0f);
            real("sound.neutral", deps.options.sound.neutral, 0.0f, 1.0f);
            real("sound.player", deps.options.sound.player, 0.0f, 1.0f);
            real("sound.ambient", deps.options.sound.ambient, 0.0f, 1.0f);
            real("sound.voice", deps.options.sound.voice, 0.0f, 1.0f);
            real("paperDollScale", deps.options.paperDollScale, 0.5f, 2.5f);
            real("chat.scale", deps.options.chat.scale, 0.0f, kChatMaxScale);
            real("chat.width", deps.options.chat.width, 0.0f, kChatMaxWidth);
            real("chat.focusedHeight", deps.options.chat.focusedHeight, 0.0f, kChatMaxHeight);
            real("chat.unfocusedHeight", deps.options.chat.unfocusedHeight, 0.0f, kChatMaxHeight);
            real("hand.bobStrength", deps.options.hand.bobStrength, 0.0f, 3.0f);
            real("hand.swingSpeed", deps.options.hand.swingSpeed, 0.1f, 5.0f);
            real("hand.scale", deps.options.hand.scale, 0.25f, 2.0f);
            real("hand.armScale", deps.options.hand.armScale, 0.1f, 4.0f);
            real("hand.itemScale", deps.options.hand.itemScale, 0.1f, 4.0f);
            real("padSensitivity", deps.options.padSensitivity, 0.1f, 4.0f);
            real("touchSensitivity", deps.options.touchSensitivity, 0.1f, 4.0f);
            real("zoom.inSeconds", deps.options.zoom.inSeconds, 0.0f, 5.0f);
            real("zoom.outSeconds", deps.options.zoom.outSeconds, 0.0f, 5.0f);
            real("zoom.smoothing", deps.options.zoom.smoothing, 0.0f, 100.0f);
            real("zoom.scrollStep", deps.options.zoom.scrollStep, 0.0f, 0.9f);
            real("zoom.level", deps.options.zoom.level, deps.options.zoom.minLevel,
                 deps.options.zoom.maxLevel);
            real("padDeadzone", deps.options.padDeadzone, 0.0f, 0.6f);
            real("touchScale", deps.options.touchScale, 0.5f, 1.8f);
            real("touchOpacity", deps.options.touchOpacity, 0.2f, 1.0f);
            real("touchCircleSize", deps.options.touchCircleSize, 0.3f, 3.0f);
            real("touchHoldDelay", deps.options.touchHoldDelay, 0.1f, 1.0f);
            real("touchDpadGap", deps.options.touchDpadGap, 0.0f, 0.5f);
            choice("attackIndicator", deps.options.attackIndicator, {"off", "crosshair", "hotbar"});
            integer("maxFps", deps.options.maxFps, 0, platform::kOs == platform::Os::Android ? 300 : 260);
            boolean("vsync", deps.options.vsync);
            integer("renderDistance", deps.options.renderDistance, 2, platform::RenderDistanceLimit(256));
            real("fov", deps.options.fov, 30.0f, 110.0f);
            real("gamma", deps.options.gamma, 0.0f, 1.0f);
            real("mouseSensitivity", deps.options.mouseSensitivity, 0.0f, 1.0f);
            boolean("invertMouse", deps.options.invertMouse);
            boolean("fancyGraphics", deps.options.fancyGraphics);
            integer("cloudRange", deps.options.cloudRange, 0, 512);
            integer("guiScale", deps.options.guiScale, 0, 6);
            boolean("shadows", deps.options.shadows);
            boolean("fovEffects", deps.options.fovEffects);
            real("motionBlur", deps.options.motionBlur, 0.0f, 1.0f);
            integer("damageTilt", deps.options.damageTilt, 0, 100);
            boolean("entityDamageTint", deps.options.entityDamageTint);
            boolean("thirdPersonCrosshair", deps.options.thirdPersonCrosshair);
            boolean("thirdPersonNametag", deps.options.thirdPersonNametag);
            integer("menuBlur", deps.options.menuBlur, 0, 10);
            boolean("betterGrass", deps.options.ActiveBetterGrass());
            boolean("showHud", deps.options.showHud);
            choice("glass", deps.options.glass, {"normal", "connected", "connectedClear", "clear"});
            choice("dynamicLights", deps.options.dynamicLights, {"off", "fast", "fancy"});
            choice("upscaler", deps.options.upscaler,
                   {"off", "bilinear", "bicubic", "fsr1", "temporal", "taa"});
            t.push_back({"antiAliasing",
                         [this] {
                             return std::to_string(deps.options.antiAliasing);
                         },
                         [this](const std::string& v) {
                             const int quality = antialiasing::Parse(v);
                             if (quality < 0)
                                 return false;
                             deps.options.antiAliasing = quality;
                             return true;
                         }});
            choice("sprintMode", deps.options.sprintMode, {"hold", "toggle"});
            choice("sneakMode", deps.options.sneakMode, {"hold", "toggle"});
            choice("capePhysics", deps.options.capePhysics, {"off", "noshoulder", "shoulder"});
            t.push_back({"renderer",
                         [this] {
                             return deps.options.renderer;
                         },
                         nullptr});
            t.push_back({"language",
                         [this] {
                             return deps.options.language;
                         },
                         [this](const std::string& v) {
                             if (v.empty() || v.size() > 16)
                                 return false;
                             deps.options.language = v;
                             return true;
                         }});
            t.push_back({"playerName",
                         [this] {
                             return deps.options.playerName;
                         },
                         nullptr});
            t.push_back({"server",
                         [this] {
                             return deps.options.server;
                         },
                         nullptr});
            t.push_back({"texturePack",
                         [this] {
                             return deps.options.texturePack;
                         },
                         nullptr});
            t.push_back({"shaderPack",
                         [this] {
                             return deps.options.shaderPack;
                         },
                         nullptr});
            if (!requested.empty() && !requested.starts_with("shader."))
                return t;
            for (const ShaderSetting& st : ShaderPack::Instance().Settings())
                t.push_back({"shader." + st.id,
                             [this, st] {
                                 const auto found = deps.options.shaderSettings.find(st.id);
                                 const double v =
                                     found == deps.options.shaderSettings.end() ? st.def : found->second;
                                 return std::to_string(v);
                             },
                             [this, st](const std::string& v) {
                                 char* end = nullptr;
                                 const double d = std::strtod(v.c_str(), &end);
                                 if (end != v.data() + v.size() || v.empty() || !std::isfinite(d))
                                     return false;
                                 deps.options.shaderSettings[st.id] = std::clamp(d, st.min, st.max);
                                 return true;
                             }});
            return t;
        };

        scope.Register(Op::Options, [optionTable](CallContext&, abi::Reader&, abi::Writer& w) {
            json::Value json = json::Value::MakeObject();
            for (const OptionAccess& o : optionTable())
                json.Set(o.key, json::Value(o.get()));
            const std::string text = json.Dump();
            w.raw(text.data(), text.size());
            return Status::Ok;
        });

        scope.Register(Op::OptionGet, [optionTable](CallContext&, abi::Reader& r, abi::Writer& w) {
            const std::string key = r.str();
            if (!r.Ok() || r.Remaining() || key.empty())
                return Status::BadArguments;
            for (const OptionAccess& o : optionTable(key))
                if (o.key == key) {
                    const std::string v = o.get();
                    w.raw(v.data(), v.size());
                    return Status::Ok;
                }
            return Status::NotFound;
        });

        scope.Register(Op::OptionSet, [this, optionTable](CallContext&, abi::Reader& r, abi::Writer&) {
            const std::string key = r.str();
            const std::string value = r.str();
            if (!r.Ok() || r.Remaining() || key.empty())
                return Status::BadArguments;
            for (const OptionAccess& o : optionTable(key))
                if (o.key == key) {
                    if (!o.set)
                        return Status::Denied;
                    const std::string before = o.get();
                    if (!o.set(value))
                        return Status::BadArguments;
                    if (o.get() != before && !saveOptionsAt)
                        saveOptionsAt = Clock::now() + std::chrono::seconds(1);
                    return Status::Ok;
                }
            return Status::NotFound;
        });

        scope.Register(Op::Screen, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            abi::ScreenState s;
            s.guiWidth = modGuiW;
            s.guiHeight = modGuiH;
            s.guiScale = modHud ? modHud->Scale() : 1;
            int fw = 0, fh = 0;
            if (deps.renderer)
                deps.renderer->FramebufferSize(fw, fh);
            s.framebufferWidth = fw;
            s.framebufferHeight = fh;
            s.fps = static_cast<float>(deps.frameStats().fps);
            s.frameMs =
                deps.frameStats().fps > 0 ? 1000.0f / static_cast<float>(deps.frameStats().fps) : 0.0f;
            s.screen = CurrentScreen();
            s.paused = deps.screenFlags().pause;
            s.connected = modLive && modLive->Connection().InGame();
            s.hudHidden = !deps.options.showHud;
            s.debug = deps.frameStats().debugOn;
            s.server = deps.options.server;
            s.language = deps.options.language;
            s.platform = platform::kName;
            s.gameVersion = kBedrockVersion;
            w.write(s);
            return Status::Ok;
        });

        scope.Register(Op::Translate, [](CallContext&, abi::Reader& r, abi::Writer& w) {
            const std::string key = r.str();
            if (!r.Ok())
                return Status::BadArguments;
            const std::string text = i18n::Tr(key);
            w.raw(text.data(), text.size());
            return Status::Ok;
        });

        scope.Register(Op::ReloadResources, [this](CallContext&, abi::Reader&, abi::Writer&) {
            deps.reloadResources();
            return Status::Ok;
        });

        scope.Register(Op::InputActions, [](CallContext&, abi::Reader&, abi::Writer& w) {
            w.put<uint32_t>(static_cast<uint32_t>(kActionCount));
            for (size_t i = 0; i < kActionCount; i++)
                w.str(ActionId(static_cast<Action>(i)));
            return Status::Ok;
        });

        scope.Register(Op::InputDown, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            const std::string name = r.str();
            if (!r.Ok())
                return Status::BadArguments;
            for (size_t i = 0; i < kActionCount; i++)
                if (name == ActionId(static_cast<Action>(i))) {
                    w.boolean(deps.inputManager.IsDown(static_cast<Action>(i)));
                    return Status::Ok;
                }
            const Binding b = Binding::Parse(name);
            if (b.device == Binding::Device::Keyboard) {
                w.boolean(deps.input.IsKeyDown(b.code) && !deps.input.TextMode());
                return Status::Ok;
            }
            if (b.device == Binding::Device::Mouse) {
                w.boolean(deps.input.IsMouseDown(b.code));
                return Status::Ok;
            }
            return Status::NotFound;
        });

        scope.Register(Op::PerspectiveGet, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            w.write(static_cast<abi::Perspective>(deps.camera.mode));
            return Status::Ok;
        });

        scope.Register(Op::PerspectiveSet, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const auto mode = r.read<abi::Perspective>();
            if (!r.Ok() || static_cast<int>(mode) < 0 || static_cast<int>(mode) > 2)
                return Status::BadArguments;
            deps.camera.mode = static_cast<PerspectiveMode>(static_cast<int>(mode));
            return Status::Ok;
        });

        scope.Register(Op::ChatHistory, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            const uint32_t count = std::min<uint32_t>(r.get<uint32_t>(), 100);
            std::vector<abi::ChatLine> out;
            for (std::string& line : deps.chat.RecentLines(count ? count : 20)) {
                abi::ChatLine l;
                l.text = std::move(line);
                out.push_back(std::move(l));
            }
            w.write(out);
            return Status::Ok;
        });

        scope.Register(Op::TitleState, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            abi::TitleStateData t;
            t.title = deps.hudState.title;
            t.subtitle = deps.hudState.subtitle;
            t.actionBar = deps.hudState.actionBar;
            t.titleAlpha = deps.hudState.titleAlpha;
            t.actionBarAlpha = deps.hudState.actionBarAlpha;
            w.write(t);
            return Status::Ok;
        });

        scope.Register(Op::ResourcePacks, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            std::vector<abi::PackEntry> out;
            out.reserve(deps.options.texturePacks.size());
            for (const std::string& name : deps.options.texturePacks)
                out.push_back({name, false});
            for (const std::string& dir : ServerPacks::Instance().Directories())
                out.push_back({std::filesystem::path(dir).filename().string(), true});
            w.write(out);
            return Status::Ok;
        });
    }

}
