#include <doctest/doctest.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/theme_file.hpp"
#include "widgetbox/widget.hpp"

// Layer 3c: effect properties in .wbtheme rules.

using doctest::Approx;

namespace {

constexpr wb::Color kRed{255, 0, 0, 255};
constexpr wb::Color kBlue{0, 0, 255, 255};

// Binds "glass" to shader 42 and "frost" to shader 43.
wb::ShaderId shaders(std::string_view name) {
    if (name == "glass") return wb::ShaderId{42};
    if (name == "frost") return wb::ShaderId{43};
    return wb::ShaderId::Invalid;
}

wb::ThemeParseResult parse(std::string_view src) {
    return wb::parseTheme(src, {.resolveShader = shaders});
}

std::string formatted(const wb::ThemeParseResult& r) {
    std::string out;
    for (const auto& d : r.diagnostics) out += d.format() + "\n";
    return out;
}

// The effects a theme with `src` resolves for a plain Widget.
wb::Effects effectsOf(std::string_view src) {
    auto r = parse(src);
    INFO(formatted(r));
    REQUIRE(r.ok());
    REQUIRE(r.diagnostics.empty());
    return r.theme->resolve("Widget", "", {}).effects;
}

}  // namespace

TEST_CASE("every effect property parses into its slot") {
    SUBCASE("glow") {
        const wb::Effects e = effectsOf("Widget { glow: #ff0000 6 2 }");
        REQUIRE(e.spread);
        CHECK(*e.spread == wb::SpreadEffect{.kind = wb::SpreadKind::Glow, .color = kRed, .radius = 6, .strength = 2});
        CHECK(effectsOf("Widget { glow: #ff0000 6 }").spread->strength == 1);
    }
    SUBCASE("outline") {
        const wb::Effects e = effectsOf("Widget { outline: #0000ff 3 }");
        REQUIRE(e.spread);
        CHECK(*e.spread == wb::SpreadEffect{.kind = wb::SpreadKind::Outline, .color = kBlue, .radius = 3});
    }
    SUBCASE("shadow-shape") {
        const wb::Effects e = effectsOf("Widget { shadow-shape: #0000ff 5 2 -3 }");
        REQUIRE(e.spread);
        CHECK(*e.spread ==
              wb::SpreadEffect{.kind = wb::SpreadKind::DropShadow, .color = kBlue, .radius = 5, .offset = {2, -3}});
    }
    SUBCASE("tint") {
        const wb::Effects e = effectsOf("Widget { tint: #ff0000 0.25 }");
        REQUIRE(e.color);
        CHECK(*e.color == wb::ColorEffect{.kind = wb::ColorEffectKind::Tint, .color = kRed, .amount = 0.25f});
        CHECK(effectsOf("Widget { tint: #ff0000 40% }").color->amount == Approx(0.4f));
    }
    SUBCASE("desaturate") {
        const wb::Effects e = effectsOf("Widget { desaturate: 0.75 }");
        REQUIRE(e.color);
        CHECK(*e.color == wb::ColorEffect{.kind = wb::ColorEffectKind::Desaturate, .amount = 0.75f});
    }
    SUBCASE("dissolve") {
        const wb::Effects e = effectsOf("Widget { dissolve: 0.5 #0000ff 7 }");
        REQUIRE(e.color);
        CHECK(*e.color ==
              wb::ColorEffect{.kind = wb::ColorEffectKind::Dissolve, .color = kBlue, .amount = 0.5f, .seed = 7});
        CHECK(effectsOf("Widget { dissolve: 0.5 #0000ff }").color->seed == 0);
    }
    SUBCASE("shine") {
        const wb::Effects e = effectsOf("Widget { shine: #ff0000 45 30 0.5 }");
        REQUIRE(e.color);
        CHECK(*e.color == wb::ColorEffect{.kind = wb::ColorEffectKind::Shine, .color = kRed, .angle = 45, .width = 30,
                                          .speed = 0.5f});
    }
    SUBCASE("wobble") {
        const wb::Effects e = effectsOf("Widget { wobble: 3 2 0.5 }");
        REQUIRE(e.deform);
        CHECK(*e.deform ==
              wb::DeformEffect{.kind = wb::DeformKind::Wobble, .amplitude = 3, .frequency = 2, .speed = 0.5f});
        const wb::Effects g = effectsOf("Widget { wobble: 3 2 0.5 8 4 }");
        CHECK(g.deform->gridX == 8);
        CHECK(g.deform->gridY == 4);
    }
    SUBCASE("ripple") {
        const wb::Effects e = effectsOf("Widget { ripple: 2 3 1.5 }");
        REQUIRE(e.deform);
        CHECK(*e.deform ==
              wb::DeformEffect{.kind = wb::DeformKind::Ripple, .amplitude = 2, .frequency = 3, .speed = 1.5f});
    }
    SUBCASE("pulse") {
        const wb::Effects e = effectsOf("Widget { pulse: 5 2 }");
        REQUIRE(e.deform);
        CHECK(*e.deform == wb::DeformEffect{.kind = wb::DeformKind::ScalePulse, .amplitude = 5, .speed = 2});
        CHECK(effectsOf("Widget { pulse: 5% 2 }").deform->amplitude == Approx(5));
    }
    SUBCASE("backdrop-blur") {
        const wb::Effects e = effectsOf("Widget { backdrop-blur: 10 #0000ff }");
        REQUIRE(e.backdrop);
        CHECK(*e.backdrop == wb::BackdropBlur{.radius = 10, .tint = kBlue});
        CHECK(*effectsOf("Widget { backdrop-blur: 10 }").backdrop == wb::BackdropBlur{.radius = 10});
    }
    SUBCASE("shader") {
        const wb::Effects e = effectsOf("Widget { shader: glass 0.5 1 -2 }");
        REQUIRE(e.shader);
        CHECK(e.shader->id == wb::ShaderId{42});
        CHECK(e.shader->params[0] == 0.5f);
        CHECK(e.shader->params[1] == 1);
        CHECK(e.shader->params[2] == -2);
        CHECK(e.shader->params[3] == 0);
        CHECK(effectsOf("Widget { shader: frost }").shader->id == wb::ShaderId{43});
        const wb::Effects all = effectsOf("Widget { shader: glass 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 }");
        CHECK(all.shader->params[15] == 15);
        auto r = parse("Widget { shader: glass 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 }");
        CHECK_FALSE(r.ok());
        CHECK(formatted(r).find("at most 16") != std::string::npos);
    }
    SUBCASE("isolate") {
        CHECK(effectsOf("Widget { isolate: true }").isolate);
        CHECK_FALSE(effectsOf("Widget { isolate: true; isolate: false }").isolate);
    }
    SUBCASE("several slots in one rule") {
        const wb::Effects e = effectsOf("Widget { glow: #ff0000 4; desaturate: 1; wobble: 1 1 1; backdrop-blur: 3 }");
        CHECK(e.spread);
        CHECK(e.color);
        CHECK(e.deform);
        CHECK(e.backdrop);
        CHECK_FALSE(e.shader);
    }
    SUBCASE("a malformed value is an error") {
        CHECK_FALSE(parse("Widget { glow: 4 #ff0000 }").ok());
        CHECK_FALSE(parse("Widget { dissolve: 0.5 #ff0000 1.5 }").ok());
        CHECK_FALSE(parse("Widget { isolate: maybe }").ok());
        CHECK_FALSE(parse("Widget { effects: all }").ok());
    }
}

