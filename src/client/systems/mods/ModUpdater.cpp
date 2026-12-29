#include "client/systems/mods/ModUpdater.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "client/systems/mods/ModManager.hpp"
#include "network/http/Http.hpp"
#include "util/JsonValue.hpp"
#include "util/Log.hpp"

#include "host/PluginUpdate.hpp"

namespace fs = std::filesystem;

namespace perlin::mods {
    namespace {
        bool HasZipMagic(const std::string& data) {
            return data.size() >= 4 && data[0] == 'P' && data[1] == 'K' &&
                   (data[2] == 0x03 || data[2] == 0x05 || data[2] == 0x07) &&
                   (data[3] == 0x04 || data[3] == 0x06 || data[3] == 0x08);
        }

        bool WriteAll(const fs::path& path, const std::string& data) {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            if (!out)
                return false;
            out.write(data.data(), static_cast<std::streamsize>(data.size()));
            return out.good();
        }
    }

    ModUpdater& ModUpdater::Instance() {
        static ModUpdater instance;
        return instance;
    }

    ModUpdater::~ModUpdater() {
        Stop();
    }

    void ModUpdater::ApplyPendingSwaps(const std::string& modsDirectory) {
        std::error_code ec;
        if (modsDirectory.empty() || !fs::exists(modsDirectory, ec))
            return;
        for (const auto& entry : fs::directory_iterator(modsDirectory, ec)) {
            if (ec)
                break;
            if (!entry.is_regular_file())
                continue;
            const std::string name = entry.path().filename().string();
            if (!name.ends_with(".perlinmod.pending"))
                continue;
            const fs::path target = entry.path().parent_path() / name.substr(0, name.size() - 8);
            std::error_code renameEc;
            fs::rename(entry.path(), target, renameEc);
            if (renameEc) {
                fs::remove(target, renameEc);
                renameEc.clear();
                fs::rename(entry.path(), target, renameEc);
            }
            if (!renameEc)
                Log("mods", "Applied pending update for {}", target.filename().string());
        }
    }

    void ModUpdater::Start(std::string modsDirectory, bool autoDownload) {
        Stop();
        {
            std::lock_guard lock(mutex_);
            modsDir_ = std::move(modsDirectory);
            autoDownload_ = autoDownload;
            stopping_ = false;
        }
        CheckNow();
    }

