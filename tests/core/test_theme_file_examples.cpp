#include <doctest/doctest.h>

#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>

#include "widgetbox/theme.hpp"
#include "widgetbox/theme_file.hpp"
#include "widgetbox/widget.hpp"

// The theme switcher's .wbtheme files are golden files: dark.wbtheme and light.wbtheme (which
// import widgets.wbtheme) must resolve exactly like themes::dark() and themes::light() plus the
// example's two Label rules, for every style the built-in rules can produce.

namespace {

std::string hex(wb::Color c) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "#%02X%02X%02X%02X", c.r, c.g, c.b, c.a);
    return buf;
}

std::string num(float v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.9g", static_cast<double>(v));
    return buf;
}

std::string insets(wb::Insets i) {
    return "{" + num(i.left) + " " + num(i.top) + " " + num(i.right) + " " + num(i.bottom) + "}";
}

std::string shadow(const std::optional<wb::Shadow>& s) {
    if (!s) return "none";
    return num(s->offset.x) + " " + num(s->offset.y) + " " + num(s->blur) + " " + hex(s->color);
}

std::string skin(const std::optional<wb::NineSlice>& s) {
    if (!s) return "none";
    return "texture " + std::to_string(static_cast<std::uint64_t>(s->texture)) + " slice " +
           insets(s->slice);
}

std::string ring(const wb::FocusRing& r) {
    return num(r.width) + " " + num(r.offset) + " " + hex(r.color);
}

// The first field where `got` differs from `want`, as "field: got X, want Y"; empty when the
// styles are equal.
std::string firstDifference(const wb::Style& got, const wb::Style& want) {
    auto field = [](const char* name, const std::string& g, const std::string& w) {
        return std::string(name) + ": got " + g + ", want " + w;
    };
    if (got.background != want.background) return field("background", hex(got.background), hex(want.background));
    if (got.foreground != want.foreground) return field("foreground", hex(got.foreground), hex(want.foreground));
    if (got.border != want.border) return field("border", hex(got.border), hex(want.border));
    if (got.borderWidth != want.borderWidth) return field("borderWidth", num(got.borderWidth), num(want.borderWidth));
    if (got.radius != want.radius) return field("radius", num(got.radius), num(want.radius));
    if (got.padding != want.padding) return field("padding", insets(got.padding), insets(want.padding));
    if (got.shadow != want.shadow) return field("shadow", shadow(got.shadow), shadow(want.shadow));
    if (got.skin != want.skin) return field("skin", skin(got.skin), skin(want.skin));
    if (got.fontSize != want.fontSize) return field("fontSize", num(got.fontSize), num(want.fontSize));
    if (got.transitionSeconds != want.transitionSeconds)
        return field("transitionSeconds", num(got.transitionSeconds), num(want.transitionSeconds));
    if (got.focusRing != want.focusRing) return field("focusRing", ring(got.focusRing), ring(want.focusRing));
    if (got.fontFamily != want.fontFamily) return field("fontFamily", got.fontFamily, want.fontFamily);
    // A field added to Style but not to this list.
    if (!(got == want)) return "a Style field this test does not name";
    return {};
}

// The first token where `got` differs from `want`; empty when they are equal.
std::string tokenDifference(const wb::ThemeTokens& got, const wb::ThemeTokens& want) {
    const auto& g = got.palette;
    const auto& w = want.palette;
    struct C { const char* name; wb::Color a, b; };
    for (const C& c : {C{"background", g.background, w.background}, C{"surface", g.surface, w.surface},
                       C{"surface-raised", g.surfaceRaised, w.surfaceRaised},
                       C{"primary", g.primary, w.primary}, C{"on-primary", g.onPrimary, w.onPrimary},
                       C{"text", g.text, w.text}, C{"text-muted", g.textMuted, w.textMuted},
                       C{"border", g.border, w.border}, C{"focus-ring", g.focusRing, w.focusRing},
                       C{"danger", g.danger, w.danger}})
        if (c.a != c.b) return std::string("palette ") + c.name + ": got " + hex(c.a) + ", want " + hex(c.b);
    struct F { const char* name; float a, b; };
    for (const F& f : {F{"radius-sm", got.radiusSm, want.radiusSm}, F{"radius-md", got.radiusMd, want.radiusMd},
                       F{"radius-lg", got.radiusLg, want.radiusLg},
                       F{"spacing-unit", got.spacingUnit, want.spacingUnit},
                       F{"border-width", got.borderWidth, want.borderWidth},
                       F{"font-size", got.fontSize, want.fontSize},
                       F{"transition", got.transitionSeconds, want.transitionSeconds}})
        if (f.a != f.b) return std::string(f.name) + ": got " + num(f.a) + ", want " + num(f.b);
    if (got.fontFamily != want.fontFamily)
        return "font-family: got " + got.fontFamily + ", want " + want.fontFamily;
    if (got.elevation1 != want.elevation1)
        return "elevation-1: got " + shadow(got.elevation1) + ", want " + shadow(want.elevation1);
    if (got.elevation2 != want.elevation2)
        return "elevation-2: got " + shadow(got.elevation2) + ", want " + shadow(want.elevation2);
    if (got.isLight != want.isLight) return "light: differs";
    return {};
}