TEST_CASE("none unsets a slot and effects: none clears them all") {
    const char* const base = "Widget { glow: #ff0000 4; tint: #0000ff 0.5; wobble: 1 1 1; backdrop-blur: 3; "
                             "shader: glass; isolate: true }\n";
    const wb::Effects full = effectsOf(base);
    REQUIRE(full.spread);
    REQUIRE(full.shader);

    const wb::Effects noGlow = effectsOf(std::string(base) + "Widget:hover { glow: none }");
    CHECK(noGlow == full);  // the hover rule does not apply to state 0
    auto r = parse(std::string(base) + "Widget:hover { glow: none; tint: none; shader: none }");
    REQUIRE(r.ok());
    const wb::Effects hovered = r.theme->resolve("Widget", "", wb::WidgetState::Hovered).effects;
    CHECK_FALSE(hovered.spread);
    CHECK_FALSE(hovered.color);
    CHECK_FALSE(hovered.shader);
    CHECK(hovered.deform == full.deform);
    CHECK(hovered.backdrop == full.backdrop);
    CHECK(hovered.isolate);

    auto r2 = parse(std::string(base) + "Widget:hover { wobble: none; pulse: none; backdrop-blur: none; isolate: none }");
    // wobble and pulse share the deform slot: reported, still fine.
    REQUIRE(r2.ok());
    const wb::Effects h2 = r2.theme->resolve("Widget", "", wb::WidgetState::Hovered).effects;
    CHECK_FALSE(h2.deform);
    CHECK_FALSE(h2.backdrop);
    CHECK_FALSE(h2.isolate);
    CHECK(h2.spread == full.spread);

    auto cleared = parse(std::string(base) + "Widget:hover { effects: none }");
    REQUIRE(cleared.ok());
    CHECK(cleared.theme->resolve("Widget", "", wb::WidgetState::Hovered).effects == wb::Effects{});

    // effects: none clears what came before it in the same rule; what follows it applies.
    auto mixed = parse(std::string(base) + "Widget:hover { desaturate: 1; effects: none; outline: #0000ff 2 }");
    REQUIRE(mixed.ok());
    const wb::Effects m = mixed.theme->resolve("Widget", "", wb::WidgetState::Hovered).effects;
    CHECK_FALSE(m.color);
    CHECK_FALSE(m.deform);
    REQUIRE(m.spread);
    CHECK(m.spread->kind == wb::SpreadKind::Outline);

    // A slot unset then set again in one rule ends set (a none counts as setting the slot).
    auto ar = parse("Widget { glow: none; outline: #0000ff 2 }");
    REQUIRE(ar.ok());
    CHECK(ar.diagnostics.size() == 1);
    const wb::Effects again = ar.theme->resolve("Widget", "", {}).effects;
    REQUIRE(again.spread);
    CHECK(again.spread->kind == wb::SpreadKind::Outline);
}

