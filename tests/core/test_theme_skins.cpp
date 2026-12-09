// Layer 3d: skins in theme files (theme_parse.cpp): the skin, mark and focus-ring-skin images,
// nine-slices, image-set, frames, densities and texture names, the skin style properties and the
// skin keyframes.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/theme_file.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using Severity = wb::ThemeDiagnostic::Severity;

constexpr wb::Color kWhite{255, 255, 255, 255};
constexpr wb::Color kRed{255, 0, 0, 255};
constexpr wb::Color kGreen{0, 255, 0, 255};
constexpr wb::Color kBlue{0, 0, 255, 255};

wb::TextureId tex(std::uint32_t id) { return static_cast<wb::TextureId>(id); }
wb::TextureName name(std::uint32_t id) { return static_cast<wb::TextureName>(id); }

// Images by path: "<n>.png" is texture n, 64 x 64 (s.png is 256 x 256). Records every path asked.
struct Images {
    std::vector<std::string> asked;
    wb::ImageResolver resolver() {
        return [this](const std::string& path) -> std::optional<wb::ResolvedImage> {
            asked.push_back(path);
            if (path == "s.png") return wb::ResolvedImage{tex(50), {256, 256}};
            if (path == "missing.png") return std::nullopt;
            const auto n = static_cast<std::uint32_t>(std::stoul(path));
            return wb::ResolvedImage{tex(n), {64.f * static_cast<float>(n), 64.f * static_cast<float>(n)}};
        };
    }
};

wb::ThemeParseResult parse(std::string_view src, const wb::ThemeParseOptions& opts) {
    auto r = wb::parseTheme(src, opts);
    for (const auto& d : r.diagnostics) MESSAGE(d.format());
    return r;
}

wb::ThemeParseResult parseOk(std::string_view src, const wb::ThemeParseOptions& opts) {
    auto r = parse(src, opts);
    REQUIRE(r.ok());
    REQUIRE(r.theme);
    return r;
}

bool hasDiagnostic(const wb::ThemeParseResult& r, Severity sev, std::string_view message) {
    for (const auto& d : r.diagnostics)
        if (d.severity == sev && d.message == message) return true;
    return false;
}

wb::Style button(const wb::ThemeParseResult& r, wb::WidgetStates states = {}, std::string_view tag = {}) {
    return r.theme->resolve("Button", tag, states);
}

}  // namespace

TEST_CASE("every skin property parses into its field") {
    Images images;
    const wb::ThemeParseOptions opts{.resolveImage = images.resolver()};

    SUBCASE("skin") {
        auto r = parseOk(R"(Button { skin: nine-slice(image("1.png", 8, 0, 32, 16), 2 4) }
                            Button.off { skin: none })",
                         opts);
        const auto s = button(r).skin;
        REQUIRE(s);
        CHECK(s->texture == tex(1));
        CHECK(s->textureSize == wb::Size{64, 64});
        CHECK(s->region == wb::Rect{8, 0, 32, 16});
        CHECK(s->slice == wb::Insets{4, 2, 4, 2});
        CHECK(s->density == 1);
        CHECK(s->name == wb::TextureName::Invalid);
        CHECK_FALSE(button(r, {}, "off").skin);
    }
    SUBCASE("mark") {
        auto r = parseOk(R"(Checkbox::indicator { mark: image("2.png") }
                            Checkbox.off::indicator { mark: none })",
                         opts);
        const auto m = r.theme->resolve("Checkbox", "", {}, "indicator").mark;
        REQUIRE(m);
        CHECK(m->texture == tex(2));
        CHECK(m->textureSize == wb::Size{128, 128});
        CHECK(m->slice == wb::Insets{});
        CHECK_FALSE(r.theme->resolve("Checkbox", "off", {}, "indicator").mark);
    }
    SUBCASE("focus-ring-skin") {
        auto r = parseOk(R"(Button { focus-ring-skin: nine-slice(image("3.png"), 6) }
                            Button.off { focus-ring-skin: none })",
                         opts);
        const auto f = button(r).focusRingSkin;
        REQUIRE(f);
        CHECK(f->texture == tex(3));
        CHECK(f->slice == wb::Insets::all(6));
        CHECK_FALSE(button(r, {}, "off").focusRingSkin);
    }
    SUBCASE("skin-tint") {
        auto r = parseOk("Button { skin-tint: #ff0000 } Button.off { skin-tint: none }", opts);
        CHECK(button(r).skinTint == kRed);
        CHECK(button(r, {}, "off").skinTint == kWhite);
    }
    SUBCASE("mark-tint") {
        auto r = parseOk("Button { mark-tint: #00ff00 } Button.off { mark-tint: none }", opts);
        CHECK(button(r).markTint == kGreen);
        CHECK(button(r, {}, "off").markTint == kWhite);
    }
    SUBCASE("skin-fit") {
        auto r = parseOk("Button { skin-fit: reveal } Button.s { skin-fit: stretch } Button.off { skin-fit: none }",
                         opts);
        CHECK(button(r).skinFit == wb::SkinFit::Reveal);
        CHECK(button(r, {}, "s").skinFit == wb::SkinFit::Stretch);
        CHECK(button(r, {}, "off").skinFit == wb::SkinFit::Stretch);
        CHECK(hasDiagnostic(parse("Button { skin-fit: cover }", opts), Severity::Error,
                            "expected stretch, reveal or none"));
    }
    SUBCASE("image-rendering") {
        auto r = parseOk(
            "Button { image-rendering: pixelated } Button.s { image-rendering: smooth } "
            "Button.off { image-rendering: none }",
            opts);
        CHECK(button(r).imageFilter == wb::TextureFilter::Nearest);
        CHECK(button(r, {}, "s").imageFilter == wb::TextureFilter::Linear);
        CHECK(button(r, {}, "off").imageFilter == wb::TextureFilter::Linear);
        CHECK(hasDiagnostic(parse("Button { image-rendering: crisp }", opts), Severity::Error,
                            "expected smooth, pixelated or none"));
    }
}

