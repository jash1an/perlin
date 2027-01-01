#include "client/systems/actor/EntityTracker.hpp"
#include "client/systems/multiplayer/session/Views.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/ui/HudData.hpp"
#include "client/ui/HudFeed.hpp"
#include "client/ui/ProfileImages.hpp"
#include "client/ui/SceneEmit.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>

using namespace perlin;
using namespace perlin::ui;

namespace {
    using Color = std::array<uint8_t, 4>;
    constexpr Color kRed{200, 10, 20, 255}, kGreen{20, 180, 30, 255}, kBlue{10, 40, 220, 255},
        kYellow{220, 210, 30, 255};

    void Fill(std::vector<uint8_t>& rgba, int width, int x, int y, int w, int h, const Color& color) {
        for (int row = y; row < y + h; row++)
            for (int column = x; column < x + w; column++)
                std::ranges::copy(color, rgba.begin() + (row * width + column) * 4);
    }

    // The left half of the face is red and the right half green.
    std::shared_ptr<entity::SkinData> Skin(int width = 64) {
        const int unit = width / 64;
        auto skin = std::make_shared<entity::SkinData>();
        skin->skinWidth = skin->skinHeight = width;
        skin->skinRgba.assign(static_cast<size_t>(width) * width * 4, 0);
        Fill(skin->skinRgba, width, 8 * unit, 8 * unit, 4 * unit, 8 * unit, kRed);
        Fill(skin->skinRgba, width, 12 * unit, 8 * unit, 4 * unit, 8 * unit, kGreen);
        return skin;
    }

    Color At(const Texture& picture, int x, int y) {
        Color out{};
        std::copy_n(&picture.pixels[static_cast<size_t>(y * picture.width + x) * 4], 4, out.begin());
        return out;
    }

    // Seen at the middle of each quarter of the picture.
    std::array<Color, 4> Quarters(const Texture& picture) {
        const int low = picture.width / 4, high = picture.width * 3 / 4;
        return {At(picture, low, low), At(picture, high, low), At(picture, low, high),
                At(picture, high, high)};
    }

    session::TabPlayer Listed(std::string xuid, std::shared_ptr<const entity::SkinData> skin) {
        session::TabPlayer player{"uuid-" + xuid, "Player " + xuid, std::move(skin)};
        player.xuid = std::move(xuid);
        return player;
    }

    json::Value Parse(const std::string& text) {
        json::Value value;
        std::string error;
        EXPECT_TRUE(json::Value::Parse(text, value, error)) << error;
        return value;
    }

    const SceneNode* FindFace(const std::vector<SceneNode>& nodes) {
        for (const SceneNode& node : nodes) {
            if (node.src.starts_with("mchead:profile:"))
                return &node;
            if (const auto* found = FindFace(node.children))
                return found;
        }
        return nullptr;
    }

    struct ProfileImagesTest : testing::Test {
        UiAssets assets;
        ProfileImages images{assets};
        std::vector<session::TabPlayer> players;

        void Update() {
            images.Update(players, {}, nullptr);
        }
        Texture Picture(const std::string& xuid) {
            const std::string source = images.Source(xuid);
            Texture out;
            EXPECT_TRUE(source.starts_with("mchead:"));
            if (!source.empty())
                EXPECT_TRUE(assets.Head(source.substr(7), out));
            return out;
        }
        std::vector<std::string> Unused() {
            std::vector<std::string> out;
            images.Release([&](const std::string& source) {
                out.push_back(source);
                return true;
            });
            return out;
        }
    };
}

TEST(ProfileImageOptions, NameAPlayerByXboxId) {
    EXPECT_EQ(ProfileImageXuid(R"({"type":1,"userId":"2535400000000001"})"), "2535400000000001");
    EXPECT_EQ(ProfileImageXuid(R"({"userId":"2535400000000001","type":5,"profileHash":"","url":""})"),
              "2535400000000001");
}

