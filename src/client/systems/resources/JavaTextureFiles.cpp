#include "client/systems/resources/JavaTextureFiles.hpp"

#include "network/java/JavaTextures.hpp"
#include "util/FileIo.hpp"
#include "util/Paths.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <system_error>
#include <vector>

namespace perlin::javatextures {
    namespace fs = std::filesystem;

    namespace {
        constexpr size_t kMostFiles = 4000;

        fs::path FileOf(const std::string& path) {
            constexpr std::string_view folder = "/texture/";
            if (java::TexturePath("https://textures.minecraft.net" + path) != path)
                return {};
            return Folder() / (path.substr(folder.size()) + ".png");
        }
    }

    fs::path Folder() {
        return fs::path(paths::DataDir()) / "cache" / "java_textures";
    }

    std::string Load(const std::string& path) {
        const fs::path file = FileOf(path);
        if (file.empty())
            return {};
        std::string png = file::Read(file);
        if (!png.empty()) {
            std::error_code ec;
            fs::last_write_time(file, fs::file_time_type::clock::now(), ec);
        }
        return png;
    }

    void Keep(const std::string& path, const std::string& png) {
        const fs::path file = FileOf(path);
        if (file.empty() || png.empty())
            return;
        static std::once_flag pruned;
        std::call_once(pruned, [] {
            Prune(Folder(), kMostFiles);
        });
        // Two skins can arrive at once, and another Perlin can read the folder.
        static std::atomic<unsigned> serial{0};
        const fs::path part =
            file.string() + "." +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count() + serial++) + ".part";
        std::error_code ec;
        if (file::Write(part, png))
            fs::rename(part, file, ec);
        if (ec || !fs::exists(file, ec))
            fs::remove(part, ec);
    }

    void Forget(const std::string& path) {
        std::error_code ec;
        if (const fs::path file = FileOf(path); !file.empty())
            fs::remove(file, ec);
    }

    void Prune(const fs::path& folder, size_t most) {
        struct Kept {
            fs::file_time_type used;
            fs::path path;
        };
        std::vector<Kept> files;
        std::error_code ec;
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code stat;
            files.push_back({it->last_write_time(stat), it->path()});
        }
        if (files.size() <= most)
            return;
        std::ranges::sort(files, std::ranges::greater{}, &Kept::used);
        for (size_t i = most; i < files.size(); ++i)
            fs::remove(files[i].path, ec);
    }
}