TEST_CASE("a bare image is a nine-slice with no slices") {
    Images images;
    auto r = parseOk(R"(Button { skin: image("1.png", 0, 0, 16, 16) })", {.resolveImage = images.resolver()});
    const auto s = button(r).skin;
    REQUIRE(s);
    CHECK(s->texture == tex(1));
    CHECK(s->region == wb::Rect{0, 0, 16, 16});
    CHECK(s->slice == wb::Insets{});
    CHECK(s->density == 1);
}

TEST_CASE("image density scales the slices") {
    Images images;
    const wb::ThemeParseOptions opts{.resolveImage = images.resolver()};
    auto r = parseOk(R"(Button { skin: nine-slice(image("1.png", 2x), 8) }
                        Button.r { skin: nine-slice(image("1.png", 0, 0, 32, 32, 1.5x), 2 4) })",
                     opts);
    auto s = button(r).skin;
    REQUIRE(s);
    CHECK(s->slice == wb::Insets::all(16));
    CHECK(s->density == 2);
    s = button(r, {}, "r").skin;
    REQUIRE(s);
    CHECK(s->region == wb::Rect{0, 0, 48, 48});
    CHECK(s->slice == wb::Insets{6, 3, 6, 3});
    CHECK(s->density == 1.5f);

    // A resolver's density multiplies the written one (ThemeFile's SVGs at scale).
    const wb::ThemeParseOptions dense{.resolveImage = [](const std::string&) -> std::optional<wb::ResolvedImage> {
        return wb::ResolvedImage{tex(4), {64, 64}, 2};
    }};
    auto d = parseOk(R"(Button { skin: nine-slice(image("x.svg", 1.5x), 4) })", dense);
    s = button(d).skin;
    REQUIRE(s);
    CHECK(s->density == 3);
    CHECK(s->slice == wb::Insets::all(12));

    CHECK(hasDiagnostic(parse(R"(Button { skin: image("1.png", 0x) })", opts), Severity::Error,
                        "a density must be greater than 0"));
}

