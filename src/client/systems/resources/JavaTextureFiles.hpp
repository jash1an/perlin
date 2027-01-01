#pragma once
#include <filesystem>
#include <string>

// Skins and capes of Java players, kept between runs. A texture never changes, its name is the hash of its picture.
namespace perlin::javatextures {
    // The PNG of a path like /texture/<hash>, or nothing.
    std::string Load(const std::string& path);
    void Keep(const std::string& path, const std::string& png);
    void Forget(const std::string& path);
    // Deletes the files that were not used for the longest time.
    void Prune(const std::filesystem::path& folder, size_t most);
    std::filesystem::path Folder();
}
