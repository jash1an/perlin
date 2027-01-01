#include "client/application/ClientApplication.hpp"
#include "client/platform/AppPlatform.hpp"
#include "client/screen/screens/pause/PauseScreen.hpp"
#include "client/services/discord/DiscordLaunch.hpp"
#include "client/systems/mods/ModManager.hpp"
#include "client/systems/storage/WorldImport.hpp"
#include "client/systems/resources/SkinImport.hpp"
#include "client/systems/resources/SkinLoader.hpp"
#include "util/FileIo.hpp"
#include "util/Log.hpp"
#include "util/Paths.hpp"
#include "util/PackPath.hpp"
#include "util/Strings.hpp"

#include <algorithm>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace perlin {
    namespace {
        bool IsModelFile(const std::string& path) {
            return str::Lower(path).ends_with(".json");
        }

        // Phones hand over a copy of their own.
        void DropStagedCopy(const std::filesystem::path& file) {
            std::error_code ec;
            if (std::filesystem::equivalent(file.parent_path(), paths::DataDir() + "/imports", ec))
                std::filesystem::remove(file, ec);
        }

        // The picture has taken the model with its name along already.
        bool CameWithPicture(const std::vector<std::string>& files, const std::string& model) {
            return std::ranges::any_of(files, [name = str::Lower(model)](const std::string& file) {
                std::string picture = str::Lower(file);
                if (!picture.ends_with(".png"))
                    return false;
                picture.resize(picture.size() - 4);
                return name == picture + ".json" || name == picture + ".geo.json" ||
                       name == picture + ".geometry.json";
            });
        }
    }

    void ClientApplication::importSkinPack(const std::filesystem::path& file) {
        const std::filesystem::path data = paths::DataDir();
        const bool inWardrobe = pause.IsOpen() && pause.view == pause_view::kWardrobe;
        auto& wardrobe = pause.wardrobe;
        const auto added = AddSkinPack(file, data / "skins", data / "capes");
        std::string message;
        if (!added) {
            message = added.error();
        } else {
            for (const AddedSkin& skin : added->skins) {
                const std::string path = skin.file.generic_string();
                if (skin.slim) {
                    options.skinSlim[path] = *skin.slim;
                    wardrobe.slim[path] = *skin.slim;
                }
                if (skin.name.empty() || skin.name == skin.file.stem().string())
                    continue;
                const std::string key = "skin:local/" + skin.file.filename().string();
                options.wardrobeNames[key] = skin.name;
                wardrobe.panel.names[key] = skin.name;
            }
            options.Save();
            message = "Added " + std::to_string(added->skins.size()) +
                      (added->skins.size() == 1 ? " skin" : " skins");
            if (added->capes)
                message += " and " + std::to_string(added->capes) + (added->capes == 1 ? " cape" : " capes");
            if (added->refused)
                message += ", " + std::to_string(added->refused) + " refused: " + added->refusal;
            if (inWardrobe) {
                wardrobe.imported = added->skins.front().file.generic_string();
                wardrobe.panel.Open(screen::wardrobe_ui::Tab::Skins);
            }
        }
        wardrobe.panel.message = message;
        wardrobe.listedAt = {};
        chat.AddMessage(message, hudAnim.ticks);
        pause.optionsUi.signature.clear();
    }

    // The picture came before, or is the skin that is chosen in the wardrobe.
    void ClientApplication::importSkinModel(const std::filesystem::path& file) {
        namespace fsys = std::filesystem;
        auto& wardrobe = pause.wardrobe;
        const fsys::path skin = wardrobe.imported.empty() ? wardrobe.skin : wardrobe.imported;
        std::error_code ec;
        if (skin.empty() ||
            !fsys::equivalent(skin.parent_path(), fsys::path(paths::DataDir()) / "skins", ec)) {
            wardrobe.panel.message = "Choose one of your skins for this model first";
        } else if (const auto given = GiveSkinModel(skin, file); !given) {
            wardrobe.panel.message = given.error();
        } else {
            wardrobe.imported = skin.generic_string();
            wardrobe.modelChanged = true;
            wardrobe.panel.Open(screen::wardrobe_ui::Tab::Skins);
        }
        wardrobe.listedAt = {};
        pause.optionsUi.signature.clear();
    }

    void ClientApplication::importDroppedFiles() {
        namespace fsys = std::filesystem;
        auto files = platform->TakeDropped();
        const std::vector<std::string> opened = std::exchange(args.openFiles, {});
        files.insert(files.end(), opened.begin(), opened.end());
        std::ranges::stable_partition(files, [](const std::string& path) {
            return !IsModelFile(path);
        });
        for (const std::string& dropped : files) {

            if (dropped.starts_with(discord::kLaunchUrlPrefix)) {
                if (const std::string server = discord::ServerFromUrl(dropped); !server.empty())
                    serverBrowser.JoinServer(server);
                continue;
            }
            std::error_code e;
            const bool galleryOpen = pause.IsOpen() && pause.view == pause_view::kScreenshots;
            const auto src = galleryOpen ? paths::PackPath(dropped) : fsys::path(dropped);
            const std::string ext = str::Lower(src.extension().string());
            if (pause.IsOpen() && pause.TakeReportPicture(dropped))
                continue;
            if (galleryOpen && screen::screenshots::Catalog::Supported(src)) {
                pause.gallery.dirty = true;
                if (pause.gallery.Import(src)) {
                    pause.gallery.refresh = true;
                    pause.gallery.message = "Image imported";
                } else
                    pause.gallery.message = "Could not import image";
                continue;
            }
            if (replayStudio.ImportMedia(dropped))
                continue;
            if (ext == ".mcworld" || (ext == ".zip" && storage::IsWorldArchive(src))) {
                const bool staged = fsys::equivalent(src.parent_path(), paths::DataDir() + "/imports", e);
                worldLibrary.Import(src, staged);
                continue;
            }
            if ((ext == ".mcpack" || ext == ".zip") && IsSkinPack(src)) {
                importSkinPack(src);
                DropStagedCopy(src);
                continue;
            }
            const bool onShaders = pause.IsOpen() && pause.view == pause_view::kOptions &&
                                   (pause.optionsUi.page == options_page::kShaderPacks ||
                                    (pause.panelSaved && pause.optionsUi.page == options_page::kMain &&
                                     pause.panel.page == screen::settings::Page::Shaders));
            const bool inWardrobe = pause.IsOpen() && pause.view == pause_view::kWardrobe;
            if (inWardrobe && ext == ".json") {
                if (!CameWithPicture(files, dropped))
                    importSkinModel(src);
                DropStagedCopy(src);
                continue;
            }
            const bool onWardrobe = inWardrobe && ext == ".png";
            const bool onMods = pause.IsOpen() && pause.view == pause_view::kMods;
            const bool wardrobePanel = onWardrobe;
            const bool dropIsCape = wardrobePanel
                                        ? pause.wardrobe.panel.tab == screen::wardrobe_ui::Tab::Capes
                                        : str::Lower(src.filename().string()).contains("cape");
            const char* sub =
                onWardrobe         ? (dropIsCape ? "capes" : "skins")
                : ext == ".mcpack" ? "texturepacks"
                : ext == ".wasm" || ext == ".luau" || ext == ".lua" || ext == ".perlinmod" || onMods ? "mods"
                : onShaders ? "shaderpacks"
                            : "texturepacks";
            if (ext == ".perlinreplay") {
                replayLibrary.Import(dropped);
                continue;
            }
            if (!onWardrobe && ext != ".lua" && ext != ".luau" && ext != ".wasm" && ext != ".zip" &&
                ext != ".mcpack" && ext != ".perlinmod" && !fsys::is_directory(src, e))
                continue;
            fsys::path destDir = fsys::path(paths::DataDir()) / sub;
            if (ext == ".wasm")
                destDir /= src.stem();
            fsys::create_directories(destDir, e);
            auto destination = destDir / src.filename();
            if (wardrobePanel && !dropIsCape) {
                const auto added = AddSkin(src, destDir);
                if (!added) {
                    pause.wardrobe.panel.message = added.error();
                    continue;
                }
                destination = *added;
                e.clear();
            } else if (wardrobePanel) {
                destination.replace_extension(".png");
                SkinConfig cfg;
                cfg.capePath = src.string();
                LoadedSkin test;
                std::string error;
                if (!LoadSkinConfig(cfg, test, error)) {
                    pause.wardrobe.panel.message = "Invalid cape PNG";
                    continue;
                }
                const auto stem = src.stem().string();
                if (!fsys::equivalent(src, destination, e)) {
                    e.clear();
                    for (int i = 2; fsys::exists(destination, e); ++i)
                        destination = destDir / (stem + "_" + std::to_string(i) + ".png");
                    if (!e)
                        fsys::copy_file(src, destination, e);
                }
                if (e)
                    pause.wardrobe.panel.message = "Could not import PNG";
            } else
                fsys::copy(src, destination,
                           fsys::copy_options::overwrite_existing | fsys::copy_options::recursive, e);
            if (!e)
                DropStagedCopy(src);
            if (!e && std::ranges::contains(opened, dropped)) {
                // A double click on a file must not hand it what the player allowed another mod of that name.
                const std::string name = src.stem().string() + "=";
                if (std::erase_if(options.approvedMods, [&](const std::string& entry) {
                        return entry.starts_with(name);
                    })) {
                    options.Save();
                    mods::ModManager::Instance().SetApproved(options.approvedMods);
                }
                notifications.Push("Mod added", src.stem().string() + ": see Mods to allow and set it up",
                                   ui::NoticeKind::Plugin);
            }
            chat.AddMessage(e ? "Could not add " + src.filename().string()
                              : "Added " + src.filename().string() + " to " + sub,
                            hudAnim.ticks);
            pause.packUi.foundAt = {};
            pause.panel.scanResources = pause.panel.scanShaders = {};
            pause.panel.descriptions.clear();
            if (wardrobePanel && !e) {
                pause.wardrobe.imported = destination.generic_string();
                pause.wardrobe.panel.Open(dropIsCape ? screen::wardrobe_ui::Tab::Capes
                                                     : screen::wardrobe_ui::Tab::Skins);
            }
            pause.wardrobe.listedAt = {};
            pause.optionsUi.signature.clear();
        }
    }
}