TEST(ProfileImageOptions, AskForNothingWithoutAnXboxId) {
    for (const char* options :
         {"", "2535400000000001", R"({"type":1,"userId":""})", R"({"type":1,"userId":"0"})",
          R"({"type":1,"userId":2535400000000001})", R"({"userId":"2535400000000001"})",
          R"({"type":"1","userId":"2535400000000001"})", R"({"type":0,"userId":"2535400000000001"})",
          R"({"type":-1,"userId":"2535400000000001"})", R"({"type":10,"userId":"2535400000000001"})",
          R"({"type":1,"userId":"Steve"})", R"({"type":1,"userId":"253540000000000)", "[]", "null"})
        EXPECT_EQ(ProfileImageXuid(options), "") << options;
    // Pictures behind an address, whole bodies, skins and PlayFab accounts are other kinds.
    for (const int type : {2, 3, 4, 6, 7, 8, 9})
        EXPECT_EQ(ProfileImageXuid(R"({"userId":"2535400000000001","type":)" + std::to_string(type) + "}"),
                  "");
}

TEST_F(ProfileImagesTest, ShowTheFaceOfTheListedPlayer) {
    auto other = Skin();
    Fill(other->skinRgba, 64, 8, 8, 8, 8, kBlue);
    players = {Listed("", Skin()), Listed("11", other), Listed("22", Skin())};
    EXPECT_EQ(images.Source("22"), "");
    EXPECT_EQ(images.Source("11"), "");
    const auto before = images.Revision();
    Update();
    EXPECT_NE(images.Revision(), before);
    EXPECT_EQ(Quarters(Picture("22")), (std::array{kRed, kGreen, kRed, kGreen}));
    EXPECT_EQ(Quarters(Picture("11")), (std::array{kBlue, kBlue, kBlue, kBlue}));

    const auto settled = images.Revision();
    const auto source = images.Source("22");
    Update();
    EXPECT_EQ(images.Revision(), settled);
    EXPECT_EQ(images.Source("22"), source);
    EXPECT_TRUE(Unused().empty());
}

TEST_F(ProfileImagesTest, OwnSkinGoesBeforeTheListedOne) {
    players = {Listed("11", Skin())};
    auto worn = Skin();
    Fill(worn->skinRgba, 64, 8, 8, 8, 8, kBlue);
    images.Source("11");
    images.Source("22");
    images.Update(players, "11", worn);
    EXPECT_EQ(Quarters(Picture("11"))[0], kBlue);
    // Without a list, as on a server that never sends one.
    images.Update({}, "11", worn);
    EXPECT_EQ(Quarters(Picture("11"))[0], kBlue);
    EXPECT_EQ(images.Source("22"), "");
    images.Update(players, "11", nullptr);
    EXPECT_EQ(Quarters(Picture("11"))[0], kRed);
}

TEST_F(ProfileImagesTest, FollowTheSkinAndTheListOfPlayers) {
    images.Source("11");
    Update();
    EXPECT_EQ(images.Source("11"), "");
    EXPECT_EQ(images.Revision(), 0u);

    players = {Listed("11", nullptr)};
    Update();
    EXPECT_EQ(images.Source("11"), "");

    players[0].skin = Skin();
    Update();
    const auto first = images.Source("11");
    EXPECT_NE(first, "");

    auto changed = Skin();
    Fill(changed->skinRgba, 64, 8, 8, 8, 8, kBlue);
    players[0].skin = changed;
    Update();
    const auto second = images.Source("11");
    EXPECT_NE(second, first);
    EXPECT_EQ(Quarters(Picture("11"))[0], kBlue);
    EXPECT_EQ(Unused(), std::vector{first});

    players.clear();
    const auto before = images.Revision();
    Update();
    EXPECT_EQ(images.Source("11"), "");
    EXPECT_NE(images.Revision(), before);
    EXPECT_EQ(Unused(), std::vector{second});
    EXPECT_TRUE(Unused().empty());
}

TEST_F(ProfileImagesTest, SkinsWithoutAHeadShowNothing) {
    auto empty = std::make_shared<entity::SkinData>();
    players = {Listed("11", empty)};
    images.Source("11");
    Update();
    EXPECT_EQ(images.Source("11"), "");
    EXPECT_EQ(images.Revision(), 0u);
}

TEST_F(ProfileImagesTest, FacesComeBackAfterTheTexturesOfTheLevelAreDropped) {
    players = {Listed("11", Skin())};
    images.Source("11");
    Update();
    assets.ClearLevelCache();
    Update();
    EXPECT_EQ(Quarters(Picture("11"))[1], kGreen);
    EXPECT_TRUE(Unused().empty());
}

TEST_F(ProfileImagesTest, UnknownPlayersDoNotPileUp) {
    players = {Listed("11", Skin())};
    images.Source("11");
    Update();
    for (int i = 0; i < 5000; i++)
        images.Source(std::to_string(1000 + i));
    EXPECT_NE(images.Source("11"), "");
    players.push_back(Listed("22", Skin()));
    images.Source("22");
    Update();
    EXPECT_NE(images.Source("22"), "");
}

TEST(SkinFace, HatCoversTheFace) {
    auto skin = Skin();
    Fill(skin->skinRgba, 64, 40, 8, 8, 4, kBlue);
    EXPECT_EQ(Quarters(SkinFace(*skin)), (std::array{kBlue, kBlue, kRed, kGreen}));
    skin->slim = true;
    skin->geometryName = "geometry.humanoid.customSlim";
    EXPECT_EQ(Quarters(SkinFace(*skin)), (std::array{kBlue, kBlue, kRed, kGreen}));
}

TEST(SkinFace, LargeSkinsKeepTheirDetail) {
    auto skin = Skin(128);
    Fill(skin->skinRgba, 128, 17, 16, 1, 1, kBlue);
    const auto face = SkinFace(*skin);
    EXPECT_EQ(face.width, 16);
    EXPECT_EQ(At(face, 0, 0), kRed);
    EXPECT_EQ(At(face, 1, 0), kBlue);
    EXPECT_EQ(At(face, 8, 0), kGreen);
    EXPECT_EQ(SkinFace(*Skin(2048)).width, 64);
}

TEST(SkinFace, ModelsShowTheirHeadFromTheFront) {
    // The head of the model has its face elsewhere on the texture than a usual skin, and hair in front.
    auto skin = std::make_shared<entity::SkinData>();
    skin->persona = true;
    skin->skinWidth = skin->skinHeight = 128;
    skin->skinRgba.assign(128 * 128 * 4, 255);
    skin->geometryName = "geometry.persona_test";
    skin->geometryJson = R"json({"format_version":"1.12.0","minecraft:geometry":[
        {"description":{"identifier":"geometry.persona_test","texture_width":128,"texture_height":128},"bones":[
            {"name":"root","pivot":[0,0,0]},
            {"name":"body","parent":"root","pivot":[0,24,0],
             "cubes":[{"origin":[-20,0,-20],"size":[40,40,2],"uv":[0,64]}]},
            {"name":"head","parent":"body","pivot":[0,24,0],"cubes":[{"origin":[-4,24,-4],"size":[8,8,8],"uv":[32,0]}]},
            {"name":"hair","parent":"head","pivot":[0,24,0],"cubes":[{"origin":[-4,28,-5],"size":[4,4,1],"uv":[80,0]}]}]},
        {"description":{"identifier":"geometry.face_test","texture_width":32,"texture_height":64},"bones":[
            {"name":"head","pivot":[0,24,0],"cubes":[{"origin":[0,24,-4.5],"size":[4,4,0],"uv":[4,8]}]}]}]})json";
    Fill(skin->skinRgba, 128, 40, 8, 4, 8, kRed);
    Fill(skin->skinRgba, 128, 44, 8, 4, 8, kGreen);
    Fill(skin->skinRgba, 128, 81, 1, 4, 4, kBlue);
    auto eyes = std::make_shared<entity::PersonaFace>();
    eyes->geometry = "geometry.face_test";
    eyes->width = 32;
    eyes->height = 64;
    eyes->frames = 2;
    eyes->rgba.assign(32 * 64 * 4, 0);
    Fill(eyes->rgba, 32, 4, 8, 4, 4, kYellow);
    skin->face = eyes;

    // The right side of the player is on the left of the picture. The board in front of the body is no part
    // of the head.
    EXPECT_EQ(Quarters(SkinFace(*skin)), (std::array{kBlue, kGreen, kRed, kYellow}));
    skin->face.reset();
    EXPECT_EQ(Quarters(SkinFace(*skin)), (std::array{kBlue, kGreen, kRed, kGreen}));
}