TEST_CASE("a slot set twice in one rule keeps the later and reports it") {
    auto r = wb::parseTheme("Widget {\n  glow: #ff0000 4;\n  outline: #0000ff 2;\n  tint: #ff0000 1;\n"
                            "  dissolve: 0.5 #0000ff;\n  wobble: 1 1 1;\n  pulse: 3 1;\n}\n",
                            {.path = "t.wbtheme"});
    INFO(formatted(r));
    REQUIRE(r.ok());  // warnings only
    REQUIRE(r.diagnostics.size() == 3);
    CHECK(r.diagnostics[0].severity == wb::ThemeDiagnostic::Severity::Warning);
    CHECK(r.diagnostics[0].format() == "t.wbtheme:3:3: warning: effect slot spread set twice");
    CHECK(r.diagnostics[1].format() == "t.wbtheme:5:3: warning: effect slot color set twice");
    CHECK(r.diagnostics[2].format() == "t.wbtheme:7:3: warning: effect slot deform set twice");
    const wb::Effects e = r.theme->resolve("Widget", "", {}).effects;
    CHECK(e.spread->kind == wb::SpreadKind::Outline);
    CHECK(e.color->kind == wb::ColorEffectKind::Dissolve);
    CHECK(e.deform->kind == wb::DeformKind::ScalePulse);

    // Two rules setting one slot is the cascade, not a repeat.
    auto two = parse("Widget { glow: #ff0000 4 }\nWidget { outline: #0000ff 2 }\n");
    CHECK(two.diagnostics.empty());
}

