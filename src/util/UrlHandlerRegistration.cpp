#include "util/UrlHandlerRegistration.hpp"

#include "util/FileIo.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <vector>

#if defined(_WIN32) && !defined(PERLIN_UWP)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shlobj.h>
#endif

#ifdef PERLIN_HAS_XDG_URL_HANDLER
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace perlin::platform {

    std::string OpenedFile(std::string_view argument) {
        constexpr std::string_view scheme = "file://";
        std::string path(argument);
        if (argument.starts_with(scheme)) {
            path.clear();
            const std::string_view link = argument.substr(scheme.size());
            for (size_t i = 0; i < link.size(); ++i) {
                unsigned value = 0;
                if (link[i] == '%' && i + 2 < link.size() &&
                    std::from_chars(link.data() + i + 1, link.data() + i + 3, value, 16).ptr ==
                        link.data() + i + 3) {
                    path += static_cast<char>(value);
                    i += 2;
                } else
                    path += link[i];
            }
        }
        std::string end = path.size() > kModExtension.size() ? path.substr(path.size() - kModExtension.size())
                                                             : std::string();
        std::ranges::transform(end, end.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return end == kModExtension && !path.starts_with('-') ? path : std::string();
    }

    std::string QuoteDesktopExec(std::string_view executable) {
        std::string quoted = "\"";
        for (char c : executable) {
            if (c == '"' || c == '`' || c == '$' || c == '\\')
                quoted += '\\';
            quoted += c;
        }
        quoted += '"';
        return quoted;
    }

    std::string BuildDesktopEntry(std::string_view executable, std::string_view categories,
                                  std::string_view mimeType) {
        std::string text = "[Desktop Entry]\nName=Perlin\nExec=";
        text += QuoteDesktopExec(executable);
        text += " %u\nType=Application\nNoDisplay=true\nCategories=";
        text += categories;
        text += "\nMimeType=";
        text += mimeType;
        text += ";\n";
        return text;
    }

#if defined(_WIN32) && !defined(PERLIN_UWP)

    namespace {
        class RegistryKey {
        public:
            RegistryKey() = default;
            ~RegistryKey() {
                if (key)
                    RegCloseKey(key);
            }
            RegistryKey(const RegistryKey&) = delete;
            RegistryKey& operator=(const RegistryKey&) = delete;

            bool Create(HKEY parent, const char* path) {
                return RegCreateKeyExA(parent, path, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) ==
                       ERROR_SUCCESS;
            }
            void SetDefault(const std::string& value) const {
                Set(nullptr, value);
            }
            void Set(const char* name, const std::string& value) const {
                RegSetValueExA(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                               static_cast<DWORD>(value.size() + 1));
            }
            HKEY Handle() const {
                return key;
            }

        private:
            HKEY key = nullptr;
        };

        std::string ReadDefault(const std::string& path) {
            char text[MAX_PATH * 2]{};
            DWORD bytes = sizeof text;
            return RegGetValueA(HKEY_CURRENT_USER, path.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, text,
                                &bytes) == ERROR_SUCCESS
                       ? std::string(text)
                       : std::string();
        }
    }

    bool RegisterWindowsProtocol(const std::string& classKey, const std::string& description,
                                 const std::string& executable) {
        RegistryKey root;
        if (!root.Create(HKEY_CURRENT_USER, classKey.c_str()))
            return false;
        std::string exe = executable;
        std::replace(exe.begin(), exe.end(), '/', '\\');
        root.SetDefault(description);
        root.Set("URL Protocol", "");
        if (RegistryKey icon; icon.Create(root.Handle(), "DefaultIcon"))
            icon.SetDefault(exe);
        if (RegistryKey command; command.Create(root.Handle(), "shell\\open\\command"))
            command.SetDefault("\"" + exe + "\" \"%1\"");
        return true;
    }

    bool RegisterModFiles(const std::string& executable) {
        std::string exe = executable;
        std::replace(exe.begin(), exe.end(), '/', '\\');
        const std::string command = "\"" + exe + "\" \"%1\"";
        const std::string type = "Software\\Classes\\Perlin.Mod";
        const std::string extension = "Software\\Classes\\" + std::string(kModExtension);
        // Explorer loads all its icons again after a change, so an unchanged entry stays as it is.
        if (ReadDefault(type + "\\shell\\open\\command") == command && ReadDefault(extension) == "Perlin.Mod")
            return true;
        RegistryKey file, mod;
        if (!mod.Create(HKEY_CURRENT_USER, type.c_str()) ||
            !file.Create(HKEY_CURRENT_USER, extension.c_str()))
            return false;
        mod.SetDefault("Perlin Mod");
        if (RegistryKey icon; icon.Create(mod.Handle(), "DefaultIcon"))
            icon.SetDefault(exe);
        if (RegistryKey open; open.Create(mod.Handle(), "shell\\open\\command"))
            open.SetDefault(command);
        file.SetDefault("Perlin.Mod");
        file.Set("Content Type", std::string(kModMimeType));
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
        return true;
    }

#elif defined(PERLIN_HAS_XDG_URL_HANDLER)

    namespace {
        std::filesystem::path ApplicationsDirectory() {
            if (const char* data = std::getenv("XDG_DATA_HOME"); data && *data)
                return std::filesystem::path(data) / "applications";
            if (const char* home = std::getenv("HOME"); home && *home)
                return std::filesystem::path(home) / ".local/share/applications";
            return {};
        }

        bool Run(const std::vector<std::string>& command) {
            // Everything that allocates comes before the fork.
            std::vector<char*> arguments;
            for (const std::string& part : command)
                arguments.push_back(const_cast<char*>(part.c_str()));
            arguments.push_back(nullptr);
            const pid_t child = fork();
            if (child == 0) {
                const int devnull = open("/dev/null", O_WRONLY);
                if (devnull >= 0) {
                    dup2(devnull, 1);
                    dup2(devnull, 2);
                }
                execvp(arguments.front(), arguments.data());
                _exit(127);
            }
            if (child > 0)
                waitpid(child, nullptr, 0);
            return child > 0;
        }

        bool SetDefaultHandler(const std::string& desktopFileName, const std::string& mimeType) {
            return Run({"xdg-mime", "default", desktopFileName, mimeType});
        }
    }

    bool RegisterXdgHandler(const std::string& desktopFileName, std::string_view categories,
                            const std::string& mimeType, const std::string& executable) {
        std::string exe = executable;
        if (const char* appimage = std::getenv("APPIMAGE"); appimage && *appimage)
            exe = appimage;
        const std::filesystem::path dir = ApplicationsDirectory();
        if (dir.empty())
            return false;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        const std::string desktop = BuildDesktopEntry(exe, categories, mimeType);
        const std::filesystem::path path = dir / desktopFileName;
        std::string existing;
        if (std::ifstream in(path); in)
            file::ReadRest(in, existing);
        if (existing == desktop)
            return true;
        std::ofstream(path, std::ios::trunc) << desktop;
        return SetDefaultHandler(desktopFileName, mimeType);
    }

    bool RegisterModFiles(const std::string& executable) {
        const std::filesystem::path applications = ApplicationsDirectory();
        if (applications.empty())
            return false;
        // Linux knows a file type by this description, not by its ending alone.
        const std::filesystem::path mime = applications.parent_path() / "mime";
        const std::filesystem::path description = mime / "packages" / "io.perlin.client.xml";
        const std::string text =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<mime-info xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\">\n"
            "  <mime-type type=\"" +
            std::string(kModMimeType) + "\">\n    <comment>Perlin Mod</comment>\n    <glob pattern=\"*" +
            std::string(kModExtension) + "\"/>\n  </mime-type>\n</mime-info>\n";
        if (file::Read(description) != text) {
            std::error_code ec;
            std::filesystem::create_directories(description.parent_path(), ec);
            if (!file::Write(description, text))
                return false;
            Run({"update-mime-database", mime.string()});
        }
        return RegisterXdgHandler("perlin-mod.desktop", "Game;", std::string(kModMimeType), executable);
    }

#else

    bool RegisterModFiles(const std::string&) {
        return false;
    }

#endif

}
