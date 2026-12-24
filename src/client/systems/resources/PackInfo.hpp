#pragma once
#include "client/systems/resources/TextureLoader.hpp"

#include <string>
#include <filesystem>

namespace perlin {
    struct Subpack {
        std::string folderName;
        std::string name;
        int memoryTier = 0;
    };

    struct PackMeta {
        std::string name;
        std::string description;
        std::string version;
        std::string uuid;
        bool hasManifest = false;
        bool hasIcon = false;
        Texture icon;
        std::vector<Subpack> subpacks;
    };

    PackMeta ReadPackMeta(const std::filesystem::path& path, const std::string& language = "en_US");
}