TEST_CASE("an unknown theme shader is a diagnostic") {
    auto r = wb::parseTheme("Widget { glow: #ff0000 4; shader: nope 1 2 }\n",
                            {.path = "t.wbtheme", .resolveShader = shaders});
    INFO(formatted(r));
    REQUIRE(r.ok());  // the property is ignored, the rest applies
    REQUIRE(r.diagnostics.size() == 1);
    CHECK(r.diagnostics[0].format() == "t.wbtheme:1:35: warning: unknown shader 'nope'");
    const wb::Effects e = r.theme->resolve("Widget", "", {}).effects;
    CHECK_FALSE(e.shader);
    CHECK(e.spread);

    // Without a resolver every name is unknown.
    auto none = wb::parseTheme("Widget { shader: glass }\n");
    REQUIRE(none.diagnostics.size() == 1);
    CHECK(none.diagnostics[0].message == "unknown shader 'glass'");

    // A ThemeFile resolves names through its Context.
    wb::Context ctx;
    ctx.registerShaderName("glass", wb::ShaderId{77});
    const auto files = std::make_shared<std::map<std::string, std::string>>();
    (*files)["fx.wbtheme"] = "Widget { shader: glass 3 }\n";
    wb::ThemeFile file(ctx, "fx.wbtheme",
                       wb::ThemeFileOptions{.watch = false,
                                            .read = [files](const std::string& p) -> std::optional<std::string> {
                                                auto it = files->find(p);
                                                if (it == files->end()) return std::nullopt;
                                                return it->second;
                                            }});
    REQUIRE(file.ok());
    CHECK(file.diagnostics().empty());
    const wb::Effects fe = file.theme()->resolve("Widget", "", {}).effects;
    REQUIRE(fe.shader);
    CHECK(fe.shader->id == wb::ShaderId{77});
    CHECK(fe.shader->params[0] == 3);
}

TEST_CASE("a hot reload changes a widget's glow on the next frame") {
    const auto files = std::make_shared<std::map<std::string, std::string>>();
    (*files)["fx.wbtheme"] = "@base dark;\nWidget.lit { background: #ffffff; glow: #ff0000 4 }\n";
    wb::Context ctx;
    std::optional<wb::ThemeFile> file;
    file.emplace(ctx, "fx.wbtheme",
                 wb::ThemeFileOptions{.watch = false,
                                      .read = [files](const std::string& p) -> std::optional<std::string> {
                                          auto it = files->find(p);
                                          if (it == files->end()) return std::nullopt;
                                          return it->second;
                                      }});
    REQUIRE(file->ok());
    ctx.setTheme(file->theme());
    auto& win = ctx.createWindow({.size{200, 100}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& w = canvas.add<wb::Widget>();
    w.setTag("lit");
    w.layout().offsets = {50, 30, 150, 70};
    ctx.update(0);
    const wb::DrawList& first = ctx.paintWindow(win);
    REQUIRE(first.layers.size() == 1);
    CHECK(first.layers[0].fx.spreadFx.color == kRed);
    CHECK(first.layers[0].fx.spreadFx.radius == 4);

    (*files)["fx.wbtheme"] = "@base dark;\nWidget.lit { background: #ffffff; glow: #0000ff 8 2 }\n";
    REQUIRE(file->reload());
    ctx.update(0);
    CHECK(w.effects().spread->color == kBlue);
    const wb::DrawList& next = ctx.paintWindow(win);
    REQUIRE(next.layers.size() == 1);
    CHECK(next.layers[0].fx.spreadFx.color == kBlue);
    CHECK(next.layers[0].fx.spreadFx.radius == 8);
    CHECK(next.layers[0].fx.spreadFx.strength == 2);
    file.reset();  // before the Context
}
