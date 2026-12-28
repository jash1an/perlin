#pragma once
#include "client/screen/PauseNavigation.hpp"
#include "client/ui/Notifications.hpp"
#include "perlin_abi.h"
#include "client/features/mods/ScreenReplacements.hpp"
#include "host/PluginDataCodec.hpp"
#include "client/systems/camera/Camera.hpp"
#include "client/systems/actor/EntityTracker.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/input/Input.hpp"
#include "client/systems/input/InputManager.hpp"
#include "client/systems/audio/SoundSystem.hpp"
#include "client/systems/particle/ParticleSystem.hpp"
#include "client/systems/player/LocalPlayer.hpp"
#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/systems/renderer/DynamicLights.hpp"
#include "client/systems/gfx/RenderContext.hpp"
#include "client/ui/ChatLog.hpp"
#include "util/TaskGroup.hpp"
#include "client/systems/audio/Capture.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/hand/HandRenderer.hpp"
#include "client/systems/mods/ModManager.hpp"
#include "client/systems/mods/ModUiRequest.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/renderer/Fog.hpp"
#include "client/ui/Hud.hpp"
#include "util/ModSocket.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <glm/glm.hpp>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include "client/systems/mods/GfxGeometry.hpp"
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace perlin::gpu {
    class ModGpuHub;
}

namespace perlin {
    class PackChoices;
    class TexturePack;
    namespace replay {
        class Studio;
    }
    struct LocalBreakState {
        bool active = false;
        int x = 0, y = 0, z = 0;
        float progress = 0.0f;
    };

    class ModHost {
    public:
        using Clock = std::chrono::steady_clock;
        using TimePoint = Clock::time_point;

        struct ScreenFlags {
            bool death = false, inventory = false, workbench = false, pause = false, disconnect = false,
                 editor = false, form = false;
            int pauseView = pause_view::kMenu;
        };
        struct FrameStats {
            int fps = 0;
            bool debugOn = false;
        };
        class Window {
        public:
            virtual ~Window() = default;
            virtual bool Available() const = 0;
            virtual void Quit() = 0;
            virtual void SetClipboard(const std::string& text) = 0;
            virtual std::string GetClipboard() = 0;
            virtual void OpenUrl(const std::string& url) = 0;
            virtual void SetTitle(const std::string& title) = 0;
            virtual void ReleaseCursor() = 0;
            virtual bool Focused() = 0;
            virtual bool Minimized() = 0;
        };

        struct Deps {
            mods::ModManager& manager;
            Window& window;
            mods::UiRequest& uiRequest;
            gpu::ModGpuHub& gpuHub;
            TexturePack& texturePack;
            Camera& camera;
            Options& options;
            const ui::HudState& hudState;
            std::unique_ptr<LevelRenderer>& levelRenderer;
            HandRenderer& handRenderer;
            Input& input;
            InputManager& inputManager;
            entity::EntityTracker& previewEntities;
            LocalPlayer& player;
            ui::ChatLog& chat;
            entity::EntityRenderer& entityRenderer;
            audio::SoundSystem& sounds;
            audio::AudioEngine& audioEngine;
            particle::ParticleSystem& particles;
            std::unique_ptr<RenderContext>& renderer;
            std::unique_ptr<GameSession>& session;
            TaskGroup& tasks;
            float& rainLevel;
            float& thunderLevel;
            std::function<ScreenFlags()> screenFlags;
            std::function<FrameStats()> frameStats;
            std::function<uint64_t()> hudTicks;
            std::function<bool()> replayHidesHud;
            std::function<bool()> replayPlaying;
            std::function<void()> reloadResources;
            std::function<void()> takeScreenshot;
            std::function<void()> applyTexturePacks;
            std::function<void()> applyShaderPack;
            std::function<void(const std::string&)> joinServer;
            std::function<LocalBreakState()> localBreak;
            std::function<replay::Studio&()> studio;
            std::function<bool()> headless;
            LightRegistry* lighting = nullptr;
            ui::Notifications* notifications = nullptr;
#if PERLIN_API_REVISION >= 15
            struct DiscordPresence {
                std::string appId;
                std::string details;
                std::string state;
                std::string largeImage;
                std::string largeText;
                std::string smallImage;
                std::string smallText;
                std::string button1Label;
                std::string button1Url;
                std::string button2Label;
                std::string button2Url;
                bool operator==(const DiscordPresence&) const = default;
            };
            std::function<void(const std::optional<DiscordPresence>&)> setDiscordPresence;
#endif
            PackChoices* packChoices = nullptr;
            std::function<void(bool)> packChanged{};
            std::function<bool(abi::ClientFormState&)> readForm{};
            std::function<bool(uint64_t, int)> chooseForm{};
            std::function<bool(abi::ClientBookState&)> readBook{};
            std::function<abi::Status(abi::Op, abi::Reader&, abi::Writer&)> applicationOp{};
        };

