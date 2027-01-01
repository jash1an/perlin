#pragma once
#include "WardrobePanel.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/resources/SkinDownload.hpp"
#include "client/systems/resources/SkinLoader.hpp"
#include "client/systems/resources/TextureLoader.hpp"

#include <memory>
#include <mutex>

#include <chrono>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace perlin::screen {
    // The signed-in Java account's own capes, read from the Minecraft services API.
    struct JavaWardrobe {
        std::mutex mutex;
        std::string authPath, error;
        bool ready = false;
        struct Cape {
            std::string file, id, name;
        };
        std::vector<Cape> capes;
        std::string activeId, uploadedSkin, baseCape;
        // The skin that the account really wears. Without a picture it is not known.
        Texture skin;
        bool slim = false;
        unsigned skinSerial = 0;
        std::string notice; // for the player, once
    };
    struct JavaWardrobeChange {
        std::string skinPath, capeId;
        bool slim = false, javaCape = false, hideCape = false;
        bool uploadSkin = false, capeChanged = false;
    };
    struct WardrobeState {
        std::shared_ptr<JavaWardrobe> java;
        wardrobe_ui::Panel panel;
        platform::SkinResult download;
        std::weak_ptr<wardrobe_ui::Lookup> downloadLookup;
        std::vector<wardrobe_ui::Row> collection;
        std::string imported;
        int line = 0;
        bool skinOpen = false, capeOpen = false, drag = false;
        float yaw = -25.0f, pitch = 0.0f, dragX = 0.0f, dragY = 0.0f;
        int previewSerial = 0;
        uint64_t lookupSerial = 0;
        std::string previewKey, previewSource;
        std::vector<std::string> skins, capes;
        std::chrono::steady_clock::time_point listedAt;
        std::unordered_map<std::string, std::string> stamp;
        std::unordered_map<std::string, bool> slimGuess;
        std::string skin, cape;
        bool init = false;
        // The chosen skin keeps its name but has another model than the one that is worn.
        bool modelChanged = false;
        std::map<std::string, bool> slim;
        // Whether the worn skin is another than the one of the Java account, and for what that was found out.
        std::string javaSkinKey;
        bool offJava = false;
        LoadedSkin previewLoaded;
        attachable::GeometryLibrary previewModel;
    };
}
