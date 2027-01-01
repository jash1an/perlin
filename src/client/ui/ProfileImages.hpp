#pragma once
#include "client/systems/resources/TextureLoader.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace perlin::entity {
    struct SkinData;
}

namespace perlin::session {
    struct TabPlayer;
}

namespace perlin::ui {
    class SceneEmitter;
    class UiAssets;

    // The Xbox ID in the JSON of #profile_image_options, such as {"type":1,"userId":"2535..."}. Empty when
    // it asks for nothing, or for something other than the face of a player.
    std::string ProfileImageXuid(std::string_view options);

    // The front of the head with its hat, or no pixels when the skin has no head.
    // A texture with more pixels than usual gives up to `mostDetail` pixels for one of the usual ones.
    Texture SkinFace(const entity::SkinData& skin, int mostDetail = 8);

    // Keeps the head of a skin with the textures of the interface. The key of the head that the chat and the list of players show. Reading a model takes a while: with
    // `modelDrawn`, which the caller clears in every frame, one model is read and the others wait with the
    // default head.
    std::string KeepHead(UiAssets& assets, const std::string& uuid, const entity::SkinData* skin,
                         bool* modelDrawn = nullptr);

    // The faces behind profile_image_renderer. Bedrock downloads a portrait of the player's skin. Perlin
    // draws it from the skin that the server sent. As in Bedrock, nothing is drawn without a picture.
    class ProfileImages {
    public:
        explicit ProfileImages(UiAssets& assets) : assets(assets) {}
        static ProfileImages& Instance();

        // The image source of a player's face. A new player's face is there after the next update.
        std::string Source(const std::string& xuid);
        // Looks for the faces that were asked for. The player's own skin goes before the one in the list.
        void Update(std::span<const session::TabPlayer> players, std::string_view ownXuid,
                    const std::shared_ptr<const entity::SkinData>& ownSkin);
        // Changes when Source() has another answer for a player that was asked for.
        uint32_t Revision() const {
            return revision;
        }
        // The sources that nothing uses any more, until `release` could let go of them.
        template <class F> void Release(F&& release) {
            std::erase_if(unused, release);
        }

    private:
        struct Picture {
            uint64_t serial = 0;
            std::string key;
        };
        UiAssets& assets;
        std::map<std::string, Picture, std::less<>> pictures;
        std::vector<std::string> unused;
        uint32_t revision = 0;
    };

    void RegisterProfileImages(SceneEmitter& emitter);
}
