#include <fstream>
#include <iterator>
#include <string>

#include <doctest/doctest.h>

#include "core/scene.hpp"
#include "core/skin_art.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/theme_file.hpp"
#include "widgetbox/widget.hpp"

using namespace scene_editor;

namespace {

// A headless Context with the skin art, and the skin theme parsed against it.
struct Skin {
    wb::Context ctx;
    SkinArt art{ctx};
    wb::ThemeParseResult parsed;

    Skin() {
        ctx.setTextureResolver(art.resolver());
        std::ifstream in(skinThemePath(), std::ios::binary);
        const std::string source{std::istreambuf_iterator<char>(in), {}};
        wb::ThemeParseOptions opts;
        opts.path = skinThemePath();
        opts.resolveTextureName = [this](std::string_view n) { return ctx.resolveTextureName(n); };
        parsed = wb::parseTheme(source, opts);
    }
    ~Skin() { ctx.setTextureResolver({}); }
};

}  // namespace

TEST_CASE("the art answers the names the skin and the scene use") {
    wb::Context ctx;
    SkinArt art(ctx);
    const auto resolve = art.resolver();
    CHECK(resolve("icon/star"));
    CHECK(resolve("skin/buttons"));
    CHECK_FALSE(resolve("skin/nope"));
    CHECK_FALSE(resolve("ui/buttons"));
}

TEST_CASE("the skin file parses without a diagnostic") {
    Skin s;
    for (const auto& d : s.parsed.diagnostics) MESSAGE(d.format());
    CHECK(s.parsed.diagnostics.empty());
    REQUIRE(s.parsed.theme);
}

TEST_CASE("every node type's widget is styled differently from the dark theme") {
    Skin s;
    REQUIRE(s.parsed.theme);
    const auto dark = wb::themes::dark();
    for (const char* type : {"Panel", "Label", "Button", "Checkbox", "Slider", "ProgressBar", "TextField"}) {
        CAPTURE(std::string(type));
        CHECK(s.parsed.theme->resolve(type, "", 0) != dark->resolve(type, "", 0));
    }
    // Parts carry the skin for the widgets that draw their look from parts.
    CHECK(s.parsed.theme->resolve("Checkbox", "", 0, "indicator").skin);
    CHECK(s.parsed.theme->resolve("Slider", "", 0, "track").skin);
    CHECK(s.parsed.theme->resolve("Slider", "", 0, "fill").skin);
    CHECK(s.parsed.theme->resolve("Slider", "", 0, "thumb").skin);
    CHECK(s.parsed.theme->resolve("ProgressBar", "", 0, "fill").skin);
}

TEST_CASE("buttons have states, a hover effect and two tagged looks") {
    Skin s;
    REQUIRE(s.parsed.theme);
    const auto& t = *s.parsed.theme;
    const auto normal = t.resolve("Button", "", 0);
    const auto hover = t.resolve("Button", "", static_cast<std::uint8_t>(wb::Hovered));
    CHECK(hover != normal);
    CHECK(hover.effects != normal.effects);
    CHECK(t.resolve("Button", "", static_cast<std::uint8_t>(wb::Pressed)) != hover);
    CHECK(t.resolve("Button", "", static_cast<std::uint8_t>(wb::Disabled)) != normal);
    CHECK(normal.transitionSeconds > 0);
    const auto primary = t.resolve("Button", "primary", 0);
    const auto danger = t.resolve("Button", "danger", 0);
    CHECK(primary != normal);
    CHECK(danger != normal);
    CHECK(primary != danger);
}
