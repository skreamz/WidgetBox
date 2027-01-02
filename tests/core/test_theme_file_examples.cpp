#include <doctest/doctest.h>

#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>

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
                       C{"danger", g.danger, w.danger}, C{"success", g.success, w.success},
                       C{"warning", g.warning, w.warning}, C{"scrim", g.scrim, w.scrim}})
        if (c.a != c.b) return std::string("palette ") + c.name + ": got " + hex(c.a) + ", want " + hex(c.b);
    struct F { const char* name; float a, b; };
    for (const F& f : {F{"radius-sm", got.radiusSm, want.radiusSm}, F{"radius-md", got.radiusMd, want.radiusMd},
                       F{"radius-lg", got.radiusLg, want.radiusLg},
                       F{"spacing-unit", got.spacingUnit, want.spacingUnit},
                       F{"border-width", got.borderWidth, want.borderWidth},
                       F{"font-size", got.fontSize, want.fontSize},
                       F{"transition", got.transitionSeconds, want.transitionSeconds},
                       F{"control-pad-x", got.controlPadX, want.controlPadX},
                       F{"control-pad-y", got.controlPadY, want.controlPadY},
                       F{"item-pad-x", got.itemPadX, want.itemPadX},
                       F{"item-pad-y", got.itemPadY, want.itemPadY},
                       F{"panel-pad", got.panelPad, want.panelPad}})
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

using Triple = std::tuple<std::string, std::string, std::string>;  // type, tag, part
using Triples = std::set<Triple>;

std::string describe(const Triple& t) {
    const auto& [type, tag, part] = t;
    return type + (tag.empty() ? "" : "." + tag) + (part.empty() ? "" : "::" + part);
}