        explicit ModHost(Deps d) : deps(std::move(d)) {}

        Deps deps;

        void SetupMods();
        void SetupModPlayerApi();
        void SetupModWorldApi();
        void RegisterClientAccess();
        void RegisterExtendedAccess();
        void RegisterBlockOps();
        void RegisterTerrainOps();
        void RegisterEntityOps();
        void SetupModClientApi();
        void SetupModInteractionApi();
        void SetupModActions();
        void SetupModAdvanced();
        void SetupModAutomation();
        void SetupModLighting();
        void DropModLighting(const std::string& plugin);
        void SyncModLightingWorld(Level* level, int dimension);
        void CollectModLights(std::vector<dynlight::Light>& out);
        bool ModFullbright() const {
            return deps.lighting && deps.lighting->PluginFullbright();
        }
        void SetupModExtensions();
        void DropModExtensions(const std::string& plugin);
        void PumpModExtensions();
        [[nodiscard]] bool hasScreenReplacement(abi::ScreenRoute route) const {
            return extension.replacements.contains(route);
        }
        bool ReplaceScreen(abi::ScreenRoute route, int w, int h);
        void ApplyModPostEffect(FrameParams& params);
        void SetupModHooks();
        void RegisterHudHooks();
        void RegisterRenderHooks();
        void RegisterScreenHooks();
        void RegisterWorldHooks();
        void ToggleMod(const std::string& name);
        void PumpMods(GameSession* live, Level* level, ui::Hud* hudPtr, float dt);
        void TickMods(GameSession* live);
        bool InterceptOutgoing(GameSession* live, const std::string& text);
        bool FilterIncomingChat(const std::string& line);
        void UpdateModLayer(ui::Hud& hud, bool forceScreen = false);
        void ApplyModHud(ui::HudState& s);
        void NoteModSound(const std::string& name, double x, double y, double z, float volume, float pitch);
        void MergePluginCommands(GameSession* live);
        void StartModHttp(const std::string& plugin, uint32_t id, std::string method, std::string url,
                          int timeoutMs, std::vector<std::pair<std::string, std::string>> headers,
                          std::vector<uint8_t> body, std::string savePath = {});
        abi::Screen CurrentScreen() const;
        void ApplyModCamera(float& fov, glm::mat4& viewEffect);
        void DropModHooks(const std::string& plugin);
        std::chrono::steady_clock::time_point nextPluginStats{};
        std::vector<std::string> pluginStats;
        void ApplyModDebugLines(std::vector<std::string>& left, std::vector<std::string>& right);
        void ApplyModFog(FogState& fog);
        std::optional<abi::ItemPhysicsData> ActiveItemPhysics() const;
        std::optional<abi::HurtColorData> ActiveHurtColor() const;
        std::optional<abi::HotbarSelectionData> ActiveHotbarSelection() const;

        bool ModClientTime(double& worldTicks);
        bool ModClientWeather(float& rain, float& thunder);
        bool BetaHandAnimations() const { return deps.options.BetaAnimations(); }
        HandSettings ModHand();