    void ModUpdater::Stop() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        if (worker_.joinable())
            worker_.join();
    }

    void ModUpdater::SetAutoDownload(bool enabled) {
        std::lock_guard lock(mutex_);
        autoDownload_ = enabled;
    }

    void ModUpdater::CheckNow() {
        {
            std::lock_guard lock(mutex_);
            if (checking_ || stopping_ || modsDir_.empty())
                return;
            checking_ = true;
        }
        if (worker_.joinable())
            worker_.join();
        worker_ = std::thread([this] {
            RunCheck();
        });
    }

    std::vector<ModUpdateEntry> ModUpdater::AvailableUpdates() const {
        std::lock_guard lock(mutex_);
        std::vector<ModUpdateEntry> out;
        out.reserve(updates_.size());
        for (const auto& [_, entry] : updates_)
            out.push_back(entry);
        return out;
    }

    size_t ModUpdater::AvailableCount() const {
        std::lock_guard lock(mutex_);
        return updates_.size();
    }

    bool ModUpdater::Checking() const {
        std::lock_guard lock(mutex_);
        return checking_;
    }

    void ModUpdater::RunCheck() {
        const auto mods = ModManager::Instance().List();
        const std::map<std::string, std::string> headers = {
            {"Accept", "application/vnd.github+json"},
            {"User-Agent", "perlin-mod-updater"},
        };

        std::unordered_map<std::string, ModUpdateEntry> found;
        for (const auto& mod : mods) {
            {
                std::lock_guard lock(mutex_);
                if (stopping_)
                    break;
            }
            if (!mod.enabled || mod.updateUrl.empty() || !ValidateUpdateUrl(mod.updateUrl))
                continue;

            const auto res = http::GetUrl(mod.updateUrl, headers, 15);
            if (res.status != 200 || res.body.empty()) {
                if (res.status == 403 || res.status == 429)
                    LogWarn("mods", "Update check rate-limited for {}", mod.name);
                continue;
            }

            json::Value root;
            std::string error;
            if (!json::Value::Parse(res.body, root, error) || !root.IsObject())
                continue;

            const json::Value* tagVal = root.Find("tag_name");
            const std::string tag = tagVal ? tagVal->StringOr("") : std::string();
            if (tag.empty() || !IsNewerVersion(tag, mod.version))
                continue;

            const json::Value* assets = root.Find("assets");
            if (!assets || !assets->IsArray())
                continue;

            for (const json::Value& asset : assets->ArrayOrEmpty()) {
                if (!asset.IsObject())
                    continue;
                const auto getStr = [&](const char* key) {
                    const json::Value* v = asset.Find(key);
                    return v ? v->StringOr("") : std::string();
                };
                const std::string assetName = getStr("name");
                const std::string assetUrl = getStr("browser_download_url");
                if (!MatchReleaseAsset(assetName, mod.name, mod.updateAsset))
                    continue;
                if (!ValidateUpdateUrl(assetUrl))
                    continue;

                ModUpdateEntry entry;
                entry.modId = mod.name;
                entry.currentVersion = mod.version;
                entry.latestVersion = tag;
                entry.assetName = assetName;
                entry.assetUrl = assetUrl;
                if (auto digest = ParseSha256Digest(getStr("digest")))
                    entry.sha256 = *digest;
                entry.targetPath = mod.path;
                found[mod.name] = std::move(entry);
                break;
            }
        }

        bool autoDownload = false;
        {
            std::lock_guard lock(mutex_);
            updates_ = std::move(found);
            checking_ = false;
            autoDownload = autoDownload_;
        }

        if (autoDownload) {
            std::vector<std::string> ids;
            {
                std::lock_guard lock(mutex_);
                for (const auto& [id, _] : updates_)
                    ids.push_back(id);
            }
            for (const auto& id : ids)
                UpdateMod(id);
        }
    }

    bool ModUpdater::DownloadAndStage(ModUpdateEntry& entry) {
        const auto res = http::GetUrl(entry.assetUrl, {{"User-Agent", "perlin-mod-updater"}}, 60);
        if (res.status != 200 || res.body.empty()) {
            entry.error = "HTTP " + std::to_string(res.status);
            return false;
        }
        if (!HasZipMagic(res.body)) {
            entry.error = "invalid .perlinmod archive";
            return false;
        }

        std::error_code ec;
        const fs::path stageDir = fs::path(modsDir_) / ".updates";
        fs::create_directories(stageDir, ec);
        const fs::path tmpPath = stageDir / (entry.modId + ".perlinmod.tmp");
        if (!WriteAll(tmpPath, res.body)) {
            entry.error = "failed to write staging file";
            return false;
        }

        const fs::path target = entry.targetPath.empty()
                                    ? fs::path(modsDir_) / (entry.modId + ".perlinmod")
                                    : fs::path(entry.targetPath);
        std::error_code renameEc;
        fs::rename(tmpPath, target, renameEc);
        if (renameEc) {
            const fs::path pending = target.string() + ".pending";
            renameEc.clear();
            fs::rename(tmpPath, pending, renameEc);
            if (renameEc) {
                fs::remove(tmpPath, ec);
                entry.error = "failed to stage update";
                return false;
            }
            entry.pendingRestart = true;
        }
        entry.error.clear();
        return true;
    }

    bool ModUpdater::UpdateMod(const std::string& modId) {
        ModUpdateEntry copy;
        {
            std::lock_guard lock(mutex_);
            auto it = updates_.find(modId);
            if (it == updates_.end() || it->second.downloading)
                return false;
            it->second.downloading = true;
            copy = it->second;
        }
        const bool ok = DownloadAndStage(copy);
        {
            std::lock_guard lock(mutex_);
            if (auto it = updates_.find(modId); it != updates_.end()) {
                it->second = copy;
                it->second.downloading = false;
            }
        }
        return ok;
    }
}