TEST_CASE("image-set picks the smallest density at or above the scale, else the largest") {
    const char* src = R"(Button { skin: image-set(image("1.png", 1x), image("2.png", 2x), image("3.png", 3x)) })";
    const auto pick = [&](float scale) {
        Images images;
        auto r = parseOk(src, {.resolveImage = images.resolver(), .imageScale = scale});
        // Only the chosen image is loaded.
        CHECK(images.asked.size() == 1);
        const auto s = button(r).skin;
        REQUIRE(s);
        return std::pair(s->texture, s->density);
    };
    CHECK(pick(1) == std::pair(tex(1), 1.f));
    CHECK(pick(1.5f) == std::pair(tex(2), 2.f));
    CHECK(pick(2) == std::pair(tex(2), 2.f));
    CHECK(pick(4) == std::pair(tex(3), 3.f));
    // The default scale is 1, and a scale that is not a positive finite number counts as 1.
    CHECK(pick(0) == std::pair(tex(1), 1.f));

    // Inside a nine-slice the slices follow the chosen density.
    Images images;
    auto r = parseOk(R"(Button { skin: nine-slice(image-set(image("1.png", 1x), image("2.png", 2x)), 5) })",
                     {.resolveImage = images.resolver(), .imageScale = 2});
    const auto s = button(r).skin;
    REQUIRE(s);
    CHECK(s->texture == tex(2));
    CHECK(s->slice == wb::Insets::all(10));
    CHECK(r.scaleDependent);
    CHECK_FALSE(parseOk(R"(Button { skin: image("1.png") })", {.resolveImage = images.resolver()}).scaleDependent);
}

TEST_CASE("an image-set region is in 1x units, so each entry picks the same art") {
    const char* src = R"(Button { skin: image-set(image("1.png", 0, 16, 16, 16, 1x), image("2.png", 0, 16, 16, 16, 2x)) })";
    // The normalised region: the uv rect.
    const auto uvs = [&](float scale, wb::TextureId want) {
        Images images;
        auto r = parseOk(src, {.resolveImage = images.resolver(), .imageScale = scale});
        const auto s = button(r).skin;
        REQUIRE(s);
        CHECK(s->texture == want);
        return wb::Rect{s->region.x / s->textureSize.w, s->region.y / s->textureSize.h,
                        s->region.w / s->textureSize.w, s->region.h / s->textureSize.h};
    };
    // 1.png is 64 px, 2.png 128 px: the same quarter-sized cell of each.
    const wb::Rect one = uvs(1, tex(1));
    CHECK(one == wb::Rect{0, 0.25f, 0.25f, 0.25f});
    CHECK(uvs(2, tex(2)) == one);
}

TEST_CASE("frames parses its counts and rejects fractions") {
    Images images;
    const wb::ThemeParseOptions opts{.resolveImage = images.resolver()};
    auto r = parseOk(R"(Button { skin: frames(image("s.png", 0, 0, 32, 32), 8, 12, 4, 2, once) }
                        Button.loop { skin: nine-slice(frames(image("s.png", 0, 0, 32, 32), 3, 24.5, loop), 4) }
                        Button.far { skin: frames(image("s.png", 0, 0, 8, 8), 2, 12, 1000000, 1000000) })",
                     opts);
    auto s = button(r).skin;
    REQUIRE(s);
    CHECK(s->texture == tex(50));
    CHECK(s->region == wb::Rect{0, 0, 32, 32});
    CHECK(s->frames == wb::SkinFrames{.count = 8, .columns = 4, .gap = 2, .fps = 12, .loop = false});
    s = button(r, {}, "loop").skin;
    REQUIRE(s);
    CHECK(s->frames.count == 3);
    CHECK(s->frames.fps == 24.5f);
    CHECK(s->frames.loop);
    CHECK(s->slice == wb::Insets::all(4));
    // Bounded before narrowing to 16 bits: a million is the cap, not a wrapped value.
    s = button(r, {}, "far").skin;
    REQUIRE(s);
    CHECK(s->frames.gap == 4096);

    // An image's gap and region are 1x units, times the density; a texture()'s are not.
    auto d = parseOk(R"(Button { skin: frames(image("s.png", 0, 0, 8, 8, 2x), 2, 12, 2, 3) }
                        Button.big { skin: frames(image("s.png", 0, 0, 8, 8, 2x), 2, 12, 2, 4000) }
                        Button.t { skin: frames(texture("sheet", 0, 0, 8, 8, 2x), 2, 12, 2, 3) })",
                     {.resolveImage = images.resolver(),
                      .resolveTextureName = [](std::string_view) { return std::pair(name(3), true); }});
    s = button(d).skin;
    REQUIRE(s);
    CHECK(s->region == wb::Rect{0, 0, 16, 16});
    CHECK(s->frames.gap == 6);
    s = button(d, {}, "big").skin;
    REQUIRE(s);
    CHECK(s->frames.gap == 4096);  // re-clamped after scaling
    s = button(d, {}, "t").skin;
    REQUIRE(s);
    CHECK(s->region == wb::Rect{0, 0, 8, 8});
    CHECK(s->frames.gap == 3);

    CHECK(hasDiagnostic(parse(R"(Button { skin: frames(image("s.png"), 2.5, 12) })", opts), Severity::Error,
                        "expected an integer"));
    CHECK(hasDiagnostic(parse(R"(Button { skin: frames(image("s.png"), 4, 12, 1.5) })", opts), Severity::Error,
                        "expected an integer"));
    CHECK(hasDiagnostic(parse(R"(Button { skin: frames(image("s.png"), 2000, 12) })", opts), Severity::Error,
                        "frame count must be 1 to 1024"));
    CHECK(hasDiagnostic(parse(R"(Button { skin: frames(image("s.png"), 0, 12) })", opts), Severity::Error,
                        "frame count must be 1 to 1024"));
}

