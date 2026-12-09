#include <algorithm>
#include <cmath>
#include <cstdint>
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
    const auto hover = t.resolve("Button", "", static_cast<std::uint8_t>(wb::WidgetState::Hovered));
    CHECK(hover != normal);
    CHECK(hover.effects != normal.effects);
    CHECK(t.resolve("Button", "", static_cast<std::uint8_t>(wb::WidgetState::Pressed)) != hover);
    CHECK(t.resolve("Button", "", static_cast<std::uint8_t>(wb::WidgetState::Disabled)) != normal);
    CHECK(normal.transitionSeconds > 0);
    const auto primary = t.resolve("Button", "primary", 0);
    const auto danger = t.resolve("Button", "danger", 0);
    CHECK(primary != normal);
    CHECK(danger != normal);
    CHECK(primary != danger);
}

namespace {

double channel(double c) {
    c /= 255;
    return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}
double luminance(double r, double g, double b) { return 0.2126 * channel(r) + 0.7152 * channel(g) + 0.0722 * channel(b); }
double contrast(double a, double b) { return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05); }

}  // namespace

TEST_CASE("button text reads on every face, under the hover shine") {
    Skin s;
    REQUIRE(s.parsed.theme);
    const char* tags[] = {"", "primary", "danger"};
    const std::uint8_t states[] = {0, static_cast<std::uint8_t>(wb::WidgetState::Hovered), static_cast<std::uint8_t>(wb::WidgetState::Pressed)};
    for (int tag = 0; tag < 3; ++tag)
        for (int st = 0; st < 3; ++st) {
            const wb::Style style = s.parsed.theme->resolve("Button", tags[tag], states[st]);
            const wb::Color face = buttonFaceTone(tag, st);
            const double fg = luminance(style.foreground.r, style.foreground.g, style.foreground.b);
            // The shine adds white at its alpha to the face, so test the brightest blend.
            double alpha = 0;
            if (const auto& c = style.effects.color; c) alpha = c->color.a / 255.0;
            const double add = 255 * alpha;
            const double r = std::min(255.0, face.r + add), g = std::min(255.0, face.g + add),
                         b = std::min(255.0, face.b + add);
            CAPTURE(tag);
            CAPTURE(st);
            CHECK(contrast(fg, luminance(face.r, face.g, face.b)) >= 4.5);
            CHECK(contrast(fg, luminance(r, g, b)) >= 4.5);
        }
}
