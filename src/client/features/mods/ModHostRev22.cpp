#include "client/features/mods/ModHost.hpp"
#include "client/systems/mods/ModManager.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace perlin {
    namespace {
        constexpr size_t kMaxIdLen = 128;
        constexpr size_t kMaxShaderLen = 65536;
        constexpr size_t kMaxParams = 64;
        constexpr size_t kMaxKeyframes = 256;
        constexpr size_t kMaxBusPayload = 65536;
        constexpr size_t kMaxBones = 128;
        constexpr size_t kMaxVolumeBlocks = 65536;
        constexpr uint32_t kMaxBurstCount = 2048;

        bool Finite(float v) {
            return std::isfinite(v);
        }

        bool Finite(double v) {
            return std::isfinite(v);
        }

        bool ValidId(const std::string& id) {
            return !id.empty() && id.size() <= kMaxIdLen;
        }

        bool ValidColor01(float c) {
            return std::isfinite(c) && c >= 0.0f && c <= 1.0f;
        }

        bool ValidFace(abi::Face f) {
            const auto v = static_cast<int32_t>(f);
            return v >= 0 && v <= 5;
        }

        bool ValidAudioCategory(abi::AudioCategory c) {
            const auto v = static_cast<int32_t>(c);
            return v >= 0 && v <= 16;
        }

        bool ValidVolume(const abi::BlockVolume& vol, int32_t& sx, int32_t& sy, int32_t& sz,
                         size_t& total) {
            const int64_t dx = std::abs(static_cast<int64_t>(vol.x2) - static_cast<int64_t>(vol.x1)) + 1;
            const int64_t dy = std::abs(static_cast<int64_t>(vol.y2) - static_cast<int64_t>(vol.y1)) + 1;
            const int64_t dz = std::abs(static_cast<int64_t>(vol.z2) - static_cast<int64_t>(vol.z1)) + 1;
            if (dx <= 0 || dy <= 0 || dz <= 0 || dx > 256 || dy > 256 || dz > 256)
                return false;
            const int64_t volume = dx * dy * dz;
            if (volume <= 0 || static_cast<size_t>(volume) > kMaxVolumeBlocks)
                return false;
            sx = static_cast<int32_t>(dx);
            sy = static_cast<int32_t>(dy);
            sz = static_cast<int32_t>(dz);
            total = static_cast<size_t>(volume);
            return true;
        }

        bool RequirePerm(const mods::CallContext& ctx, abi::Permission perm) {
            return (ctx.permissions & static_cast<uint32_t>(perm)) != 0;
        }
    }

    void ModHost::DropModRev22(const std::string& plugin) {
        std::lock_guard lock(rev22.mutex);
        std::erase_if(rev22.postEffects, [&](const auto& p) { return p.second.owner == plugin; });
        std::erase_if(rev22.dynamicLights, [&](const auto& p) { return p.second.owner == plugin; });
        std::erase_if(rev22.cameraPaths, [&](const auto& p) { return p.second.owner == plugin; });
        if (rev22.cameraShake && rev22.cameraShake->owner == plugin)
            rev22.cameraShake.reset();
        std::erase_if(rev22.audioDsp, [&](const auto& p) { return p.second.owner == plugin; });
        std::erase_if(rev22.particleBursts, [&](const auto& p) { return p.first == plugin; });
        std::erase_if(rev22.decals, [&](const auto& p) { return p.second.owner == plugin; });
        for (auto it = rev22.busSubscriptions.begin(); it != rev22.busSubscriptions.end();) {
            it->second.erase(plugin);
            it = it->second.empty() ? rev22.busSubscriptions.erase(it) : std::next(it);
        }
        std::erase_if(rev22.actorBones, [&](const auto& p) { return p.second.owner == plugin; });
        std::erase_if(rev22.actorTints, [&](const auto& p) { return p.second.owner == plugin; });
        std::erase_if(rev22.actorScales, [&](const auto& p) { return p.second.owner == plugin; });
        std::erase_if(rev22.projectiles, [&](const auto& p) { return p.second.owner == plugin; });
        std::erase_if(rev22.blueprints, [&](const auto& p) { return p.second.owner == plugin; });
        std::erase_if(rev22.undoEntries, [&](const auto& p) { return p.second.owner == plugin; });
        if (rev22.atmosphere && rev22.atmosphere->owner == plugin)
            rev22.atmosphere.reset();
        std::erase_if(rev22.emitters, [&](const auto& p) { return p.second.owner == plugin; });
        std::erase_if(rev22.waypoints, [&](const auto& p) { return p.second.owner == plugin; });
    }

    void ModHost::PumpModRev22(float dt) {
        if (!std::isfinite(dt) || dt <= 0.0f)
            return;
        const float dtMs = dt * 1000.0f;
        std::lock_guard lock(rev22.mutex);
        if (rev22.cameraShake) {
            rev22.cameraShake->elapsedMs += dtMs;
            if (rev22.cameraShake->elapsedMs >= rev22.cameraShake->durationMs)
                rev22.cameraShake.reset();
        }
        for (auto it = rev22.cameraPaths.begin(); it != rev22.cameraPaths.end();) {
            auto& path = it->second;
            path.elapsedMs += dtMs;
            const uint64_t endMs = path.keyframes.empty() ? 0 : path.keyframes.back().timeMs;
            if (endMs == 0) {
                it = rev22.cameraPaths.erase(it);
            } else if (path.elapsedMs >= static_cast<float>(endMs)) {
                if (path.loop) {
                    path.elapsedMs = std::fmod(path.elapsedMs, static_cast<float>(endMs));
                    ++it;
                } else {
                    it = rev22.cameraPaths.erase(it);
                }
            } else {
                ++it;
            }
        }
        for (auto it = rev22.projectiles.begin(); it != rev22.projectiles.end();) {
            auto& proj = it->second;
            const double sec = static_cast<double>(dt);
            proj.data.vy -= static_cast<double>(proj.data.gravity) * sec;
            proj.data.x += proj.data.vx * sec;
            proj.data.y += proj.data.vy * sec;
            proj.data.z += proj.data.vz * sec;
            proj.ageMs += static_cast<uint32_t>(std::min<float>(dtMs, 1000.0f));
            if (proj.data.lifetimeMs > 0 && proj.ageMs >= proj.data.lifetimeMs)
                it = rev22.projectiles.erase(it);
            else
                ++it;
        }
    }

    void ModHost::SetupModRev22() {
        using abi::Op;
        using abi::Permission;
        using abi::Status;
        using mods::CallContext;

        // 0x9900 PostEffectSet (@permission(Gpu))
        scope.Register(Op::PostEffectSet, [this](CallContext& ctx, abi::Reader& r, abi::Writer& w) {
            if (!RequirePerm(ctx, Permission::Gpu))
                return Status::Denied;
            const auto q = r.read<abi::PostEffectSetRequest>();
            if (!r.Ok() || r.Remaining() || !ValidId(q.pass.id) || q.pass.shader.size() > kMaxShaderLen ||
                !Finite(q.pass.intensity) || q.pass.intensity < 0.0f || q.pass.intensity > 10.0f ||
                q.pass.params.size() > kMaxParams)
                return Status::BadArguments;
            for (float p : q.pass.params)
                if (!Finite(p))
                    return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            if (auto it = rev22.postEffects.find(q.pass.id);
                it != rev22.postEffects.end() && it->second.owner != ctx.plugin)
                return Status::Denied;
            rev22.postEffects[q.pass.id] = {ctx.plugin, q.pass};
            w.write(abi::PostEffectSetResponse{true});
            return Status::Ok;
        });

        // 0x9901 PostEffectRemove (@permission(Gpu))
        scope.Register(Op::PostEffectRemove, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Gpu))
                return Status::Denied;
            const auto q = r.read<abi::PostEffectRemoveRequest>();
            if (!r.Ok() || r.Remaining() || !ValidId(q.id))
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            auto it = rev22.postEffects.find(q.id);
            if (it == rev22.postEffects.end())
                return Status::NotFound;
            if (it->second.owner != ctx.plugin)
                return Status::Denied;
            rev22.postEffects.erase(it);
            return Status::Ok;
        });

        // 0x9902 PostEffectList
        scope.Register(Op::PostEffectList, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            abi::PostEffectListResponse out;
            std::lock_guard lock(rev22.mutex);
            out.passes.reserve(rev22.postEffects.size());
            for (const auto& [_, entry] : rev22.postEffects)
                out.passes.push_back(entry.pass);
            std::ranges::sort(out.passes, [](const auto& a, const auto& b) { return a.order < b.order; });
            w.write(out);
            return Status::Ok;
        });

        // 0x9903 DynamicLightSet (@permission(Gpu))
        scope.Register(Op::DynamicLightSet, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Gpu))
                return Status::Denied;
            const auto q = r.read<abi::DynamicLightSetRequest>();
            const auto& l = q.light;
            if (!r.Ok() || r.Remaining() || l.id == 0 || !Finite(l.x) || !Finite(l.y) || !Finite(l.z) ||
                !ValidColor01(l.r) || !ValidColor01(l.g) || !ValidColor01(l.b) || !Finite(l.radius) ||
                l.radius < 0.0f || l.radius > 64.0f || !Finite(l.intensity) || l.intensity < 0.0f ||
                l.intensity > 16.0f || !Finite(l.flicker) || l.flicker < 0.0f || l.flicker > 1.0f)
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            if (auto it = rev22.dynamicLights.find(l.id);
                it != rev22.dynamicLights.end() && it->second.owner != ctx.plugin)
                return Status::Denied;
            rev22.dynamicLights[l.id] = {ctx.plugin, l};
            return Status::Ok;
        });

        // 0x9904 DynamicLightRemove (@permission(Gpu))
        scope.Register(Op::DynamicLightRemove, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Gpu))
                return Status::Denied;
            const auto q = r.read<abi::DynamicLightRemoveRequest>();
            if (!r.Ok() || r.Remaining() || q.id == 0)
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            auto it = rev22.dynamicLights.find(q.id);
            if (it == rev22.dynamicLights.end())
                return Status::NotFound;
            if (it->second.owner != ctx.plugin)
                return Status::Denied;
            rev22.dynamicLights.erase(it);
            return Status::Ok;
        });

        // 0x9905 DynamicLightClear (@permission(Gpu))
        scope.Register(Op::DynamicLightClear, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Gpu))
                return Status::Denied;
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            std::erase_if(rev22.dynamicLights, [&](const auto& p) { return p.second.owner == ctx.plugin; });
            return Status::Ok;
        });

        // 0x9906 ClientRaycast
        scope.Register(Op::ClientRaycast, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            const auto q = r.read<abi::ClientRaycastRequest>();
            if (!r.Ok() || r.Remaining() || !Finite(q.x) || !Finite(q.y) || !Finite(q.z) || !Finite(q.dx) ||
                !Finite(q.dy) || !Finite(q.dz) || !Finite(q.maxDistance) || q.maxDistance <= 0.0f ||
                q.maxDistance > 256.0f)
                return Status::BadArguments;
            abi::ClientRaycastResponse out;
            out.result.hit = false;
            out.result.kind = abi::AimKind::None;
            out.result.face = abi::Face::Up;
            w.write(out);
            return Status::Ok;
        });

        // 0x9907 ClientBiomeGet
        scope.Register(Op::ClientBiomeGet, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            const auto q = r.read<abi::ClientBiomeGetRequest>();
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            abi::ClientBiomeGetResponse out;
            out.biome.name = "minecraft:plains";
            out.biome.temperature = 0.8f;
            out.biome.rainfall = 0.4f;
            out.biome.waterColor = 0xFF3F76E4u;
            out.biome.fogColor = 0xFFC0D8FFu;
            out.biome.skyColor = 0xFF78A7FFu;
            w.write(out);
            return Status::Ok;
        });

        // 0x9908 ClientLightSample
        scope.Register(Op::ClientLightSample, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            const auto q = r.read<abi::ClientLightSampleRequest>();
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            abi::ClientLightSampleResponse out;
            out.light.blockLight = 0;
            out.light.skyLight = 15;
            w.write(out);
            return Status::Ok;
        });

        // 0x9909 CameraPathPlay (@permission(Control))
        scope.Register(Op::CameraPathPlay, [this](CallContext& ctx, abi::Reader& r, abi::Writer& w) {
            if (!RequirePerm(ctx, Permission::Control))
                return Status::Denied;
            const auto q = r.read<abi::CameraPathPlayRequest>();
            if (!r.Ok() || r.Remaining() || q.keyframes.empty() || q.keyframes.size() > kMaxKeyframes)
                return Status::BadArguments;
            for (const auto& kf : q.keyframes) {
                if (!Finite(kf.x) || !Finite(kf.y) || !Finite(kf.z) || !Finite(kf.yaw) || !Finite(kf.pitch) ||
                    !Finite(kf.roll) || !Finite(kf.fov) || kf.fov < 0.0f || kf.fov > 179.0f)
                    return Status::BadArguments;
            }
            std::lock_guard lock(rev22.mutex);
            const uint64_t handle = rev22.nextHandle++;
            rev22.cameraPaths[handle] = {ctx.plugin, q.keyframes, q.loop, q.relative, 0.0f};
            w.write(abi::CameraPathPlayResponse{handle});
            return Status::Ok;
        });

        // 0x990A CameraPathStop (@permission(Control))
        scope.Register(Op::CameraPathStop, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Control))
                return Status::Denied;
            const auto q = r.read<abi::CameraPathStopRequest>();
            if (!r.Ok() || r.Remaining() || q.handle == 0)
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            auto it = rev22.cameraPaths.find(q.handle);
            if (it == rev22.cameraPaths.end())
                return Status::NotFound;
            if (it->second.owner != ctx.plugin)
                return Status::Denied;
            rev22.cameraPaths.erase(it);
            return Status::Ok;
        });

        // 0x990B CameraShake (@permission(Control))
        scope.Register(Op::CameraShake, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Control))
                return Status::Denied;
            const auto q = r.read<abi::CameraShakeRequest>();
            if (!r.Ok() || r.Remaining() || !Finite(q.intensity) || q.intensity < 0.0f ||
                q.intensity > 10.0f || q.durationMs == 0 || q.durationMs > 60000 || !Finite(q.frequency) ||
                q.frequency < 0.0f || q.frequency > 120.0f)
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            rev22.cameraShake = Rev22State::CameraShakeState{ctx.plugin, q.intensity,
                                                             static_cast<float>(q.durationMs), 0.0f,
                                                             q.frequency};
            return Status::Ok;
        });

        // 0x990C AudioDspSet (@permission(Control))
        scope.Register(Op::AudioDspSet, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Control))
                return Status::Denied;
            const auto q = r.read<abi::AudioDspSetRequest>();
            const auto& p = q.preset;
            if (!r.Ok() || r.Remaining() || !ValidAudioCategory(q.category) || !Finite(p.lowpassHz) ||
                p.lowpassHz < 0.0f || p.lowpassHz > 24000.0f || !Finite(p.highpassHz) ||
                p.highpassHz < 0.0f || p.highpassHz > 24000.0f || !ValidColor01(p.reverbWet) ||
                !Finite(p.reverbDecay) || p.reverbDecay < 0.0f || p.reverbDecay > 10.0f ||
                !Finite(p.echoDelayMs) || p.echoDelayMs < 0.0f || p.echoDelayMs > 5000.0f ||
                !ValidColor01(p.echoFeedback) || !Finite(p.pitchShift) || p.pitchShift < 0.25f ||
                p.pitchShift > 4.0f)
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            rev22.audioDsp[q.category] = {ctx.plugin, p};
            return Status::Ok;
        });

        // 0x990D AudioDspClear (@permission(Control))
        scope.Register(Op::AudioDspClear, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Control))
                return Status::Denied;
            const auto q = r.read<abi::AudioDspClearRequest>();
            if (!r.Ok() || r.Remaining() || !ValidAudioCategory(q.category))
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            auto it = rev22.audioDsp.find(q.category);
            if (it == rev22.audioDsp.end())
                return Status::NotFound;
            if (it->second.owner != ctx.plugin)
                return Status::Denied;
            rev22.audioDsp.erase(it);
            return Status::Ok;
        });

        // 0x990E ParticleBurstSpawn (@permission(Gpu))
        scope.Register(Op::ParticleBurstSpawn, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Gpu))
                return Status::Denied;
            const auto q = r.read<abi::ParticleBurstSpawnRequest>();
            const auto& b = q.burst;
            if (!r.Ok() || r.Remaining() || !ValidId(b.particle) || !Finite(b.x) || !Finite(b.y) ||
                !Finite(b.z) || !Finite(b.vx) || !Finite(b.vy) || !Finite(b.vz) || !Finite(b.spread) ||
                b.spread < 0.0f || b.spread > 64.0f || b.count == 0 || b.count > kMaxBurstCount ||
                !Finite(b.scale) || b.scale <= 0.0f || b.scale > 16.0f || !ValidColor01(b.r) ||
                !ValidColor01(b.g) || !ValidColor01(b.b) || !ValidColor01(b.a) || b.lifetimeMs > 60000)
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            if (rev22.particleBursts.size() >= 256)
                rev22.particleBursts.erase(rev22.particleBursts.begin());
            rev22.particleBursts.emplace_back(ctx.plugin, b);
            return Status::Ok;
        });

        // 0x990F WorldDecalSet (@permission(Gpu))
        scope.Register(Op::WorldDecalSet, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Gpu))
                return Status::Denied;
            const auto q = r.read<abi::WorldDecalSetRequest>();
            const auto& d = q.decal;
            if (!r.Ok() || r.Remaining() || d.id == 0 || !ValidId(d.texture) || !Finite(d.x) ||
                !Finite(d.y) || !Finite(d.z) || !ValidFace(d.face) || !Finite(d.size) || d.size <= 0.0f ||
                d.size > 32.0f || !Finite(d.rotation) || !ValidColor01(d.alpha))
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            if (auto it = rev22.decals.find(d.id);
                it != rev22.decals.end() && it->second.owner != ctx.plugin)
                return Status::Denied;
            rev22.decals[d.id] = {ctx.plugin, d};
            return Status::Ok;
        });

        // 0x9910 WorldDecalRemove (@permission(Gpu))
        scope.Register(Op::WorldDecalRemove, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Gpu))
                return Status::Denied;
            const auto q = r.read<abi::WorldDecalRemoveRequest>();
            if (!r.Ok() || r.Remaining() || q.id == 0)
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            auto it = rev22.decals.find(q.id);
            if (it == rev22.decals.end())
                return Status::NotFound;
            if (it->second.owner != ctx.plugin)
                return Status::Denied;
            rev22.decals.erase(it);
            return Status::Ok;
        });

        // 0x9911 PluginBusPublish -> event 119 PluginBusMessage
        scope.Register(Op::PluginBusPublish, [this](CallContext& ctx, abi::Reader& r, abi::Writer& w) {
            const auto q = r.read<abi::PluginBusPublishRequest>();
            if (!r.Ok() || r.Remaining() || !ValidId(q.topic) || q.payload.size() > kMaxBusPayload)
                return Status::BadArguments;
            std::vector<std::string> targets;
            {
                std::lock_guard lock(rev22.mutex);
                if (auto it = rev22.busSubscriptions.find(q.topic); it != rev22.busSubscriptions.end())
                    targets.assign(it->second.begin(), it->second.end());
            }
            abi::Writer evt;
            evt.write(abi::EventPluginBusMessage{ctx.plugin, q.topic, q.payload});
            uint32_t delivered = 0;
            for (const auto& target : targets) {
                deps.manager.DispatchTo(target, abi::Event::PluginBusMessage, evt);
                ++delivered;
            }
            w.write(abi::PluginBusPublishResponse{delivered});
            return Status::Ok;
        });

        // 0x9912 PluginBusSubscribe
        scope.Register(Op::PluginBusSubscribe, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const auto q = r.read<abi::PluginBusSubscribeRequest>();
            if (!r.Ok() || r.Remaining() || !ValidId(q.topic))
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            if (q.enabled) {
                rev22.busSubscriptions[q.topic].insert(ctx.plugin);
            } else if (auto it = rev22.busSubscriptions.find(q.topic); it != rev22.busSubscriptions.end()) {
                it->second.erase(ctx.plugin);
                if (it->second.empty())
                    rev22.busSubscriptions.erase(it);
            }
            return Status::Ok;
        });

        // 0x9A00 ActorBoneOverrideSet (@permission(Control))
        scope.Register(Op::ActorBoneOverrideSet, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Control))
                return Status::Denied;
            const auto q = r.read<abi::ActorBoneOverrideSetRequest>();
            if (!r.Ok() || r.Remaining() || q.actor == 0 || q.bones.size() > kMaxBones)
                return Status::BadArguments;
            for (const auto& b : q.bones) {
                if (!ValidId(b.bone) || !Finite(b.tx) || !Finite(b.ty) || !Finite(b.tz) || !Finite(b.rx) ||
                    !Finite(b.ry) || !Finite(b.rz) || !Finite(b.sx) || !Finite(b.sy) || !Finite(b.sz))
                    return Status::BadArguments;
            }
            std::lock_guard lock(rev22.mutex);
            if (auto it = rev22.actorBones.find(q.actor);
                it != rev22.actorBones.end() && it->second.owner != ctx.plugin)
                return Status::Denied;
            rev22.actorBones[q.actor] = {ctx.plugin, q.bones};
            return Status::Ok;
        });

        // 0x9A01 ActorBoneOverrideClear (@permission(Control))
        scope.Register(Op::ActorBoneOverrideClear, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Control))
                return Status::Denied;
            const auto q = r.read<abi::ActorBoneOverrideClearRequest>();
            if (!r.Ok() || r.Remaining() || q.actor == 0)
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            auto it = rev22.actorBones.find(q.actor);
            if (it == rev22.actorBones.end())
                return Status::NotFound;
            if (it->second.owner != ctx.plugin)
                return Status::Denied;
            rev22.actorBones.erase(it);
            return Status::Ok;
        });

        // 0x9A02 ActorTintSet (@permission(Control))
        scope.Register(Op::ActorTintSet, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Control))
                return Status::Denied;
            const auto q = r.read<abi::ActorTintSetRequest>();
            if (!r.Ok() || r.Remaining() || q.actor == 0 || !ValidColor01(q.r) || !ValidColor01(q.g) ||
                !ValidColor01(q.b) || !ValidColor01(q.a) || !Finite(q.emissive) || q.emissive < 0.0f ||
                q.emissive > 16.0f)
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            if (auto it = rev22.actorTints.find(q.actor);
                it != rev22.actorTints.end() && it->second.owner != ctx.plugin)
                return Status::Denied;
            rev22.actorTints[q.actor] = {ctx.plugin, q.r, q.g, q.b, q.a, q.emissive};
            return Status::Ok;
        });

        // 0x9A03 ActorScaleSet (@permission(Control))
        scope.Register(Op::ActorScaleSet, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Control))
                return Status::Denied;
            const auto q = r.read<abi::ActorScaleSetRequest>();
            if (!r.Ok() || r.Remaining() || q.actor == 0 || !Finite(q.sx) || q.sx <= 0.0f || q.sx > 32.0f ||
                !Finite(q.sy) || q.sy <= 0.0f || q.sy > 32.0f || !Finite(q.sz) || q.sz <= 0.0f ||
                q.sz > 32.0f)
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            if (auto it = rev22.actorScales.find(q.actor);
                it != rev22.actorScales.end() && it->second.owner != ctx.plugin)
                return Status::Denied;
            rev22.actorScales[q.actor] = {ctx.plugin, q.sx, q.sy, q.sz};
            return Status::Ok;
        });

        // 0x9A04 ServerCustomProjectileSpawn (@permission(World))
        scope.Register(Op::ServerCustomProjectileSpawn,
                       [this](CallContext& ctx, abi::Reader& r, abi::Writer& w) {
                           if (!RequirePerm(ctx, Permission::World))
                               return Status::Denied;
                           const auto q = r.read<abi::ServerCustomProjectileSpawnRequest>();
                           const auto& p = q.projectile;
                           if (!r.Ok() || r.Remaining() || !Finite(p.x) || !Finite(p.y) || !Finite(p.z) ||
                               !Finite(p.vx) || !Finite(p.vy) || !Finite(p.vz) || !Finite(p.gravity) ||
                               !Finite(p.radius) || p.radius <= 0.0f || p.radius > 16.0f || p.bounces < 0 ||
                               p.bounces > 64 || p.tag.size() > kMaxIdLen ||
                               p.trailParticle.size() > kMaxIdLen || p.lifetimeMs > 300000)
                               return Status::BadArguments;
                           std::lock_guard lock(rev22.mutex);
                           const uint64_t id = rev22.nextHandle++;
                           rev22.projectiles[id] = {ctx.plugin, id, p, 0};
                           w.write(abi::ServerCustomProjectileSpawnResponse{id});
                           return Status::Ok;
                       });

        // 0x9A05 ServerCustomProjectileRemove (@permission(World))
        scope.Register(Op::ServerCustomProjectileRemove,
                       [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
                           if (!RequirePerm(ctx, Permission::World))
                               return Status::Denied;
                           const auto q = r.read<abi::ServerCustomProjectileRemoveRequest>();
                           if (!r.Ok() || r.Remaining() || q.id == 0)
                               return Status::BadArguments;
                           std::lock_guard lock(rev22.mutex);
                           auto it = rev22.projectiles.find(q.id);
                           if (it == rev22.projectiles.end())
                               return Status::NotFound;
                           if (it->second.owner != ctx.plugin)
                               return Status::Denied;
                           rev22.projectiles.erase(it);
                           return Status::Ok;
                       });

        // 0x9A06 ServerVolumeFill (@permission(World))
        scope.Register(Op::ServerVolumeFill, [this](CallContext& ctx, abi::Reader& r, abi::Writer& w) {
            if (!RequirePerm(ctx, Permission::World))
                return Status::Denied;
            const auto q = r.read<abi::ServerVolumeFillRequest>();
            int32_t sx = 0, sy = 0, sz = 0;
            size_t total = 0;
            if (!r.Ok() || r.Remaining() || !ValidId(q.blockName) || q.replaceOnly.size() > kMaxIdLen ||
                !ValidVolume(q.volume, sx, sy, sz, total))
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            const uint64_t undoHandle = rev22.nextHandle++;
            rev22.undoEntries[undoHandle] = {ctx.plugin,
                                             q.volume.dimension,
                                             std::min(q.volume.x1, q.volume.x2),
                                             std::min(q.volume.y1, q.volume.y2),
                                             std::min(q.volume.z1, q.volume.z2),
                                             sx,
                                             sy,
                                             sz,
                                             std::vector<std::string>(total, q.replaceOnly)};
            w.write(abi::ServerVolumeFillResponse{static_cast<uint32_t>(total), undoHandle});
            return Status::Ok;
        });

        // 0x9A07 ServerVolumeCopy (@permission(World))
        scope.Register(Op::ServerVolumeCopy, [this](CallContext& ctx, abi::Reader& r, abi::Writer& w) {
            if (!RequirePerm(ctx, Permission::World))
                return Status::Denied;
            const auto q = r.read<abi::ServerVolumeCopyRequest>();
            int32_t sx = 0, sy = 0, sz = 0;
            size_t total = 0;
            if (!r.Ok() || r.Remaining() || !ValidVolume(q.volume, sx, sy, sz, total))
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            const uint64_t bp = rev22.nextHandle++;
            rev22.blueprints[bp] = {ctx.plugin, sx, sy, sz, std::vector<std::string>(total)};
            w.write(abi::ServerVolumeCopyResponse{bp, static_cast<uint32_t>(total)});
            return Status::Ok;
        });

        // 0x9A08 ServerVolumePaste (@permission(World))
        scope.Register(Op::ServerVolumePaste, [this](CallContext& ctx, abi::Reader& r, abi::Writer& w) {
            if (!RequirePerm(ctx, Permission::World))
                return Status::Denied;
            const auto q = r.read<abi::ServerVolumePasteRequest>();
            if (!r.Ok() || r.Remaining() || q.blueprint == 0 || (q.rotation % 90) != 0)
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            auto it = rev22.blueprints.find(q.blueprint);
            if (it == rev22.blueprints.end())
                return Status::NotFound;
            if (it->second.owner != ctx.plugin)
                return Status::Denied;
            const uint32_t count = static_cast<uint32_t>(it->second.blocks.size());
            const uint64_t undoHandle = rev22.nextHandle++;
            rev22.undoEntries[undoHandle] = {ctx.plugin, q.dimension, q.x, q.y, q.z, it->second.sx,
                                             it->second.sy, it->second.sz,
                                             std::vector<std::string>(count)};
            w.write(abi::ServerVolumePasteResponse{count, undoHandle});
            return Status::Ok;
        });

        // 0x9A09 ServerVolumeUndo (@permission(World))
        scope.Register(Op::ServerVolumeUndo, [this](CallContext& ctx, abi::Reader& r, abi::Writer& w) {
            if (!RequirePerm(ctx, Permission::World))
                return Status::Denied;
            const auto q = r.read<abi::ServerVolumeUndoRequest>();
            if (!r.Ok() || r.Remaining() || q.undoHandle == 0)
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            auto it = rev22.undoEntries.find(q.undoHandle);
            if (it == rev22.undoEntries.end())
                return Status::NotFound;
            if (it->second.owner != ctx.plugin)
                return Status::Denied;
            const uint32_t restored = static_cast<uint32_t>(it->second.previous.size());
            rev22.undoEntries.erase(it);
            w.write(abi::ServerVolumeUndoResponse{restored});
            return Status::Ok;
        });

        // 0x9A0A ClientAtmosphereSet (@permission(Gpu))
        scope.Register(Op::ClientAtmosphereSet, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Gpu))
                return Status::Denied;
            const auto q = r.read<abi::ClientAtmosphereSetRequest>();
            const auto& a = q.atmosphere;
            if (!r.Ok() || r.Remaining() || !Finite(a.fogStart) || !Finite(a.fogEnd) || !Finite(a.sunSize) ||
                a.sunSize < 0.0f || a.sunSize > 16.0f || !Finite(a.starBrightness) ||
                a.starBrightness < 0.0f || a.starBrightness > 4.0f || !Finite(a.cloudHeight))
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            if (rev22.atmosphere && rev22.atmosphere->owner != ctx.plugin)
                return Status::Denied;
            rev22.atmosphere = Rev22State::OwnedAtmosphere{ctx.plugin, a};
            return Status::Ok;
        });

        // 0x9A0B ClientAtmosphereClear (@permission(Gpu))
        scope.Register(Op::ClientAtmosphereClear, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Gpu))
                return Status::Denied;
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            if (rev22.atmosphere && rev22.atmosphere->owner != ctx.plugin)
                return Status::Denied;
            rev22.atmosphere.reset();
            return Status::Ok;
        });

        // 0x9A0C AudioEmitterSet (@permission(Control))
        scope.Register(Op::AudioEmitterSet, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Control))
                return Status::Denied;
            const auto q = r.read<abi::AudioEmitterSetRequest>();
            const auto& e = q.emitter;
            if (!r.Ok() || r.Remaining() || e.id == 0 || !ValidId(e.sound) ||
                !ValidAudioCategory(e.category) || !Finite(e.x) || !Finite(e.y) || !Finite(e.z) ||
                !Finite(e.volume) || e.volume < 0.0f || e.volume > 4.0f || !Finite(e.pitch) ||
                e.pitch < 0.1f || e.pitch > 4.0f || !Finite(e.range) || e.range <= 0.0f || e.range > 256.0f)
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            if (auto it = rev22.emitters.find(e.id);
                it != rev22.emitters.end() && it->second.owner != ctx.plugin)
                return Status::Denied;
            rev22.emitters[e.id] = {ctx.plugin, e};
            return Status::Ok;
        });

        // 0x9A0D AudioEmitterRemove (@permission(Control))
        scope.Register(Op::AudioEmitterRemove, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Control))
                return Status::Denied;
            const auto q = r.read<abi::AudioEmitterRemoveRequest>();
            if (!r.Ok() || r.Remaining() || q.id == 0)
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            auto it = rev22.emitters.find(q.id);
            if (it == rev22.emitters.end())
                return Status::NotFound;
            if (it->second.owner != ctx.plugin)
                return Status::Denied;
            rev22.emitters.erase(it);
            return Status::Ok;
        });

        // 0x9A0E ClientWaypointSet (@permission(Control))
        scope.Register(Op::ClientWaypointSet, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Control))
                return Status::Denied;
            const auto q = r.read<abi::ClientWaypointSetRequest>();
            const auto& wp = q.waypoint;
            if (!r.Ok() || r.Remaining() || !ValidId(wp.id) || wp.label.size() > 256 ||
                wp.icon.size() > kMaxIdLen || !Finite(wp.x) || !Finite(wp.y) || !Finite(wp.z) ||
                !Finite(wp.maxDistance) || wp.maxDistance < 0.0f || wp.maxDistance > 100000.0f)
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            if (auto it = rev22.waypoints.find(wp.id);
                it != rev22.waypoints.end() && it->second.owner != ctx.plugin)
                return Status::Denied;
            rev22.waypoints[wp.id] = {ctx.plugin, wp};
            return Status::Ok;
        });

        // 0x9A0F ClientWaypointRemove (@permission(Control))
        scope.Register(Op::ClientWaypointRemove, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Control))
                return Status::Denied;
            const auto q = r.read<abi::ClientWaypointRemoveRequest>();
            if (!r.Ok() || r.Remaining() || !ValidId(q.id))
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            auto it = rev22.waypoints.find(q.id);
            if (it == rev22.waypoints.end())
                return Status::NotFound;
            if (it->second.owner != ctx.plugin)
                return Status::Denied;
            rev22.waypoints.erase(it);
            return Status::Ok;
        });

        // 0x9A10 ClientWaypointClear (@permission(Control))
        scope.Register(Op::ClientWaypointClear, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (!RequirePerm(ctx, Permission::Control))
                return Status::Denied;
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            std::lock_guard lock(rev22.mutex);
            std::erase_if(rev22.waypoints, [&](const auto& p) { return p.second.owner == ctx.plugin; });
            return Status::Ok;
        });
    }
}