        std::optional<uint32_t> ModOutline();
        void DrawModTint(int fbW, int fbH);
        int ModFrameLimit(int fps) const;
        void PumpModHooks(GameSession* live);
        void SetupModExtra();
        void HandTickHook(abi::Event event);
        void SetupModRev2();
        void PumpModRev2();
        void DropModRev2(const std::string& plugin);
        void SetupModRev22();
        void DropModRev22(const std::string& plugin);
        void PumpModRev22(float dt);
        void RebuildBlockRemap();
        bool DetachCamera(float dt, glm::vec3 eye, PerspectiveMode& mode, bool& showSelf);
        bool DetachTakesLook();
        bool CameraDetachActive();
        bool DetachedPlayerView(glm::vec3& eye, float& yaw, float& pitch);
        void DetachLook(float dyaw, float dpitch);
        void PrepareModBones(entity::EntityRenderer::FrameIn& in);
        void PumpModExtra(GameSession* live);
        void DropModExtra(const std::string& plugin);
        void ApplyModSlotOverlays(ui::HudState& state);
        void ApplyModSkins(std::vector<entity::Entity>& entities);
        void PrepareModRender(entity::EntityRenderer::FrameIn& in);
        bool DispatchModInteract(abi::InteractKind kind, int x, int y, int z, int face, uint64_t entity);
        bool DispatchModSlotClick(int slot, bool right, bool shift);
        bool DispatchModToast(const std::string& title, const std::string& body);
        void PumpModInput(mods::ModManager& mm);
        void DrawModGfx(int fbW, int fbH, bool hudBand);