TEST(SkinFace, ModelsWithoutAHeadUseTheTexture) {
    auto skin = Skin();
    skin->persona = true;
    skin->geometryName = "geometry.persona_test";
    skin->geometryJson = "{}";
    EXPECT_EQ(Quarters(SkinFace(*skin)), (std::array{kRed, kGreen, kRed, kGreen}));
}

TEST(SkinFace, UsualModelsAreDrawnLikeTheTexture) {
    auto skin = Skin();
    skin->geometryName = "geometry.server_test";
    skin->geometryJson = R"json({"format_version":"1.12.0","minecraft:geometry":[
        {"description":{"identifier":"geometry.server_test","texture_width":64,"texture_height":64},"bones":[
            {"name":"head","pivot":[0,24,0],"cubes":[{"origin":[-4,24,-4],"size":[8,8,8],"uv":[0,0]}]}]}]})json";
    for (int i = 0; i < 8; i++)
        Fill(skin->skinRgba, 64, 8 + i, 8 + i, 1, 1, kBlue);
    const auto flat = SkinHeadTexture(skin->skinRgba, 64), drawn = SkinFace(*skin);
    ASSERT_EQ(drawn.width, 32);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++)
            EXPECT_EQ(At(drawn, x * 4 + 1, y * 4 + 1), At(flat, x, y)) << x << ' ' << y;
}