struct Triple {
    const char* type;
    const char* tag;
    const char* part;
};

// Every (type, tag, part) the built-in rules and the example's Label rules style, plus an
// untagged unknown type and an unknown tag, which catch a stray '*' or tag rule.
constexpr Triple kTriples[] = {
    {"Button", "", ""}, {"Button", "primary", ""}, {"Button", "danger", ""}, {"Button", "other", ""},
    {"Panel", "", ""}, {"Panel", "frame", ""},
    {"Label", "", ""}, {"Label", "muted", ""}, {"Label", "heading", ""},
    {"Checkbox", "", ""}, {"Checkbox", "", "indicator"},
    {"Radio", "", ""}, {"Radio", "", "indicator"},
    {"Slider", "", "track"}, {"Slider", "", "fill"}, {"Slider", "", "thumb"},
    {"ProgressBar", "", ""}, {"ProgressBar", "", "fill"},
    {"ScrollArea", "", "thumb"},
    {"Dropdown", "", ""}, {"Dropdown", "", "arrow"}, {"Dropdown", "", "placeholder"},
    {"TextField", "", ""}, {"TextField", "", "selection"}, {"TextField", "", "placeholder"},
    {"Popup", "", ""}, {"DropdownItem", "", ""}, {"Tooltip", "", ""}, {"Separator", "", ""},
    {"Other", "", ""},
};

// The built-in theme from `tokens` plus the example's two Label rules (as main.cpp used to add
// them in C++).
std::shared_ptr<wb::Theme> expectedTheme(const wb::ThemeTokens& tokens) {
    auto t = wb::themes::fromTokens(tokens);
    t->rule({"Label", "muted"}, {.foreground = t->tokens().palette.textMuted});
    t->rule({"Label", "heading"}, {.fontSize = 18});
    return t;
}

// Parses the example file `name` and returns the first difference from `expected` as
// "<triple> state <mask>: <field>: got .., want ..", or a token difference; empty if none.
// Also counts the differing (triple, state) pairs.
std::string compareExample(const char* name, const wb::Theme& expected, int& mismatches) {
    const std::string path = std::string(WB_EXAMPLES_DIR) + "/theme_switcher/themes/" + name;
    const std::optional<std::string> text = wb::readFileBytes(path);
    REQUIRE_MESSAGE(text.has_value(), "cannot read " << path);
    const wb::ThemeParseResult r = wb::parseTheme(*text, {.path = path, .read = wb::readFileBytes});
    for (const wb::ThemeDiagnostic& d : r.diagnostics) MESSAGE(d.format());
    CHECK(r.diagnostics.empty());
    REQUIRE(r.ok());
    std::string first = tokenDifference(r.theme->tokens(), expected.tokens());
    if (!first.empty()) ++mismatches;
    for (const Triple& t : kTriples) {
        for (int mask = 0; mask < 32; ++mask) {
            const auto state = static_cast<std::uint8_t>(mask);
            const wb::Style got = r.theme->resolve(t.type, t.tag, state, t.part);
            const wb::Style want = expected.resolve(t.type, t.tag, state, t.part);
            if (got == want) continue;
            ++mismatches;
            if (first.empty())
                first = std::string(t.type) + (*t.tag ? std::string(".") + t.tag : "") +
                        (*t.part ? std::string("::") + t.part : "") + " state " + std::to_string(mask) +
                        ": " + firstDifference(got, want);
        }
    }
    return first;
}

}  // namespace

TEST_CASE("the example theme files reproduce the built-in themes") {
    struct Case { const char* file; wb::ThemeTokens tokens; };
    for (const Case& c : {Case{"dark.wbtheme", wb::themes::darkTokens()},
                          Case{"light.wbtheme", wb::themes::lightTokens()}}) {
        const std::string file = c.file;
        CAPTURE(file);
        int mismatches = 0;
        const std::string first = compareExample(c.file, *expectedTheme(c.tokens), mismatches);
        INFO("first mismatch in ", file, ": ", first);
        CHECK(mismatches == 0);
    }
}

TEST_CASE("the golden comparison names the triple, state and field of a mismatch") {
    wb::Style a, b;
    b.padding = wb::Insets{1, 2, 3, 4};
    CHECK(firstDifference(a, b) == "padding: got {0 0 0 0}, want {1 2 3 4}");
    b = a;
    b.border = wb::Color{1, 2, 3, 4};
    CHECK(firstDifference(a, b) == "border: got #00000000, want #01020304");
    CHECK(firstDifference(a, a).empty());
}