TEST_CASE("texture resolves through the option and an unknown name is a Warning that keeps the skin") {
    std::map<std::string, int> calls;
    const wb::ThemeParseOptions opts{.resolveTextureName = [&](std::string_view n) {
        ++calls[std::string(n)];
        return n == "ui/button" ? std::pair(name(5), true) : std::pair(name(6), false);
    }};
    auto r = parse(R"(Button { skin: nine-slice(texture("ui/button", 2x), 4) }
                      Button:hover { skin: texture("ui/button", 1, 2, 3, 4) }
                      Checkbox::indicator { mark: texture("ui/streamed") })",
                   opts);
    REQUIRE(r.ok());
    CHECK(hasDiagnostic(r, Severity::Warning, "unknown texture 'ui/streamed'"));
    // Once per name per parse.
    CHECK(calls == std::map<std::string, int>{{"ui/button", 1}, {"ui/streamed", 1}});
    auto s = button(r).skin;
    REQUIRE(s);
    CHECK(s->name == name(5));
    CHECK(s->texture == wb::TextureId::Invalid);
    CHECK(s->density == 2);
    CHECK(s->slice == wb::Insets::all(8));
    s = button(r, wb::WidgetState::Hovered).skin;
    REQUIRE(s);
    CHECK(s->region == wb::Rect{1, 2, 3, 4});
    const auto m = r.theme->resolve("Checkbox", "", {}, "indicator").mark;
    REQUIRE(m);
    CHECK(m->name == name(6));

    // An Invalid name (Context::resolveTextureName called from inside its own resolver) is the
    // same Warning, and the skin is kept naming nothing.
    auto inv = parse(R"(Button { skin: texture("ui/again") })",
                     {.resolveTextureName = [](std::string_view) { return std::pair(wb::TextureName::Invalid, false); }});
    REQUIRE(inv.ok());
    CHECK(hasDiagnostic(inv, Severity::Warning, "unknown texture 'ui/again'"));
    const auto kept = button(inv).skin;
    REQUIRE(kept);
    CHECK(kept->name == wb::TextureName::Invalid);
    CHECK(kept->texture == wb::TextureId::Invalid);
}

TEST_CASE("texture without a resolver is an Error") {
    auto r = parse(R"(Button { skin: texture("ui/button") })", {});
    CHECK_FALSE(r.ok());
    CHECK(hasDiagnostic(r, Severity::Error, "texture() needs a texture resolver (none was given)"));
}

TEST_CASE("a resolver that throws during a parse is an Error") {
    auto r = parse(R"(Button { skin: texture("ui/button") })",
                   {.resolveTextureName = [](std::string_view) -> std::pair<wb::TextureName, bool> {
                       throw std::runtime_error("no atlas");
                   }});
    CHECK_FALSE(r.ok());
    CHECK(hasDiagnostic(r, Severity::Error, "texture resolver threw: no atlas"));

    // Through a Context (as ThemeFile does): its resolver's throw propagates out of
    // resolveTextureName into the parse.
    wb::Context ctx;
    ctx.setTextureResolver([](std::string_view) -> std::optional<wb::TextureRef> { throw std::runtime_error("lost"); });
    auto c = parse(R"(Button { skin: texture("ui/button") })",
                   {.resolveTextureName = [&](std::string_view n) { return ctx.resolveTextureName(n); }});
    CHECK(hasDiagnostic(c, Severity::Error, "texture resolver threw: lost"));
}