        GameSession* modLive = nullptr;
        // Content the server announced over the mod channel (revision 3), for ContentList.
        std::vector<abi::ContentEntry> modContent;
        std::atomic<uint32_t> remoteApiRevision{0};
        GameSession* modChannelSession = nullptr;
        void PumpModChannel(GameSession* live, mods::ModManager& mm);
        Level* modLevel = nullptr;
        ui::Hud* modHud = nullptr;
        float modDt = 0.0f;
        int modGuiW = 0, modGuiH = 0;
        std::mutex modMutex;
        struct ModLighting {
            std::mutex mutex;
            Level* level = nullptr;
            int dimension = -1;
            uint64_t generation = 0;
            struct Point {
                double x, y, z;
                float level;
            };
            std::map<std::string, std::vector<Point>> points;
        } modLighting;
        struct ModAdvanced {
            std::mutex mutex;
            abi::CameraControlState camera;
            TimePoint cameraUntil;
            abi::ModelPose pose;
            bool lookTaken = false;
            glm::dvec3 lookDir{0.0, 0.0, -1.0};
            TimePoint poseUntil;
            struct DrawSet {
                TimePoint until;
                std::vector<entity::EntityRenderer::FrameIn::ModLine> lines;
            };
            std::map<std::string, DrawSet> lines;
            std::map<std::string, std::pair<TimePoint, std::vector<uint32_t>>> drops;
            std::map<std::string, std::pair<TimePoint, std::vector<uint32_t>>> outDrops;
            std::array<float, 16> viewProjection{};
            std::vector<entity::EntityRenderer::FrameIn::ModLine> frameLines;
        } modAdv;
        struct ModRev2 {
            std::mutex mutex;
            std::string detachPlugin;
            abi::CameraDetachState detach;
            TimePoint detachUntil;
            bool detachActive = false;
            glm::dvec3 detachPos{0.0};
            glm::vec3 playerEye{0.0f};
            float playerYaw = 0.0f, playerPitch = 0.0f;
            float detachYaw = 0.0f, detachPitch = 0.0f;
            std::map<std::string, abi::BlockRemapData> remaps;
            std::map<std::string, std::vector<abi::TerrainMaterial>> materials;
            size_t remapPaletteCount = 0;
            abi::BlockRemapStateData remapState;
            struct VariableSet {
                TimePoint until;
                uint64_t world;
                std::vector<abi::MolangNumeric> variables;
            };
            std::map<std::pair<std::string, uint64_t>, VariableSet> variables;
            entity::EntityRenderer::FrameIn::ModVariables frameVariables;
            std::map<std::string, std::shared_ptr<entity::EntityRenderer::FrameIn::VariableWatch>> watches;
            entity::EntityRenderer::FrameIn::Watches frameWatches;
            struct BoneSet {
                TimePoint until;
                std::vector<entity::EntityRenderer::FrameIn::ModBone> bones;
            };
            std::map<std::pair<std::string, uint64_t>, BoneSet> bones;
            std::unordered_map<uint64_t, std::vector<entity::EntityRenderer::FrameIn::ModBone>> frameBones;
            std::map<std::string, std::pair<TimePoint, abi::AnimationStyleData>> styles;
        } modRev2;
        struct ModHooks {
            using TimePoint = std::chrono::steady_clock::time_point;
            mutable std::mutex mutex;
            std::map<std::string, std::map<abi::HudElement, abi::HudElementState>> hud;
            std::map<std::string, abi::DebugLinesData> debug;
            std::pair<TimePoint, abi::FogOverride> fog;
            std::pair<TimePoint, abi::ScreenTintData> tint;
            std::pair<TimePoint, abi::ItemPhysicsData> itemPhysics;
            std::pair<TimePoint, abi::HurtColorData> hurtColor;
            std::map<std::string, std::map<abi::HudElement, abi::HudTransform>> hudTransforms;
            std::pair<TimePoint, abi::HotbarSelectionData> hotbarSelection;
#if PERLIN_API_REVISION >= 15
            std::pair<TimePoint, abi::DiscordPresenceData> discordPresence;
            std::optional<Deps::DiscordPresence> discordLast;
#endif
            std::pair<TimePoint, abi::ClientTimeData> time;
            std::pair<TimePoint, abi::ClientWeatherData> weather;
            std::pair<TimePoint, abi::BlockOutlineData> outline;
            std::pair<TimePoint, abi::ViewModelData> viewModel;
            struct AttachedMesh {
                TimePoint until;
                abi::EntityMeshData data;
            };
            std::map<std::string, AttachedMesh> attachedMeshes;
            struct EntityRule {
                TimePoint until;
                abi::EntityOverride rule;
            };
            std::map<std::string, std::map<std::string, EntityRule>> entities;
            struct Mesh {
                TimePoint until;
                abi::WorldMeshData data;
            };
            std::map<std::string, Mesh> meshes;
            std::map<std::string, abi::FrameLimitData> frame;
            struct Button {
                std::string plugin;
                abi::ScreenButtonDef def;
            };
            std::vector<Button> buttons;
            std::string customOwner, customTitle;
            bool customOpen = false;
            std::string customFocus;
            bool customTabDown = false, customActivateDown = false;
            std::vector<std::string> tooltipLines;
            std::set<std::string> loadingHidden;
            std::map<std::string, abi::SkinOverrideData> skins;
            uint64_t skinSerial = 0;
            std::map<std::string, abi::AmbientSoundData> ambient;
            std::vector<std::pair<std::string, abi::EventServerPing>> pings;
            std::atomic<uint32_t> nextPing{1};
            std::vector<std::pair<std::string, std::string>> packs;
            std::vector<abi::ParticleRequest> particles;
            bool windowFocused = true, windowMinimized = false;
        } modHooks;
        struct ExtensionState {
            std::mutex mutex;
            bool assetsDirty = false;
            std::map<std::string, std::set<uint64_t>> voices;
            std::map<std::string, audio::Volumes> mixers;
            ScreenReplacements<abi::ScreenRoute::Asset> replacements;
            std::map<std::string, std::pair<TimePoint, abi::PostEffectData>> effects;
            struct OwnedChunk {
                std::string owner;
                uint64_t incarnation;
            };
            std::map<std::pair<int, int>, OwnedChunk> chunks;
            Level* chunkLevel = nullptr;
            uint64_t chunkGeneration = 0;
        } extension;
        mods::PluginAsync pluginAsync{mods::PluginDataCodec};
        void RefreshModMixerLocked();
        struct ModExtra {
            struct Overlay {
                TimePoint until;
                bool forever = true;
                abi::SlotOverlayData data;
            };
            std::mutex mutex;
            std::map<std::string, std::unique_ptr<util::SocketSet>> sockets;
            std::map<std::string, Overlay> overlays;
            std::map<std::string, std::set<uint32_t>> streams;
            audio::Capture capture;
            std::string micOwner;
            uint32_t micRate = 16000, micFrame = 320;
            std::vector<int16_t> micPending;
            std::string pendingJoin;
            std::atomic<float> pingMs{-1.0f};
            TimePoint rateAt, sweepAt;
            uint64_t rateIn = 0, rateOut = 0, rateBytesIn = 0, rateBytesOut = 0;
            float perSecond[4] = {0, 0, 0, 0};
        } modExtra;
        std::vector<entity::EntityRenderer::FrameIn::ModMesh> modFrameMeshes;
        std::vector<entity::EntityRenderer::FrameIn::AttachedMesh> modFrameAttached;
        struct ScreenButtonView {
            abi::ScreenButtonDef def;
            bool hover = false;
        };
        std::vector<ScreenButtonView> modScreenButtons;
        bool modLayerOnScreen = false;
        std::string modLayerButtons;
        std::unordered_map<uint64_t, entity::EntityRenderer::FrameIn::ModStyle> modFrameStyles;
        std::unordered_map<std::string, entity::EntityRenderer::FrameIn::ModStyle> modFrameTypeStyles;
        std::map<std::string, std::shared_ptr<const entity::SkinData>> modSkinCache;
        std::map<std::pair<uint64_t, uint64_t>, std::shared_ptr<const entity::SkinData>> composedModSkins;
        uint64_t modSkinCacheSerial = 0;
        std::vector<std::pair<std::string, abi::EventHttp>> modHttp;
        std::atomic<int> modHttpActive{0};
        std::vector<abi::EventSound> modSounds;
        std::map<std::string, bool> modKeyDown;
        TimePoint nextLocalActorSweep{};
        std::optional<TimePoint> saveOptionsAt;
        bool modWasConnected = false, modWasDead = false;
        bool modGrabMouseWas = false, modGrabKeyboardWas = false;
        std::atomic<int> modFbW{0}, modFbH{0};
        std::mutex modNativeMutex;
        abi::NativeHandles modNative;
        bool modNativeReady = false;
        struct ModGfxTexture {
            uint32_t gpu = 0;
            uint64_t version = 0;
            int width = 0, height = 0;
            bool linear = true;
        };
        std::unordered_map<std::string, ModGfxTexture> modGfxTextures;
        struct ModGfxCached {
            uint64_t serial = 0;
            bool streaming = false;
            uint32_t mesh = 0;
            mods::gfx_detail::Geometry geometry;
        };
        std::unordered_map<std::string, ModGfxCached> modGfxCache;
        std::vector<mods::GfxLayer> modGfxLayerSnapshot;
        int modLastDim = 0, modLastSlot = -1;
        uint32_t modLastHurt = 0, modTitleSerial = 0;
        abi::Screen modLastScreen = abi::Screen::None;
        std::unordered_set<uint64_t> modEntityIds;
        std::vector<uint64_t> modEntityOrder;
        // Reused, because mods read all entities in every frame.
        std::vector<entity::Entity> modEntities, modQueryEntities;
        bool modEntitySeeded = false;
        std::string modToastText, modTitleText, modSubtitleText;
        TimePoint modToastUntil, modTitleStart;
        int modTitleFadeIn = 500, modTitleStay = 3500, modTitleFadeOut = 1000;
        uint64_t modLayerVersion = 0;
        int modLayerW = 0, modLayerH = 0;
        bool modLayerShown = false;
        uint64_t pluginCommandsVersion = 0;
        const GameSession* commandSession = nullptr;
        bool commandsPublished = false;
        uint32_t modCommandsVersion = 0;
        struct Rev22State {
            struct OwnedPostEffect {
                std::string owner;
                abi::PostEffectPass pass;
            };
            struct OwnedDynamicLight {
                std::string owner;
                abi::DynamicLight light;
            };
            struct OwnedCameraPath {
                std::string owner;
                std::vector<abi::CameraKeyframe> keyframes;
                bool loop = false;
                bool relative = false;
                float elapsedMs = 0.0f;
            };
            struct CameraShakeState {
                std::string owner;
                float intensity = 0.0f;
                float durationMs = 0.0f;
                float elapsedMs = 0.0f;
                float frequency = 0.0f;
            };
            struct OwnedAudioDsp {
                std::string owner;
                abi::AudioDspPreset preset;
            };
            struct OwnedDecal {
                std::string owner;
                abi::WorldDecal decal;
            };
            struct OwnedActorBones {
                std::string owner;
                std::vector<abi::BoneTransform> bones;
            };
            struct OwnedActorTint {
                std::string owner;
                float r = 1, g = 1, b = 1, a = 1, emissive = 0;
            };
            struct OwnedActorScale {
                std::string owner;
                float sx = 1, sy = 1, sz = 1;
            };
            struct OwnedProjectile {
                std::string owner;
                uint64_t id = 0;
                abi::CustomProjectile data;
                uint32_t ageMs = 0;
            };
            struct VolumeBlueprint {
                std::string owner;
                int32_t sx = 0, sy = 0, sz = 0;
                std::vector<std::string> blocks;
            };
            struct VolumeUndoEntry {
                std::string owner;
                abi::Dimension dimension = abi::Dimension::Overworld;
                int32_t x1 = 0, y1 = 0, z1 = 0;
                int32_t sx = 0, sy = 0, sz = 0;
                std::vector<std::string> previous;
            };
            struct OwnedAtmosphere {
                std::string owner;
                abi::AtmosphereOverride value;
            };
            struct OwnedEmitter {
                std::string owner;
                abi::SpatialEmitter emitter;
            };
            struct OwnedWaypoint {
                std::string owner;
                abi::WorldWaypoint waypoint;
            };

