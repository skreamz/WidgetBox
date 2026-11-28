#include <algorithm>
#include <cmath>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <regex>
#include <set>
#include <vector>
#include <string>

#include <doctest/doctest.h>

#include "core/game_ui.hpp"
#include "core/screens/main_menu.hpp"
#include "core/textures.hpp"
#include "core/world.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/theme_file.hpp"

using namespace game;

namespace {

const std::string kThemePath = WB_EXAMPLES_DIR "/game_ui/assets/game_ui.wbtheme";

struct Fixture {
    wb::Context ctx;
    GameWorld world;
    GameTextures tex = GameTextures::create(ctx, world);
    Fixture() { ctx.setTextureResolver(tex.resolver()); }
};

}  // namespace

TEST_CASE("the game theme parses with no warnings") {
    Fixture f;
    wb::ThemeFile file(f.ctx, kThemePath, {.watch = false});
    for (const wb::ThemeDiagnostic& d : file.diagnostics()) MESSAGE(d.format());
    CHECK(file.ok());
    CHECK(file.diagnostics().empty());
}

TEST_CASE("every texture the theme names resolves") {
    Fixture f;
    const auto text = wb::readFileBytes(kThemePath);
    REQUIRE(text);
    const std::regex re(R"(texture\("([^"]+)\")");
    std::set<std::string> names;
    for (std::sregex_iterator it(text->begin(), text->end(), re), end; it != end; ++it) names.insert((*it)[1]);
    CHECK(names.size() >= 4);
    const wb::TextureResolver resolve = f.tex.resolver();
    for (const std::string& n : names) {
        INFO(n);
        const auto ref = resolve(n);
        REQUIRE(ref);
        CHECK(ref->texture != wb::TextureId::Invalid);
        CHECK(ref->textureSize.w > 0);
    }
    // The ones code uses directly resolve too.
    for (const char* n : {"game/items", "game/coin", "game/map", "game/slot"}) CHECK(resolve(n));
    CHECK_FALSE(resolve("game/nothing"));
}

TEST_CASE("the item atlas uvs tile the atlas") {
    Fixture f;
    float area = 0;
    for (int i = 0; i < 8; ++i) {
        const wb::Rect a = f.tex.itemUv(i);
        CHECK(a.x >= 0);
        CHECK(a.y >= 0);
        CHECK(a.x + a.w <= doctest::Approx(1.f));
        CHECK(a.y + a.h <= doctest::Approx(1.f));
        area += a.w * a.h;
        for (int j = i + 1; j < 8; ++j) {
            const wb::Rect b = f.tex.itemUv(j);
            const bool apart = a.x + a.w <= b.x + 1e-6f || b.x + b.w <= a.x + 1e-6f ||
                               a.y + a.h <= b.y + 1e-6f || b.y + b.h <= a.y + 1e-6f;
            CHECK(apart);
        }
    }
    CHECK(area == doctest::Approx(1.f));
    CHECK(f.tex.items() != wb::TextureId::Invalid);
}

TEST_CASE("the item icons are distinct") {
    const std::vector<std::uint8_t> atlas = itemAtlasPixels();
    REQUIRE(atlas.size() == 256u * 32 * 4);
    for (int i = 0; i < 8; ++i) {
        int opaque = 0;
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 32; ++x) opaque += atlas[(static_cast<std::size_t>(y) * 256 + i * 32 + x) * 4 + 3] > 128;
        CHECK(opaque > 60);
        for (int j = i + 1; j < 8; ++j) {
            int differing = 0;
            for (int y = 0; y < 32; ++y)
                for (int x = 0; x < 32; ++x)
                    for (int c = 0; c < 4; ++c)
                        differing += atlas[(static_cast<std::size_t>(y) * 256 + i * 32 + x) * 4 + c] !=
                                     atlas[(static_cast<std::size_t>(y) * 256 + j * 32 + x) * 4 + c];
            CHECK(differing > 100);
        }
    }
}

TEST_CASE("the map texture marks crates") {
    GameWorld world;
    const std::vector<std::uint8_t> map = mapPixels(world);
    REQUIRE(map.size() == 256u * 256 * 4);
    const wb::Rect r = GameTextures::kMapWorldRect;
    CHECK(r == wb::Rect{-20, -20, 40, 40});
    auto pixel = [&](float x, float z) {
        const int px = static_cast<int>((x - r.x) / r.w * 256), py = static_cast<int>((z - r.y) / r.h * 256);
        const std::size_t o = (static_cast<std::size_t>(py) * 256 + static_cast<std::size_t>(px)) * 4;
        return std::array<std::uint8_t, 4>{map[o], map[o + 1], map[o + 2], map[o + 3]};
    };
    // A point on no obstacle is the ground.
    const auto ground = pixel(-19.5f, 19.5f);
    CHECK(ground[3] == 255);
    int marked = 0;
    for (const Obstacle& o : world.obstacles()) {
        const auto p = pixel(o.centre.x, o.centre.z);
        CHECK(p != ground);
        marked += p != ground;
    }
    CHECK(marked == 14);
}

TEST_CASE("the coin and panel images have the sizes the theme expects") {
    Fixture f;
    const auto resolve = f.tex.resolver();
    CHECK(resolve("game/panel")->textureSize == wb::Size{48, 48});
    CHECK(resolve("game/button")->textureSize == wb::Size{48, 48});
    CHECK(resolve("game/button-focus")->textureSize == wb::Size{48, 48});
    CHECK(resolve("game/slot")->textureSize == wb::Size{64, 64});
    CHECK(resolve("game/items")->textureSize == wb::Size{256, 32});
    CHECK(resolve("game/coin")->textureSize == wb::Size{256, 32});
    CHECK(resolve("game/map")->textureSize == wb::Size{256, 256});
    CHECK(f.tex.mapWorldRect() == wb::Rect{-20, -20, 40, 40});
}

TEST_CASE("a GameUi given a watched theme path reloads the theme when the file changes") {
    // The desktop hosts' setup (host/main.cpp setTheme): a path and watch on. The file is served
    // from memory here, so the test can edit it.
    const auto text = wb::readFileBytes(kThemePath);
    REQUIRE(text);
    auto files = std::make_shared<std::map<std::string, std::string>>();
    (*files)["game_ui.wbtheme"] = *text;
    GameUiOptions opts;
    opts.themePath = "game_ui.wbtheme";
    opts.themeFile.watch = true;
    opts.themeFile.read = [files](const std::string& path) -> std::optional<std::string> {
        if (auto it = files->find(path); it != files->end()) return it->second;
        return std::nullopt;
    };
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{960, 600}});
    GameWorld world;
    GameUi ui(ctx, win, world, opts);
    CHECK(ui.themeDiagnostics().empty());
    ctx.update(0);
    REQUIRE(ui.mainMenu());
    wb::Button& play = ui.mainMenu()->play();
    CHECK(play.style().radius != 13);

    (*files)["game_ui.wbtheme"] = *text + "\nButton.menu-button { radius: 13; }\n";
    ctx.update(0.25);  // the change is seen once
    CHECK(play.style().radius != 13);
    ctx.update(0.25);  // and applied once it is stable
    CHECK(play.style().radius == 13);
}