// Servers cut the ID of a player out of a text that they show nowhere.
TEST(ProfileImageRenderer, DrawsThePlayerThatThePackNames) {
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
        "namespace":"test",
        "screen":{"type":"panel","size":[100,80],"clips_children":true,"controls":[
            {"face":{"type":"custom","renderer":"profile_image_renderer","size":[13,13],"layer":27,"alpha":0.5,
                "anchor_from":"top_left","anchor_to":"top_left","offset":[2,5],"bindings":[
                {"binding_name":"#hud_title_text_string","binding_name_override":"#title","binding_type":"global"},
                {"binding_type":"view","source_property_name":"('_' + #title)","target_property_name":"#text"},
                {"binding_type":"view","source_property_name":"((('%.25s' * #text) - ('%.6s' * #text)) - '~')",
                 "target_property_name":"#user"},
                {"binding_type":"view","source_property_name":"((('{\"type\":1,\"userId\":\"' + #user) + '\"}') - 'x')",
                 "target_property_name":"#profile_image_options"}]}}
        ]}})json"));
    BuildReport report;
    const auto tree = BuildTree(*library, "test.screen", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    HudState state;
    state.title = "head:x2535400000000001~~~rest";
    HudData data(state);
    UiServices services;
    SceneEmitter emitter;
    RegisterPlayerPreviews(emitter);
    const auto draw = [&](EmitLayout layout) {
        return emitter.Emit(*EvaluateTree(*tree, data, services, 100, 80), 100, 80, layout);
    };
    auto& images = ProfileImages::Instance();
    EXPECT_FALSE(FindFace(draw(EmitLayout::Hud).scene.nodes));
    const std::vector players{Listed("2535400000000001", Skin())};
    images.Update(players, {}, nullptr);
    for (const auto layout : {EmitLayout::Hud, EmitLayout::Screen, EmitLayout::Chest}) {
        const auto doc = draw(layout);
        const auto* face = FindFace(doc.scene.nodes);
        ASSERT_TRUE(face);
        EXPECT_EQ(face->src, images.Source("2535400000000001"));
        EXPECT_EQ(face->w, 13);
        EXPECT_EQ(face->h, 13);
        EXPECT_EQ(face->x, 2);
        EXPECT_EQ(face->y, 5);
        EXPECT_EQ(face->z, "27");
        EXPECT_EQ(face->alpha, "0.5");
    }
    images.Update({}, {}, nullptr);
    EXPECT_FALSE(FindFace(draw(EmitLayout::Hud).scene.nodes));
    EXPECT_TRUE(emitter.UnknownRenderers().empty());
}

