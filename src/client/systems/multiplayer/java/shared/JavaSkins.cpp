#include "client/systems/multiplayer/java/shared/JavaSkins.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "client/systems/resources/SkinLoader.hpp"
#include "client/systems/resources/JavaTextureFiles.hpp"
#include "network/http/Http.hpp"
#include "network/http/Session.hpp"
#include <algorithm>
#include <list>
#include <mutex>
#include <unordered_map>
#include <vector>
namespace perlin::java {
    namespace {
        // Worth another try: the server did not answer, or asked for patience.
        bool Temporary(const http::Response& response) {
            return response.status == 0 || response.status == 408 || response.status == 429 ||
                   response.status >= 500;
        }

        // A lobby brings a hundred skins at once. Connections stay open between them, which saves the
        // three round trips that a new one needs before it can ask.
        http::Response RequestTexture(const std::string& path) {
#ifdef __EMSCRIPTEN__
            // The browser keeps its own.
            return http::Request("textures.minecraft.net", 443, true, "GET", path, {}, {}, {}, 8);
#else
            static std::mutex mutex;
            // Not destroyed, a download can still run when the program ends.
            static auto& idle = *new std::vector<std::unique_ptr<http::Session>>;
            constexpr size_t mostIdle = 8;
            std::unique_ptr<http::Session> session;
            {
                std::lock_guard lock(mutex);
                if (!idle.empty()) {
                    session = std::move(idle.back());
                    idle.pop_back();
                }
            }
            if (!session)
                session = std::make_unique<http::Session>(http::Session::Use::Ping);
            auto response = session->Request("textures.minecraft.net", 443, true, "GET", path, {}, {},
                                             {{"User-Agent", "Perlin"}}, 8);
            if (response.status != 0) {
                std::lock_guard lock(mutex);
                if (idle.size() < mostIdle)
                    idle.push_back(std::move(session));
            }
            return response;
#endif
        }

        // Returns the picture of a MinecraftCapes profile.
        bool MinecraftCape(std::string& bytes, bool& retry) {
            json::Value profile;
            std::string error;
            if (!json::Value::Parse(bytes, profile, error))
                return false;
            for (const auto field : {"animated_cape_url", "cape_url"}) {
                const auto* value = profile.Find(field);
                if (!value)
                    continue;
                const auto& link = value->StringOrEmpty();
                const auto slash = link.find('/', 8);
                if (!link.starts_with("https://") || slash == link.npos || link.size() > 2048 ||
                    link.find_first_of("\r\n\\") != link.npos)
                    continue;
                const auto host = link.substr(8, slash - 8);
                if (host != "minecraftcapes.net" && !host.ends_with(".minecraftcapes.net"))
                    continue;
                auto asset = http::GetUrlSystemFirst(link, {}, 5);
                if (asset.status == 200 && asset.body.starts_with("\x89PNG")) {
                    bytes = std::move(asset.body);
                    return true;
                }
                retry = retry || Temporary(asset);
            }
            const auto* textures = profile.Find("textures");
            const auto* cape = textures ? textures->Find("cape") : nullptr;
            if (!cape)
                return false;
            const std::string encoded = cape->StringOrEmpty();
            return DecodeTextureBase64(encoded, bytes, 3 * 1024 * 1024);
        }

        bool ProviderCape(std::string_view key, Texture& image,
                          std::shared_ptr<const std::vector<uint8_t>>& frames, bool& retry) {
            const std::string id(key.substr(key.find(':') + 1));
            std::string url;
            if (key.starts_with("optifine:"))
                url = "http://s.optifine.net/capes/" + id + ".png"; // it has no HTTPS
            else if (key.starts_with("labymod:"))
                url = "https://dl.labymod.net/capes/" + id;
            else if (key.starts_with("minecraftcapes:"))
                url = "https://api.minecraftcapes.net/profile/" + id;
            else
                return false;
            auto response = http::GetUrlSystemFirst(url, {}, 5);
            if (response.status != 200 || response.body.size() > 3 * 1024 * 1024) {
                retry = retry || Temporary(response);
                return false;
            }
            std::string bytes = std::move(response.body);
            if (key.starts_with("minecraftcapes:") && !MinecraftCape(bytes, retry))
                return false;
            return ReadProviderCape(bytes, image, frames);
        }

        // The first service that knows the player wins.
        bool ProviderCapes(std::string_view keys, Texture& image,
                           std::shared_ptr<const std::vector<uint8_t>>& frames, bool& retry) {
            while (!keys.empty()) {
                const auto end = keys.find('|');
                if (ProviderCape(keys.substr(0, end), image, frames, retry))
                    return true;
                keys.remove_prefix(end == keys.npos ? keys.size() : end + 1);
            }
            return false;
        }
    }