// Every (type, tag, part) a built-in rule styles, written out by hand. The test checks it
// against the rules themselves (builtinTriples), so a new built-in rule fails the test until it
// is added here, and to widgets.wbtheme, on purpose.
const Triples kBuiltinTriples = {
    {"Button", "", ""}, {"Button", "primary", ""}, {"Button", "danger", ""},
    {"TouchButton", "", ""},
    {"BindingButton", "", ""}, {"KeyBindingButton", "", ""},
    {"Panel", "", ""}, {"Panel", "frame", ""},
    {"Label", "", ""}, {"DragLabel", "", ""}, {"Label", "file-error", ""}, {"Label", "dialog-error", ""},
    {"Checkbox", "", ""}, {"Checkbox", "", "indicator"}, {"Checkbox", "", "mixed"},
    {"Radio", "", ""}, {"Radio", "", "indicator"},
    {"Switch", "", ""}, {"Switch", "", "track"}, {"Switch", "", "thumb"},
    {"Calendar", "", ""}, {"Calendar", "", "header"}, {"Calendar", "", "weekday"},
    {"Calendar", "", "day"}, {"Calendar", "", "today"}, {"Calendar", "", "outside"},
    {"CalendarButton", "", ""},
    {"DateField", "", ""}, {"DateFieldButton", "", ""},
    {"TimeField", "", ""}, {"TimeField", "", "segment"}, {"TimeField", "", "placeholder"},
    {"Slider", "", "track"}, {"Slider", "", "fill"}, {"Slider", "", "thumb"},
    {"ProgressBar", "", ""}, {"ProgressBar", "", "fill"},
    {"ValueBar", "", ""}, {"ValueBar", "", "fill"}, {"ValueBar", "", "lag"}, {"ValueBar", "", "gain"},
    {"ScrollArea", "", "thumb"}, {"ListView", "", "thumb"}, {"TreeView", "", "thumb"}, {"GridView", "", "thumb"},
    {"TableBody", "", "thumb"}, {"ScrollArea", "", ""}, {"ScreenStack", "", ""},
    {"ScrollArea", "", "refresh"}, {"ListView", "", "refresh"}, {"TreeView", "", "refresh"},
    {"GridView", "", "refresh"}, {"TableBody", "", "refresh"}, {"TextEdit", "", "refresh"},
    {"Dropdown", "", ""}, {"Dropdown", "", "arrow"}, {"Dropdown", "", "placeholder"},
    {"TextField", "", ""}, {"TextField", "", "selection"}, {"TextField", "", "placeholder"},
    {"TextField", "item-editor", ""},
    {"NumberField", "", ""}, {"NumberField", "", "selection"}, {"NumberField", "", "placeholder"},
    {"NumberField", "", "prefix"}, {"NumberField", "", "suffix"}, {"NumberField", "", "fill"},
    {"ComboBox", "", ""}, {"ComboBox", "", "selection"}, {"ComboBox", "", "placeholder"},
    {"ComboBox", "", "arrow"}, {"ComboList", "", ""},
    {"TextEdit", "", ""}, {"TextEdit", "", "thumb"}, {"TextEdit", "", "selection"},
    {"TextEdit", "", "placeholder"}, {"TextEdit", "", "current-line"}, {"TextEdit", "", "find-match"},
    {"TextEdit", "", "find-current"}, {"TextFindBar", "", ""}, {"FindToggle", "", ""}, {"Label", "find-error", ""},
    {"TextDecoration", "error", ""}, {"TextDecoration", "warning", ""}, {"TextDecoration", "info", ""},
    {"TextDecoration", "hint", ""}, {"TextDecoration", "highlight", ""}, {"TextDecoration", "box", ""},
    {"TextDecoration", "snippet", ""},
    {"TextEdit", "", "gutter"}, {"TextEdit", "", "line-number"}, {"TextEdit", "", "line-number-current"},
    {"TextEdit", "", "fold-marker"}, {"TextEdit", "", "fold"}, {"TextEdit", "", "direction-mark"},
    {"GutterMarker", "error", ""}, {"GutterMarker", "warning", ""}, {"GutterMarker", "info", ""},
    {"GutterMarker", "breakpoint", ""},
    {"Popup", "", ""}, {"DropdownItem", "", ""}, {"Tooltip", "", ""}, {"Label", "tooltip-text", ""},
    {"Separator", "", ""},
    {"Menu", "", ""}, {"MenuItem", "", ""}, {"MenuItem", "", "check"}, {"MenuItem", "", "shortcut"},
    {"MenuItem", "", "arrow"}, {"MenuBar", "", ""}, {"MenuBarItem", "", ""},
    {"SelectionHandle", "", ""}, {"EditBar", "", ""}, {"EditBar", "", "item"}, {"EditBar", "", "separator"},
    {"Toolbar", "", ""}, {"ToolButton", "", ""}, {"ToolbarOverflow", "", ""}, {"Splitter", "", "handle"},
    {"Dialog", "", ""}, {"Dialog", "", "card"}, {"Dialog", "", "title"}, {"Dialog", "", "grip"},
    {"Toast", "", ""}, {"Toast", "", "accent"}, {"Toast", "", "close"}, {"Toast", "success", "accent"},
    {"Toast", "warning", "accent"}, {"Toast", "error", "accent"},
    {"ListView", "", ""}, {"ListRow", "", ""}, {"ListRow", "inactive", ""},
    {"TreeView", "", ""}, {"TreeRow", "", ""}, {"TreeRow", "inactive", ""}, {"TreeRow", "", "branch"},
    {"TableHeader", "", ""}, {"TableHeader", "", "section"}, {"TableHeader", "", "sortArrow"},
    {"TableBody", "", ""}, {"TableRow", "", ""}, {"TableRow", "inactive", ""},
    {"GridView", "", ""}, {"GridView", "", "marquee"}, {"GridCell", "", ""}, {"GridCell", "inactive", ""},
    {"DragPreview", "", ""}, {"DragPreview", "refused", ""}, {"DragPreview", "window", ""},
    {"ListView", "", "dropIndicator"}, {"TreeView", "", "dropIndicator"}, {"GridView", "", "dropIndicator"},
    {"TableBody", "", "dropIndicator"},
    {"TabBar", "", ""}, {"TabBar", "", "tab"}, {"TabBar", "", "close"}, {"TabBar", "", "indicator"},
    {"TabBar", "active", "indicator"}, {"TabBar", "", "overflow"}, {"TabBar", "", "insert"},
    {"TabView", "", ""},
    {"DockArea", "", ""}, {"DockSpace", "", ""}, {"DockStack", "", ""}, {"DockStack", "", "empty"}, {"DockPanel", "", ""},
    {"DockFrame", "", ""},
    {"DockDropOverlay", "", "preview"}, {"DockDropOverlay", "", "marker"}, {"DockDropOverlay", "", "markerHot"},
    {"ColorPicker", "", "preview"}, {"ColorPicker", "", "checker"},
    {"ColorArea", "", ""}, {"ColorArea", "", "marker"},
    {"ColorStrip", "", ""}, {"ColorStrip", "", "thumb"}, {"ColorStrip", "", "checker"},
    {"ColorButton", "", ""}, {"ColorButton", "", "swatch"}, {"ColorButton", "", "checker"},
    {"PropertyGrid", "", ""}, {"PropertyCategory", "", ""}, {"PropertyCategory", "", "arrow"},
    {"PropertyRow", "", ""}, {"PropertyRow", "", "arrow"}, {"PropertyRow", "", "grip"},
    {"PropertyRow", "", "insert"}, {"PropertyRow", "drop", ""}, {"Label", "property-error", ""},
    {"Label", "property-note", ""}, {"WorldAnchorLayer", "", "arrow"}, {"TransientLayer", "", ""},
    {"Minimap", "", ""}, {"Minimap", "", "player"}, {"Minimap", "", "marker"},
    {"Compass", "", ""}, {"Compass", "", "tick"}, {"Compass", "", "label"}, {"Compass", "", "center"},
    {"Compass", "", "marker"},
    {"Crosshair", "", ""}, {"Crosshair", "", "hit"}, {"Crosshair", "", "outline"},
    {"TextSpan", "keyword", ""}, {"TextSpan", "type", ""}, {"TextSpan", "builtin", ""},
    {"TextSpan", "constant", ""}, {"TextSpan", "function", ""}, {"TextSpan", "number", ""},
    {"TextSpan", "string", ""}, {"TextSpan", "escape", ""}, {"TextSpan", "comment", ""},
    {"TextSpan", "preprocessor", ""}, {"TextSpan", "decorator", ""},
    {"TextEdit", "code", ""}, {"Label", "code-hover-code", ""},
    {"Label", "active-parameter", ""}, {"Label", "code-signature-doc", ""},
};