namespace {
    // A head of blocks with a white texture, where the cube that is asked for shows the face.
    std::shared_ptr<entity::SkinData> ModelSkin(const std::string& cubes) {
        auto skin = Skin();
        skin->geometryName = "geometry.server_test";
        skin->geometryJson = R"json({"format_version":"1.12.0","minecraft:geometry":[
            {"description":{"identifier":"geometry.server_test","texture_width":64,"texture_height":64},"bones":[
                {"name":"head","pivot":[0,24,0],"cubes":[)json" +
                             cubes + "]}]}]}";
        return skin;
    }
}

TEST(SkinFace, HeadsOfOtherSizesFillThePicture) {
    const std::array face{kRed, kGreen, kRed, kGreen};
    // The face of the small head uses its front, which is 4 pixels wide.
    auto little = ModelSkin(R"({"origin":[-2,20,-2],"size":[4,4,4],"uv":[6,4]})");
    EXPECT_EQ(Quarters(SkinFace(*little)), face);
    // Wings on the head do not make the face tiny.
    auto wings = ModelSkin(
        R"({"origin":[-4,24,-4],"size":[8,8,8],"uv":[0,0]},{"origin":[-30,24,6],"size":[60,20,0],"uv":[0,32]})");
    EXPECT_EQ(Quarters(SkinFace(*wings)), face);
    // Ears belong to the head: the face moves down.
    auto ears = ModelSkin(
        R"({"origin":[-4,24,-4],"size":[8,8,8],"uv":[0,0]},{"origin":[-4,32,0],"size":[8,8,0],"uv":[32,32]})");
    const auto picture = SkinFace(*ears);
    EXPECT_EQ(At(picture, 12, 24), kRed);
    EXPECT_EQ(At(picture, 20, 24), kGreen);
    EXPECT_EQ(At(picture, 12, 8)[3], 0);
    EXPECT_EQ(At(picture, 2, 24)[3], 0);
}

TEST(PlayerHead, OneModelIsReadInAFrame) {
    UiAssets assets;
    const auto usual = Skin();
    const auto first = ModelSkin(R"({"origin":[-4,24,-4],"size":[8,8,8],"uv":[0,0]})");
    const auto second = ModelSkin(R"({"origin":[-2,20,-2],"size":[4,4,4],"uv":[6,4]})");
    bool drawn = false;
    EXPECT_NE(KeepHead(assets, "a", usual.get(), &drawn), "default");
    EXPECT_FALSE(drawn);
    const auto key = KeepHead(assets, "b", first.get(), &drawn);
    EXPECT_NE(key, "default");
    EXPECT_EQ(KeepHead(assets, "c", second.get(), &drawn), "default");
    EXPECT_EQ(KeepHead(assets, "b", first.get(), &drawn), key);
    drawn = false;
    const auto other = KeepHead(assets, "c", second.get(), &drawn);
    Texture picture;
    ASSERT_TRUE(assets.Head(other, picture));
    EXPECT_EQ(Quarters(picture), (std::array{kRed, kGreen, kRed, kGreen}));
    EXPECT_EQ(KeepHead(assets, "d", nullptr), "default");
}