    bool ReadProviderCape(const std::string& bytes, Texture& image,
                          std::shared_ptr<const std::vector<uint8_t>>& frames) {
        if (bytes.size() < 33 || bytes.size() > 3 * 1024 * 1024 || !bytes.starts_with("\x89PNG\r\n\x1a\n") ||
            bytes.compare(12, 4, "IHDR") != 0)
            return false;
        const auto* png = reinterpret_cast<const unsigned char*>(bytes.data());
        if (png[16] || png[17] || png[20] || png[21])
            return false;
        const int w = png[18] * 256 + png[19], h = png[22] * 256 + png[23];
        constexpr int kMaxPixels = 2048 * 4096;
        Texture raw;
        if (w < 22 || h < 17 || w > 2048 || w * h > kMaxPixels ||
            !LoadTextureMemory(png, bytes.size(), raw) || raw.width != w || raw.height != h)
            return false;
        // Animated capes have their frames below each other.
        if (w % 64 == 0 && h >= w && h % (w / 2) == 0) {
            image.width = w;
            image.height = w / 2;
            image.pixels.assign(raw.pixels.begin(), raw.pixels.begin() + size_t(w) * image.height * 4);
            frames = std::make_shared<const std::vector<uint8_t>>(std::move(raw.pixels));
            return true;
        }
        // Some services send only the used corner of the 64x32 layout, at any scale.
        int width = 64;
        if (w % 22 == 0 && h == w / 22 * 17)
            width = w / 22 * 64;
        else if (w % 46 == 0 && h == w / 46 * 22)
            width = w / 46 * 64;
        else
            while (width < w || (width / 2 < h && w != width))
                width *= 2;
        if (width > 2048)
            return false;
        image.width = width;
        image.height = width / 2;
        image.pixels.assign(size_t(width) * image.height * 4, 0);
        for (int y = 0; y < std::min(h, image.height); ++y)
            std::copy_n(raw.pixels.data() + size_t(y) * w * 4, size_t(w) * 4,
                        image.pixels.data() + size_t(y) * width * 4);
        return true;
    }

    std::shared_ptr<const entity::SkinData>
    DownloadTextures(const Textures& textures,
                     std::promise<std::shared_ptr<const entity::SkinData>> skinReady,
                     std::atomic<bool>& incomplete) {
        bool retry = false;
        auto data = std::make_shared<entity::SkinData>();
        data->skinId = "java:" + textures.skin;
        data->slim = textures.slim;
        auto load = [&retry](const std::string& path, bool cape, Texture& image) {
            if (path.empty() || TexturePath("https://textures.minecraft.net" + path) != path)
                return false;
            struct Entry {
                std::string key;
                Texture texture;
            };
            static std::mutex mutex;
            static std::list<Entry> lru;
            static std::unordered_map<std::string, std::list<Entry>::iterator> cache;
            const std::string key = (cape ? "cape:" : "skin:") + path;
            {
                std::lock_guard lock(mutex);
                if (auto it = cache.find(key); it != cache.end()) {
                    lru.splice(lru.begin(), lru, it->second);
                    image = it->second->texture;
                    return true;
                }
            }
            const auto read = [&](const std::string& png) {
                return ValidTexturePng(png, cape) &&
                       LoadTextureMemory(reinterpret_cast<const unsigned char*>(png.data()), png.size(),
                                         image);
            };
            if (const std::string kept = javatextures::Load(path); kept.empty() || !read(kept)) {
                if (!kept.empty())
                    javatextures::Forget(path);
                const auto response = RequestTexture(path);
                if (response.status != 200 || !read(response.body)) {
                    retry = retry || Temporary(response);
                    return false;
                }
                javatextures::Keep(path, response.body);
            }
            {
                std::lock_guard lock(mutex);
                if (!cache.contains(key)) {
                    lru.push_front({key, image});
                    cache.emplace(key, lru.begin());
                    while (lru.size() > 256) {
                        cache.erase(lru.back().key);
                        lru.pop_back();
                    }
                }
            }
            return true;
        };
        Texture skin, cape;
        if (load(textures.skin, false, skin)) {
            if (skin.height == 32) {
                if (!UpgradeLegacySkinTexture(skin)) {
                    skinReady.set_value({});
                    return {};
                }
                data->legacyUpgraded = true;
                data->slim = false;
                bool opaqueHat = true;
                for (int y = 0; y < 16; y++)
                    for (int x = 32; x < 64; x++)
                        if (skin.pixels[(y * 64 + x) * 4 + 3] < 128)
                            opaqueHat = false;
                if (opaqueHat)
                    for (int y = 0; y < 16; y++)
                        for (int x = 32; x < 64; x++)
                            skin.pixels[(y * 64 + x) * 4 + 3] = 0;
            }
            // The base head and body must be opaque, while the outer layer remains transparent.
            const auto opaque = [&](int x0, int y0, int x1, int y1) {
                for (int y = y0; y < y1; y++)
                    for (int x = x0; x < x1; x++)
                        skin.pixels[(y * 64 + x) * 4 + 3] = 255;
            };
            opaque(0, 0, 32, 16);
            opaque(0, 16, 64, 32);
            opaque(16, 48, 48, 64);
            data->skinWidth = skin.width;
            data->skinHeight = skin.height;
            data->skinRgba = std::move(skin.pixels);
        }
        // A published skin is immutable. Adding a cape gets a new appearance
        // serial so the renderer rebuilds the layers for it.
        const bool hasPreview =
            (!textures.capeOverride.empty() || !textures.cape.empty()) && !data->skinRgba.empty();
        skinReady.set_value(hasPreview ? data : nullptr);
        std::shared_ptr<const std::vector<uint8_t>> frames;
        const bool provider = ProviderCapes(textures.capeOverride, cape, frames, retry);
        if (provider || load(textures.cape, true, cape)) {
            if (hasPreview) {
                data = std::make_shared<entity::SkinData>(*data);
                data->serial = entity::NextSkinSerial();
            }
            data->providerCape = provider;
            data->capeFrames = std::move(frames);
            data->capeWidth = cape.width;
            data->capeHeight = cape.height;
            data->capeRgba = std::move(cape.pixels);
        }
        incomplete.store(retry);
        if (data->skinRgba.empty() && data->capeRgba.empty())
            return {};
        return data;
    }
}