TEST_CASE("a texture region is relative to the resolved region") {
    wb::Context ctx;
    ctx.setTextureResolver([](std::string_view n) -> std::optional<wb::TextureRef> {
        if (n != "atlas") return std::nullopt;
        return wb::TextureRef{tex(90), {64, 64}, {16, 16, 32, 32}, 1};
    });
    auto r = parseOk(R"(Panel { skin: texture("atlas", 4, 4, 8, 8) })",
                     {.resolveTextureName = [&](std::string_view n) { return ctx.resolveTextureName(n); }});
    auto& w = ctx.createWindow({.size = {100, 100}});
    ctx.setTheme(r.theme);
    w.root().add<wb::Panel>();
    ctx.update(0);
    const wb::DrawList& dl = ctx.paintWindow(w);
    int found = 0;
    for (const wb::DrawCmd& c : dl.commands) {
        if (c.texture != tex(90) || c.indexCount == 0) continue;
        ++found;
        float u0 = 1, v0 = 1, u1 = 0, v1 = 0;
        for (std::uint32_t i = 0; i < c.indexCount; ++i) {
            const wb::Vertex& v = dl.vertices[dl.indices[c.indexOffset + i]];
            u0 = std::min(u0, v.uv.x);
            v0 = std::min(v0, v.uv.y);
            u1 = std::max(u1, v.uv.x);
            v1 = std::max(v1, v.uv.y);
        }
        // Texels 20..28 of 64 (inset by at most half a texel: the region is scaled and lies
        // inside the texture).
        CHECK(u0 >= 20.f / 64 - 1e-6f);
        CHECK(u0 <= 20.5f / 64 + 1e-6f);
        CHECK(u1 >= 27.5f / 64 - 1e-6f);
        CHECK(u1 <= 28.f / 64 + 1e-6f);
        CHECK(v0 >= 20.f / 64 - 1e-6f);
        CHECK(v0 <= 20.5f / 64 + 1e-6f);
        CHECK(v1 >= 27.5f / 64 - 1e-6f);
        CHECK(v1 <= 28.f / 64 + 1e-6f);
    }
    CHECK(found == 1);
}

TEST_CASE("an image or texture region is a whole number bounded at 16384") {
    Images images;
    const wb::ThemeParseOptions opts{.resolveImage = images.resolver(),
                                     .resolveTextureName = [](std::string_view) { return std::pair(name(3), true); }};
    CHECK(hasDiagnostic(parse(R"(Button { skin: image("s.png", 0.5, 0, 8, 8) })", opts), Severity::Error,
                        "expected an integer"));
    CHECK(hasDiagnostic(parse(R"(Button { skin: texture("t", 0, 0, 8.25, 8) })", opts), Severity::Error,
                        "expected an integer"));
    // A texture() region is not clamped to a texture at parse: the bound holds it.
    auto r = parseOk(R"(Button { skin: texture("t", 20000, 0, 100000, 16384) })", opts);
    const auto s = button(r).skin;
    REQUIRE(s);
    CHECK(s->region == wb::Rect{16384, 0, 16384, 16384});
}

TEST_CASE("an image density is capped at 16x before it scales the region and slices") {
    Images images;
    const wb::ThemeParseOptions opts{.resolveImage = images.resolver()};
    auto r = parseOk(R"(Button { skin: nine-slice(image("s.png", 0, 0, 8, 8, 1000x), 1) })", opts);
    const auto s = button(r).skin;
    REQUIRE(s);
    CHECK(s->density == 16);
    CHECK(s->region == wb::Rect{0, 0, 128, 128});
    CHECK(s->slice == wb::Insets::all(16));
}

TEST_CASE("a density outside an image value is an Error") {
    const std::string_view message = "a density (2x) is only allowed in image(), texture() and image-set()";
    CHECK(hasDiagnostic(parse("Button { radius: 2x }", {}), Severity::Error, message));
    CHECK(hasDiagnostic(parse("Button { padding: 4 2x }", {}), Severity::Error, message));
    Images images;
    CHECK(hasDiagnostic(parse(R"(Button { skin: frames(image("s.png"), 2x, 12) })",
                              {.resolveImage = images.resolver()}),
                        Severity::Error, message));
    CHECK(hasDiagnostic(parse(R"(Button { skin: nine-slice(image("s.png"), 2x) })",
                              {.resolveImage = images.resolver()}),
                        Severity::Error, message));
    // Another unit is still an Error of its own.
    CHECK(hasDiagnostic(parse("Button { radius: 2px }", {}), Severity::Error, "numbers take no units"));
}