            std::mutex mutex;
            uint64_t nextHandle = 1;
            std::map<std::string, OwnedPostEffect> postEffects;
            std::unordered_map<uint64_t, OwnedDynamicLight> dynamicLights;
            std::unordered_map<uint64_t, OwnedCameraPath> cameraPaths;
            std::optional<CameraShakeState> cameraShake;
            std::map<abi::AudioCategory, OwnedAudioDsp> audioDsp;
            std::vector<std::pair<std::string, abi::ParticleBurst>> particleBursts;
            std::unordered_map<uint64_t, OwnedDecal> decals;
            std::map<std::string, std::set<std::string>> busSubscriptions;
            std::unordered_map<uint64_t, OwnedActorBones> actorBones;
            std::unordered_map<uint64_t, OwnedActorTint> actorTints;
            std::unordered_map<uint64_t, OwnedActorScale> actorScales;
            std::unordered_map<uint64_t, OwnedProjectile> projectiles;
            std::unordered_map<uint64_t, VolumeBlueprint> blueprints;
            std::unordered_map<uint64_t, VolumeUndoEntry> undoEntries;
            std::optional<OwnedAtmosphere> atmosphere;
            std::unordered_map<uint64_t, OwnedEmitter> emitters;
            std::map<std::string, OwnedWaypoint> waypoints;
        } rev22;
        mods::OpScope scope{deps.manager};

    private:
        void SyncModGfxTextures();
        void RefreshModGfxLayers();
    };
}
