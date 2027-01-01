#include "client/ui/ProfileImages.hpp"

#include "client/systems/actor/EntityTracker.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/multiplayer/session/Views.hpp"
#include "client/systems/resources/SkinModel.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/ui/HudFeed.hpp"
#include "client/ui/SceneEmit.hpp"
#include "client/ui/SkinPreview.hpp"
#include "util/JsonValue.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace perlin::ui {
    namespace {
        constexpr int kModelFaceSize = 32;
        // Of a head in the chat or in the list of players, which is small.
        constexpr int kIconDetail = 4;
        constexpr size_t kMostPictures = 256;

        // The usual head can be cut out of the texture. Other heads have to be drawn.
        bool NeedsModel(const entity::SkinData& skin) {
            return !skin.geometryJson.empty() && !skin.legacyUpgraded &&
                   (skin.persona || skin.skinWidth > 64 || !ClassicModelName(skin.geometryName));
        }

        Texture ModelFace(const entity::SkinData& skin) {
            attachable::GeometryLibrary library;
            library.Load(skin.geometryJson);
            const auto* body = library.Find(skin.geometryName);
            // The usual player on a texture with more pixels.
            if (!skin.persona && ClassicModelName(skin.geometryName) &&
                (!body || body->textureWidth != static_cast<float>(skin.skinWidth)))
                return {};
            std::vector<HeadModel> models{{body, &skin.skinRgba, skin.skinWidth, skin.skinHeight}};
            if (skin.face)
                models.push_back({library.Find(skin.face->geometry), &skin.face->rgba, skin.face->width,
                                  skin.face->height});
            return RenderFace(models, kModelFaceSize);
        }
    }

    std::string ProfileImageXuid(std::string_view options) {
        // The kinds that Bedrock knows and that show the head of an Xbox account, or its picture.
        constexpr int headshotByXuid = 1, gamerPictureByXuid = 5;
        json::Value parsed;
        std::string error;
        if (options.empty() || !json::Value::Parse(options, parsed, error) || !parsed.IsObject())
            return {};
        const auto* type = parsed.Find("type");
        const auto* user = parsed.Find("userId");
        if (!type || !type->IsNumber() || !user || !user->IsString())
            return {};
        const double kind = std::trunc(type->NumberOr());
        const std::string& xuid = user->StringOrEmpty();
        const bool number = std::ranges::all_of(xuid, [](char c) {
            return c >= '0' && c <= '9';
        });
        if ((kind != headshotByXuid && kind != gamerPictureByXuid) || !number || xuid == "0" ||
            xuid.size() > 20)
            return {};
        return xuid;
    }

    Texture SkinFace(const entity::SkinData& skin, int mostDetail) {
        if (NeedsModel(skin))
            if (Texture face = ModelFace(skin); !face.pixels.empty())
                return face;
        if (!SkinHasHead(skin.skinWidth, skin.skinHeight))
            return {};
        return SkinHeadTexture(skin.skinRgba, skin.skinWidth, std::min(skin.skinWidth / 64, mostDetail));
    }

    std::string KeepHead(UiAssets& assets, const std::string& uuid, const entity::SkinData* skin,
                         bool* modelDrawn) {
        const auto usual = [&assets] {
            if (!assets.HasHead("default"))
                assets.SetHead("default", DefaultHeadTexture());
            return std::string("default");
        };
        if (!skin || skin->skinRgba.empty())
            return usual();
        std::string key = uuid + ":" + std::to_string(skin->serial);
        if (assets.HasHead(key))
            return key;
        if (modelDrawn && NeedsModel(*skin) && std::exchange(*modelDrawn, true))
            return usual();
        Texture face = SkinFace(*skin, kIconDetail);
        // Kept as well, so that the model is not read again for every frame.
        assets.SetHead(key, face.pixels.empty() ? DefaultHeadTexture() : std::move(face));
        return key;
    }

    ProfileImages& ProfileImages::Instance() {
        static ProfileImages images(UiAssets::Instance());
        return images;
    }

    std::string ProfileImages::Source(const std::string& xuid) {
        if (xuid.empty())
            return {};
        if (const auto known = pictures.find(xuid); known != pictures.end())
            return known->second.key.empty() ? std::string() : "mchead:" + known->second.key;
        // The text of a server can name any number of players that are not there.
        if (pictures.size() >= kMostPictures)
            std::erase_if(pictures, [](const auto& entry) {
                return entry.second.key.empty();
            });
        if (pictures.size() < kMostPictures)
            pictures.emplace(xuid, Picture{});
        return {};
    }

    void ProfileImages::Update(std::span<const session::TabPlayer> players, std::string_view ownXuid,
                               const std::shared_ptr<const entity::SkinData>& ownSkin) {
        bool modelDrawn = false;
        for (auto& [xuid, picture] : pictures) {
            const entity::SkinData* skin = ownSkin && xuid == ownXuid ? ownSkin.get() : nullptr;
            if (!skin)
                if (const auto listed = std::ranges::find(players, xuid, &session::TabPlayer::xuid);
                    listed != players.end())
                    skin = listed->skin.get();
            const uint64_t serial = skin ? skin->serial : 0;
            if (picture.serial == serial && (picture.key.empty() || assets.HasHead(picture.key)))
                continue;
            // Reading a model takes a while, so a full list of players is spread over several frames.
            if (skin && NeedsModel(*skin) && std::exchange(modelDrawn, true))
                continue;
            Texture face = skin ? SkinFace(*skin) : Texture{};
            const std::string old = std::exchange(picture.key, {});
            if (!face.pixels.empty()) {
                picture.key = "profile:" + xuid + ":" + std::to_string(serial);
                assets.SetHead(picture.key, std::move(face));
                std::erase(unused, "mchead:" + picture.key);
            }
            picture.serial = serial;
            if (old != picture.key) {
                if (!old.empty())
                    unused.push_back("mchead:" + old);
                ++revision;
            }
        }
    }

    void RegisterProfileImages(SceneEmitter& emitter) {
        emitter.Register("profile_image_renderer", [](const LNode& n, SceneWriter& out) {
            const auto* options = n.bag.Find("#profile_image_options");
            if (!options || n.w <= 0 || n.h <= 0 || n.alpha <= 0)
                return;
            const auto source = ProfileImages::Instance().Source(ProfileImageXuid(options->StringOrEmpty()));
            if (source.empty())
                return;
            ImageStyle style;
            style.alpha = n.alpha;
            out.Image(n.ax, n.ay, n.w, n.h, n.layer, source, style);
        });
    }
}