// Checked besides the built-in triples: the example's two Label rules, an unknown tag and an
// unknown type (which catch a stray tag or '*' rule in the file).
const Triples kExtraTriples = {
    {"Label", "muted", ""}, {"Label", "heading", ""}, {"Button", "other", ""}, {"Other", "", ""},
};

// The (type, tag, part) of every rule in the built-in dark and light themes.
Triples builtinTriples() {
    Triples out;
    for (const wb::ThemeTokens& k : {wb::themes::darkTokens(), wb::themes::lightTokens()})
        for (const wb::Selector& sel : wb::themes::fromTokens(k)->selectors())
            out.insert({sel.type, sel.tag, sel.part});
    return out;
}

// What the golden comparison walks: the triples derived from the built-in rules plus the extras.
Triples comparedTriples() {
    Triples out = builtinTriples();
    out.insert(kExtraTriples.begin(), kExtraTriples.end());
    return out;
}

// The built-in theme from `tokens` plus the example's two Label rules (as main.cpp used to add
// them in C++).
std::shared_ptr<wb::Theme> expectedTheme(const wb::ThemeTokens& tokens) {
    auto t = wb::themes::fromTokens(tokens);
    t->rule({"Label", "muted"}, {.foreground = t->tokens().palette.textMuted});
    t->rule({"Label", "heading"}, {.fontSize = 18});
    return t;
}

std::string themesDir() { return std::string(WB_EXAMPLES_DIR) + "/theme_switcher/themes/"; }

// Parses `text` (named `path`, imports read from disk) and returns the first difference from
// `expected` as "<triple> state <mask>: <field>: got .., want ..", or a token difference; empty
// if none. Also counts the differing (triple, state) pairs.
std::string compareTheme(const std::string& text, const std::string& path, const wb::Theme& expected,
                         int& mismatches) {
    const wb::ThemeParseResult r = wb::parseTheme(text, {.path = path, .read = [](const std::string& p) { return wb::readFileBytes(p); }});
    for (const wb::ThemeDiagnostic& d : r.diagnostics) MESSAGE(d.format());
    CHECK(r.diagnostics.empty());
    REQUIRE(r.ok());
    std::string first = tokenDifference(r.theme->tokens(), expected.tokens());
    if (!first.empty()) ++mismatches;
    for (const Triple& t : comparedTriples()) {
        const auto& [type, tag, part] = t;
        for (int mask = 0; mask <= wb::WidgetStates::kAllBits; ++mask) {
            const wb::WidgetStates state{static_cast<std::uint8_t>(mask)};
            const wb::Style got = r.theme->resolve(type, tag, state, part);
            const wb::Style want = expected.resolve(type, tag, state, part);
            if (got == want) continue;
            ++mismatches;
            if (first.empty())
                first = describe(t) + " state " + std::to_string(mask) + ": " + firstDifference(got, want);
        }
    }
    return first;
}

}  // namespace

