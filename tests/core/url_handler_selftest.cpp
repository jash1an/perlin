#include "util/EnvVar.hpp"
#include "util/UrlHandlerRegistration.hpp"
#include "util/FileIo.hpp"

#include "../support/TempDirectory.hpp"
#include "../support/SavedEnvironment.hpp"
#include <gtest/gtest.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>

namespace {

    std::string ReferenceEntry(const std::string& exe, const std::string& categories,
                               const std::string& mime) {
        std::string quoted = "\"";
        for (char c : exe) {
            if (c == '"' || c == '`' || c == '$' || c == '\\')
                quoted += '\\';
            quoted += c;
        }
        quoted += '"';
        return "[Desktop Entry]\nName=Perlin\nExec=" + quoted +
               " %u\nType=Application\nNoDisplay=true\nCategories=" + categories + "\nMimeType=" + mime +
               ";\n";
    }

    std::string Slurp(const std::filesystem::path& p) {
        return perlin::file::Read(p);
    }
}

TEST(UrlHandler, QuotesDesktopCommands) {
    std::mt19937 rng(11);
    const char alphabet[] = "ab /\"`$\\%u.-";
    for (int i = 0; i < 5000; i++) {
        std::string exe;
        for (size_t n = rng() % 20; n > 0; n--)
            exe.push_back(alphabet[rng() % (sizeof(alphabet) - 1)]);
        EXPECT_EQ(perlin::platform::BuildDesktopEntry(exe, "Game;", "x-scheme-handler/perlin"),
                  ReferenceEntry(exe, "Game;", "x-scheme-handler/perlin"));
    }
    EXPECT_EQ(perlin::platform::QuoteDesktopExec("/a b/$x\"y"), "\"/a b/\\$x\\\"y\"");
}

TEST(UrlHandler, OpensModFilesOnly) {
    using perlin::platform::OpenedFile;
    EXPECT_EQ(OpenedFile("/home/a b/Zoom.perlinmod"), "/home/a b/Zoom.perlinmod");
    EXPECT_EQ(OpenedFile("C:\\Mods\\Zoom.PerlinMod"), "C:\\Mods\\Zoom.PerlinMod");
    EXPECT_EQ(OpenedFile("file:///home/a%20b/Zoom.perlinmod"), "/home/a b/Zoom.perlinmod");
    EXPECT_EQ(OpenedFile("file:///100%/Zoom.perlinmod"), "/100%/Zoom.perlinmod");
    for (const char* other : {"", ".perlinmod", "--world", "-x.perlinmod", "perlin://join/a", "/a/b.zip"})
        EXPECT_EQ(OpenedFile(other), "") << other;
}

#ifdef PERLIN_HAS_XDG_URL_HANDLER
TEST(UrlHandler, DescribesModFiles) {
    namespace fs = std::filesystem;
    const perlin::test::SavedEnvironment environment{"PATH", "APPIMAGE", "XDG_DATA_HOME", "HOME"};
    const perlin::test::TempDirectory temporary;
    const auto& root = temporary.Path();
    perlin::env::Set("PATH", root.c_str());
    perlin::env::Unset("APPIMAGE");
    perlin::env::Set("XDG_DATA_HOME", root.c_str());
    EXPECT_TRUE(perlin::platform::RegisterModFiles("/opt/perlin"));
    EXPECT_TRUE(Slurp(root / "mime/packages/io.perlin.client.xml").contains("glob pattern=\"*.perlinmod\""));
    EXPECT_EQ(Slurp(root / "applications/perlin-mod.desktop"),
              ReferenceEntry("/opt/perlin", "Game;", "application/x-perlinmod"));
}

TEST(UrlHandler, RegistersOnce) {
    namespace fs = std::filesystem;
    const perlin::test::SavedEnvironment environment{"PATH", "APPIMAGE", "XDG_DATA_HOME", "HOME"};
    const perlin::test::TempDirectory temporary;
    const auto& root = temporary.Path();
    fs::create_directories(root / "bin");
    const fs::path log = root / "xdg-mime.log";
    {
        std::ofstream script(root / "bin" / "xdg-mime");
        script << "#!/bin/sh\necho \"$@\" >> '" << log.string() << "'\n";
    }
    fs::permissions(root / "bin" / "xdg-mime", fs::perms::owner_all);
    perlin::env::Set("PATH", (root / "bin").c_str());
    perlin::env::Unset("APPIMAGE");
    perlin::env::Set("XDG_DATA_HOME", (root / "data").c_str());

    EXPECT_TRUE(perlin::platform::RegisterXdgHandler("perlin-url-perlin.desktop", "Game;",
                                                     "x-scheme-handler/perlin", "/opt/Perlin App/perlin"));
    const fs::path desktop = root / "data" / "applications" / "perlin-url-perlin.desktop";
    EXPECT_EQ(Slurp(desktop), ReferenceEntry("/opt/Perlin App/perlin", "Game;", "x-scheme-handler/perlin"));
    EXPECT_EQ(Slurp(log), "default perlin-url-perlin.desktop x-scheme-handler/perlin\n");

    EXPECT_TRUE(perlin::platform::RegisterXdgHandler("perlin-url-perlin.desktop", "Game;",
                                                     "x-scheme-handler/perlin", "/opt/Perlin App/perlin"));
    EXPECT_EQ(Slurp(log), "default perlin-url-perlin.desktop x-scheme-handler/perlin\n");

    EXPECT_TRUE(perlin::platform::RegisterXdgHandler("perlin-url-perlin.desktop", "Game;",
                                                     "x-scheme-handler/perlin", "/elsewhere/perlin"));
    EXPECT_EQ(Slurp(desktop), ReferenceEntry("/elsewhere/perlin", "Game;", "x-scheme-handler/perlin"));
    EXPECT_EQ(Slurp(log).size(),
              2 * std::string("default perlin-url-perlin.desktop x-scheme-handler/perlin\n").size());

    perlin::env::Set("APPIMAGE", "/tmp/Perlin.AppImage");
    EXPECT_TRUE(perlin::platform::RegisterXdgHandler("discord-1.desktop", "Discord;Games;",
                                                     "x-scheme-handler/discord-1", "/ignored"));
    EXPECT_EQ(Slurp(root / "data" / "applications" / "discord-1.desktop"),
              ReferenceEntry("/tmp/Perlin.AppImage", "Discord;Games;", "x-scheme-handler/discord-1"));
    perlin::env::Unset("APPIMAGE");

    perlin::env::Unset("XDG_DATA_HOME");
    perlin::env::Set("HOME", (root / "home").c_str());
    EXPECT_TRUE(perlin::platform::RegisterXdgHandler("a.desktop", "Game;", "x-scheme-handler/a", "/x"));
    EXPECT_TRUE(fs::exists(root / "home" / ".local/share/applications" / "a.desktop"));

    perlin::env::Unset("HOME");
    EXPECT_FALSE(perlin::platform::RegisterXdgHandler("b.desktop", "Game;", "x-scheme-handler/b", "/x"));
}
#endif