TEST_CASE("image values are allowed only in skin, mark and focus-ring-skin") {
    Images images;
    const wb::ThemeParseOptions opts{.resolveImage = images.resolver(),
                                     .resolveTextureName = [](std::string_view) { return std::pair(name(1), true); }};
    for (std::string_view fn : {"nine-slice", "image", "image-set", "texture", "frames"}) {
        const std::string src = "Button { background: " + std::string(fn) + "(\"1.png\") }";
        auto r = parse(src, opts);
        CHECK(hasDiagnostic(r, Severity::Error,
                            std::string(fn) + "() is only allowed in skin, mark and focus-ring-skin values"));
    }
    CHECK(hasDiagnostic(parse(R"(Button { skin-tint: image("1.png") })", opts), Severity::Error,
                        "image() is only allowed in skin, mark and focus-ring-skin values"));
    CHECK(images.asked.empty());
}

TEST_CASE("skin-tint, mark-tint, skin-fit and image-rendering cascade across rules") {
    Images images;
    auto r = parseOk(R"(Button { skin-tint: #ff0000; mark-tint: #00ff00; skin-fit: reveal; image-rendering: pixelated;
                                 skin: image("1.png") }
                        Button:hover { skin: image("2.png") }
                        Button:pressed { skin-tint: #0000ff })",
                     {.resolveImage = images.resolver()});
    const wb::Style hover = button(r, wb::WidgetState::Hovered);
    REQUIRE(hover.skin);
    CHECK(hover.skin->texture == tex(2));
    CHECK(hover.skinTint == kRed);
    CHECK(hover.markTint == kGreen);
    CHECK(hover.skinFit == wb::SkinFit::Reveal);
    CHECK(hover.imageFilter == wb::TextureFilter::Nearest);
    const wb::Style both = button(r, wb::WidgetState::Hovered | wb::WidgetState::Pressed);
    CHECK(both.skin->texture == tex(2));
    CHECK(both.skinTint == kBlue);
    CHECK(both.markTint == kGreen);
}

TEST_CASE("skin-tint and skin-frame keyframes parse into SkinTint and SkinFrame tracks") {
    auto r = parseOk(R"(@animation scrub {
        duration: 1;
        from { skin-tint: #ff0000; skin-frame: 0 }
        to   { skin-tint: #0000ff; skin-frame: 7 }
    })",
                     {});
    CHECK(r.diagnostics.empty());
    const auto anim = r.theme->animation("scrub");
    REQUIRE(anim);
    REQUIRE(anim->tracks.size() == 2);
    CHECK(anim->tracks[0].property == wb::AnimProperty::SkinTint);
    CHECK(anim->tracks[0].keys.front().color == kRed);
    CHECK(anim->tracks[0].keys.back().color == kBlue);
    CHECK(anim->tracks[1].property == wb::AnimProperty::SkinFrame);
    CHECK(anim->tracks[1].keys.front().value == 0);
    CHECK(anim->tracks[1].keys.back().value == 7);
}