TEST_CASE("the example theme files reproduce the built-in themes") {
    struct Case { const char* file; wb::ThemeTokens tokens; };
    for (const Case& c : {Case{"dark.wbtheme", wb::themes::darkTokens()},
                          Case{"light.wbtheme", wb::themes::lightTokens()},
                          Case{"editor_dark.wbtheme", wb::themes::editorDarkTokens()},
                          Case{"editor_light.wbtheme", wb::themes::editorLightTokens()}}) {
        const std::string file = c.file;
        CAPTURE(file);
        const std::string path = themesDir() + file;
        const std::optional<std::string> text = wb::readFileBytes(path);
        REQUIRE_MESSAGE(text.has_value(), "cannot read " << path);
        int mismatches = 0;
        const std::string first = compareTheme(*text, path, *expectedTheme(c.tokens), mismatches);
        INFO("first mismatch in ", file, ": ", first);
        CHECK(mismatches == 0);
    }
}

TEST_CASE("the golden triples are every triple the built-in rules style") {
    const Triples derived = builtinTriples();
    std::string missing, unexpected;
    for (const Triple& t : derived)
        if (!kBuiltinTriples.contains(t)) missing += " " + describe(t);
    for (const Triple& t : kBuiltinTriples)
        if (!derived.contains(t)) unexpected += " " + describe(t);
    INFO("built-in rules not in kBuiltinTriples (add them here and to widgets.wbtheme):", missing);
    INFO("kBuiltinTriples entries no built-in rule styles:", unexpected);
    CHECK(derived == kBuiltinTriples);
}

// dark and light share many token values (radius-sm 4, border-width 1, font-size 14, ...), so a
// rule that wrote a literal where the built-in uses a token, or the reverse, could still pass
// them. Here every token differs from both; spacing-unit stays 4 because Panel's padding 12 is a
// deliberate literal (spacingUnit * 3).
TEST_CASE("widgets.wbtheme follows every token like the built-in rules") {
    wb::ThemeTokens k;
    k.palette = {.background = wb::Color::fromHex(0x101112FF),
                 .surface = wb::Color::fromHex(0x202122FF),
                 .surfaceRaised = wb::Color::fromHex(0x303132FF),
                 .primary = wb::Color::fromHex(0xA01020FF),
                 .onPrimary = wb::Color::fromHex(0xF0F0E0FF),
                 .text = wb::Color::fromHex(0xD0D1D2FF),
                 .textMuted = wb::Color::fromHex(0x808182FF),
                 .border = wb::Color::fromHex(0x404142FF),
                 .focusRing = wb::Color::fromHex(0x50A060FF),
                 .danger = wb::Color::fromHex(0xC03030FF),
                 .success = wb::Color::fromHex(0x30C040FF),
                 .warning = wb::Color::fromHex(0xC0A020FF),
                 .scrim = wb::Color::fromHex(0x0A0B0C70)};
    k.radiusSm = 3; k.radiusMd = 7; k.radiusLg = 11;
    k.spacingUnit = 5; k.borderWidth = 2; k.fontSize = 15; k.fontFamily = "Test Sans";
    k.elevation1 = {{1, 2}, 5, wb::Color::fromHex(0x01020340)};
    k.elevation2 = {{2, 6}, 14, wb::Color::fromHex(0x04050650)};
    k.transitionSeconds = 0.2f;
    k.controlPadX = 9; k.controlPadY = 4; k.itemPadX = 7; k.itemPadY = 3; k.panelPad = 10;
    k.isLight = false;
    const std::string text = R"(@tokens {
  background: #101112; surface: #202122; surface-raised: #303132; primary: #A01020;
  on-primary: #F0F0E0; text: #D0D1D2; text-muted: #808182; border: #404142;
  focus-ring: #50A060; danger: #C03030;
  success: #30C040; warning: #C0A020; scrim: #0A0B0C70;
  control-pad-x: 9; control-pad-y: 4; item-pad-x: 7; item-pad-y: 3; panel-pad: 10;
  radius-sm: 3; radius-md: 7; radius-lg: 11; spacing-unit: 5; border-width: 2; font-size: 15;
  font-family: "Test Sans"; elevation-1: 1 2 5 #01020340; elevation-2: 2 6 14 #04050650;
  transition: 0.2; light: false;
  hover-tint: white; hover-amount: 6%; press-tint: white; press-amount: 12%;
  syntax-keyword: #569CD6; syntax-type: #4EC9B0; syntax-builtin: #DCDCAA; syntax-constant: #569CD6;
  syntax-function: #DCDCAA; syntax-number: #B5CEA8; syntax-string: #CE9178; syntax-escape: #D7BA7D;
  syntax-comment: #6A9955; syntax-preprocessor: #C586C0; syntax-decorator: #DCDCAA;
}
@import "widgets.wbtheme";
)";
    int mismatches = 0;
    const std::string first = compareTheme(text, themesDir() + "distinct.wbtheme", *expectedTheme(k), mismatches);
    INFO("first mismatch: ", first);
    CHECK(mismatches == 0);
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
