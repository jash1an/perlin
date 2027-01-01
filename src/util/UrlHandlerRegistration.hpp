#pragma once
#include <string>
#include <string_view>

namespace perlin::platform {

    inline constexpr std::string_view kModExtension = ".perlinmod";
    inline constexpr std::string_view kModMimeType = "application/x-perlinmod";

    // The path of a file that the system asks Perlin to open, as a path or as a file:// link. Empty for anything else.
    std::string OpenedFile(std::string_view argument);
    // Opens files of this type with Perlin, for this user. macOS reads it from the app itself.
    bool RegisterModFiles(const std::string& executable);

    std::string QuoteDesktopExec(std::string_view executable);
    std::string BuildDesktopEntry(std::string_view executable, std::string_view categories,
                                  std::string_view mimeType);

#if defined(_WIN32) && !defined(PERLIN_UWP)
    bool RegisterWindowsProtocol(const std::string& classKey, const std::string& description,
                                 const std::string& executable);
#elif defined(__APPLE__)
#elif (defined(__linux__) && !defined(__ANDROID__)) || defined(__FreeBSD__) || defined(__OpenBSD__) ||       \
    defined(__NetBSD__)
#define PERLIN_HAS_XDG_URL_HANDLER 1
    bool RegisterXdgHandler(const std::string& desktopFileName, std::string_view categories,
                            const std::string& mimeType, const std::string& executable);
#endif

}