TEST_CASE("@prompts fills the theme's icon table for every family") {
    Images images;
    const wb::ThemeParseOptions opts{.resolveImage = images.resolver()};
    auto r = parseOk(R"(
        @prompts xbox { a: image("1.png"); left-trigger: image("2.png"); dpad-up: image("3.png") }
        @prompts playstation { a: image("4.png") }
        @prompts nintendo { a: image("5.png") }
        @prompts gamepad { start: image("6.png"); guide: nine-slice(image("7.png"), 4) }
        @prompts touch { b: frames(image("2.png", 0, 0, 16, 16), 4, 10) }
        @prompts keyboard { enter: image("8.png") }
    )",
                     opts);
    const wb::Theme& t = *r.theme;
    using F = wb::InputFamily;
    using B = wb::GamepadButton;
    REQUIRE(t.promptIcon(F::Xbox, B::A));
    CHECK(t.promptIcon(F::Xbox, B::A)->texture == tex(1));
    CHECK(t.promptIcon(F::Xbox, B::LeftTrigger)->texture == tex(2));
    CHECK(t.promptIcon(F::Xbox, B::DPadUp)->texture == tex(3));
    CHECK(t.promptIcon(F::PlayStation, B::A)->texture == tex(4));
    CHECK(t.promptIcon(F::Nintendo, B::A)->texture == tex(5));
    CHECK(t.promptIcon(F::Gamepad, B::Start)->texture == tex(6));
    REQUIRE(t.promptIcon(F::Gamepad, B::Guide));
    CHECK(t.promptIcon(F::Gamepad, B::Guide)->slice == wb::Insets::all(4));
    REQUIRE(t.promptIcon(F::Touch, B::B));
    CHECK(t.promptIcon(F::Touch, B::B)->frames.count == 4);
    REQUIRE(t.promptIcon(wb::Key::Enter));
    CHECK(t.promptIcon(wb::Key::Enter)->texture == tex(8));
    // Nothing else is set, and families do not leak into each other.
    CHECK_FALSE(t.promptIcon(F::Xbox, B::B));
    CHECK_FALSE(t.promptIcon(F::PlayStation, B::Start));
    CHECK_FALSE(t.promptIcon(wb::Key::Escape));
}

TEST_CASE("an unknown prompt family or control is an error at its line and the rest still applies") {
    Images images;
    const wb::ThemeParseOptions opts{.resolveImage = images.resolver()};
    // Parsing carries on after each one: every later mistake is reported too.
    auto r = parse("@prompts atari {\n a: image(\"1.png\");\n}\n"
                   "@prompts xbox {\n a: image(\"1.png\");\n turbo: image(\"2.png\");\n b: image(\"3.png\");\n"
                   " bogus2: image(\"4.png\")\n}\n"
                   "@prompts keyboard {\n nokey: image(\"1.png\");\n}\n",
                   opts);
    CHECK_FALSE(r.ok());
    CHECK_FALSE(r.theme);
    std::vector<std::pair<int, std::string>> errors;
    for (const auto& d : r.diagnostics)
        if (d.severity == Severity::Error) errors.emplace_back(d.line, d.message);
    REQUIRE(errors.size() == 4);
    CHECK(errors[0] == std::pair<int, std::string>{1, "unknown prompt family 'atari'"});
    CHECK(errors[1] == std::pair<int, std::string>{6, "unknown prompt control 'turbo'"});
    CHECK(errors[2] == std::pair<int, std::string>{8, "unknown prompt control 'bogus2'"});
    CHECK(errors[3] == std::pair<int, std::string>{11, "unknown prompt control 'nokey'"});
}

TEST_CASE("keyboard prompt names match case-insensitively") {
    Images images;
    const wb::ThemeParseOptions opts{.resolveImage = images.resolver()};
    auto r = parseOk(R"(@prompts keyboard { ENTER: image("1.png"); Esc: image("2.png"); f5: image("3.png"); s: image("4.png") })",
                     opts);
    CHECK(r.theme->promptIcon(wb::Key::Enter)->texture == tex(1));
    CHECK(r.theme->promptIcon(wb::Key::Escape)->texture == tex(2));
    CHECK(r.theme->promptIcon(wb::Key::F5)->texture == tex(3));
    CHECK(r.theme->promptIcon(wb::Key::S)->texture == tex(4));
}

TEST_CASE("hot reload replaces the prompt icons") {
    Images images;
    const wb::ThemeParseOptions opts{.resolveImage = images.resolver()};
    auto first = parseOk(R"(@prompts xbox { a: image("1.png") } @prompts keyboard { enter: image("1.png") })", opts);
    auto second = parseOk(R"(@prompts xbox { b: image("2.png") })", opts);
    wb::Theme live(*first.theme);
    REQUIRE(live.promptIcon(wb::InputFamily::Xbox, wb::GamepadButton::A));
    const auto generation = live.generation();
    live.assign(*second.theme);
    CHECK(live.generation() != generation);
    CHECK_FALSE(live.promptIcon(wb::InputFamily::Xbox, wb::GamepadButton::A));
    CHECK_FALSE(live.promptIcon(wb::Key::Enter));
    REQUIRE(live.promptIcon(wb::InputFamily::Xbox, wb::GamepadButton::B));
    CHECK(live.promptIcon(wb::InputFamily::Xbox, wb::GamepadButton::B)->texture == tex(2));
}
