#include <doctest/doctest.h>

#include <clocale>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "widgetbox/theme.hpp"
#include "widgetbox/theme_file.hpp"
#include "widgetbox/widget.hpp"

namespace {

constexpr wb::Color kWhite{255, 255, 255, 255};
constexpr wb::Color kBlack{0, 0, 0, 255};

// A reader over an in-memory file map that records every path it was asked for.
struct MapReader {
    std::map<std::string, std::string> files;
    std::shared_ptr<std::vector<std::string>> asked = std::make_shared<std::vector<std::string>>();
    wb::FileReader reader() const {
        return [map = files, paths = asked](const std::string& path) -> std::optional<std::string> {
            paths->push_back(path);
            auto it = map.find(path);
            if (it == map.end()) return std::nullopt;
            return it->second;
        };
    }
};

wb::ThemeParseResult parseOk(std::string_view src, const wb::ThemeParseOptions& opts = {}) {
    auto r = wb::parseTheme(src, opts);
    for (const auto& d : r.diagnostics) MESSAGE(d.format());
    REQUIRE(r.ok());
    REQUIRE(r.theme);
    return r;
}

int errorCount(const wb::ThemeParseResult& r) {
    int n = 0;
    for (const auto& d : r.diagnostics) n += d.severity == wb::ThemeDiagnostic::Severity::Error;
    return n;
}

bool hasErrorContaining(const wb::ThemeParseResult& r, std::string_view text) {
    for (const auto& d : r.diagnostics)
        if (d.severity == wb::ThemeDiagnostic::Severity::Error &&
            d.message.find(text) != std::string::npos)
            return true;
    return false;
}

// Every state mask, compared field by field through Style's operator==.
void checkSameStyles(const wb::Theme& a, const wb::Theme& b, std::string_view type,
                     std::string_view tag = {}, std::string_view part = {}) {
    for (int s = 0; s < 32; ++s) {
        INFO(type, " ", tag, " ", part, " state ", s);
        CHECK(a.resolve(type, tag, wb::WidgetStates{static_cast<std::uint8_t>(s)}, part) ==
              b.resolve(type, tag, wb::WidgetStates{static_cast<std::uint8_t>(s)}, part));
    }
}

}  // namespace

TEST_CASE("selectors, tags, parts and states map onto Selector") {
    auto r = parseOk(R"(
        Button.danger:hover:focus { radius: 7 }
        Checkbox::indicator:checked { radius: 2 }
        * { font-size: 13 }
        .muted { color: #888 }
    )");
    const wb::Theme& t = *r.theme;
    CHECK(t.resolve("Button", "danger", wb::WidgetState::Hovered | wb::WidgetState::Focused).radius == 7.f);
    CHECK(t.resolve("Button", "danger", wb::WidgetState::Hovered).radius == 0.f);
    CHECK(t.resolve("Button", "", wb::WidgetState::Hovered | wb::WidgetState::Focused).radius == 0.f);
    CHECK(t.resolve("Checkbox", "", wb::WidgetState::Checked, "indicator").radius == 2.f);
    CHECK(t.resolve("Checkbox", "", wb::WidgetState::Checked).radius == 0.f);
    CHECK(t.resolve("Checkbox", "", {}, "indicator").radius == 0.f);
    CHECK(t.resolve("Anything", "", {}).fontSize == 13.f);
    CHECK(t.resolve("Label", "muted", {}).foreground == wb::Color{0x88, 0x88, 0x88, 0xFF});
    CHECK(t.resolve("Button", "muted", {}).foreground == wb::Color{0x88, 0x88, 0x88, 0xFF});
    CHECK(t.resolve("Label", "", {}).foreground != wb::Color{0x88, 0x88, 0x88, 0xFF});
}

TEST_CASE("a selector list applies the block to each selector") {
    auto r = parseOk("Checkbox, Radio::indicator:pressed, .x { radius: 3 }");
    CHECK(r.theme->resolve("Checkbox", "", {}).radius == 3.f);
    CHECK(r.theme->resolve("Radio", "", wb::WidgetState::Pressed, "indicator").radius == 3.f);
    CHECK(r.theme->resolve("Label", "x", {}).radius == 3.f);
    CHECK(r.theme->resolve("Radio", "", {}).radius == 0.f);
}

TEST_CASE("selector errors: unknown state, part after a state, descendant selectors") {
    CHECK(hasErrorContaining(wb::parseTheme("Button:hovered { radius: 1 }"), "unknown state"));
    CHECK(errorCount(wb::parseTheme("Button:hover::indicator { radius: 1 }")) == 1);
    CHECK(errorCount(wb::parseTheme("Panel Button { radius: 1 }")) == 1);
    CHECK(errorCount(wb::parseTheme(":hover { radius: 1 }")) == 1);
    CHECK(errorCount(wb::parseTheme("A.b.c { radius: 1 }")) == 1);
}

TEST_CASE("colours in every form") {
    auto r = parseOk(R"(
        A { background: #abc; color: #abcd; border-color: #aabbcc }
        B { background: #aabbccdd; color: white; border-color: black }
        C { background: transparent; color: #AbCdEf }
    )");
    const wb::Theme& t = *r.theme;
    CHECK(t.resolve("A", "", {}).background == wb::Color{0xAA, 0xBB, 0xCC, 0xFF});
    CHECK(t.resolve("A", "", {}).foreground == wb::Color{0xAA, 0xBB, 0xCC, 0xDD});
    CHECK(t.resolve("A", "", {}).border == wb::Color{0xAA, 0xBB, 0xCC, 0xFF});
    CHECK(t.resolve("B", "", {}).background == wb::Color{0xAA, 0xBB, 0xCC, 0xDD});
    CHECK(t.resolve("B", "", {}).foreground == kWhite);
    CHECK(t.resolve("B", "", {}).border == kBlack);
    CHECK(t.resolve("C", "", {}).background == wb::Color{0, 0, 0, 0});
    CHECK(t.resolve("C", "", {}).foreground == wb::Color{0xAB, 0xCD, 0xEF, 0xFF});

    CHECK(errorCount(wb::parseTheme("A { color: #abcde }")) == 1);
    CHECK(errorCount(wb::parseTheme("A { color: #ggg }")) == 1);
    CHECK(errorCount(wb::parseTheme("A { color: 5 }")) == 1);
}

TEST_CASE("relative and absolute mix") {
    auto r = parseOk(R"(
        Button { background: #102030 }
        Button:hover { background: mix(white, 6%) }
        Button:pressed { color: mix(black, 12%); border-color: mix(#FFFFFF, 4%) }
        A { background: mix(#000000, #FFFFFF, 50%) }
        B { background: mix(#000000, #FFFFFF, 70%) }
    )");
    wb::Theme expected(r.theme->tokens());
    expected.rule({"Button"}, {.background = wb::Color{0x10, 0x20, 0x30, 0xFF}});
    expected.rule({"Button", "", wb::WidgetState::Hovered}, {.backgroundMix = wb::ColorMix{kWhite, 0.06f}});
    expected.rule({"Button", "", wb::WidgetState::Pressed}, {.foregroundMix = wb::ColorMix{kBlack, 0.12f},
                                                .borderMix = wb::ColorMix{kWhite, 0.04f}});
    checkSameStyles(*r.theme, expected, "Button");
    CHECK(r.theme->resolve("A", "", {}).background == wb::Color{128, 128, 128, 255});
    // 0.7f * 255 is 178.5 in float, so 70% is exactly the literal 0.7f.
    CHECK(r.theme->resolve("B", "", {}).background == wb::Color{179, 179, 179, 255});

    // A relative mix is not a colour: not in @tokens, not inside alpha().
    CHECK(hasErrorContaining(wb::parseTheme("@tokens { x: mix(white, 5%); }"), "relative"));
    CHECK(errorCount(wb::parseTheme("A { color: alpha(mix(white, 5%), 50%) }")) == 1);
    CHECK(errorCount(wb::parseTheme("A { color: mix(white, 5) }")) == 1);
    CHECK(errorCount(wb::parseTheme("A { color: blend(white, 5%) }")) == 1);
}

TEST_CASE("alpha replaces a token colour's alpha") {
    auto r = parseOk(R"(
        @tokens {
            text-muted: #9AA0ABFF;
            faint: alpha($text-muted, 20%);
            sel: alpha(#4C8DFF, 40%);
        }
        A { background: alpha($text-muted, 50%) }
        B { background: alpha($text-muted, 70%) }
        C { background: alpha($text-muted, 20%); color: $faint; border-color: $sel }
        D { background: alpha(mix(#000000, #FFFFFF, 50%), 0%) }
    )");
    const wb::Theme& t = *r.theme;
    CHECK(t.tokens().palette.textMuted == wb::Color{0x9A, 0xA0, 0xAB, 0xFF});
    CHECK(t.resolve("A", "", {}).background == wb::Color{0x9A, 0xA0, 0xAB, 0x80});
    CHECK(t.resolve("B", "", {}).background == wb::Color{0x9A, 0xA0, 0xAB, 0xB3});
    CHECK(t.resolve("C", "", {}).background == wb::Color{0x9A, 0xA0, 0xAB, 0x33});
    CHECK(t.resolve("C", "", {}).foreground == wb::Color{0x9A, 0xA0, 0xAB, 0x33});
    CHECK(t.resolve("C", "", {}).border == wb::Color{0x4C, 0x8D, 0xFF, 0x66});
    CHECK(t.resolve("D", "", {}).background == wb::Color{128, 128, 128, 0});
}

TEST_CASE("padding takes one, two or four values in CSS order") {
    auto r = parseOk(R"(
        A { padding: 1 2 3 4 }
        B { padding: 6 12 }
        C { padding: 5 }
        D { padding: 2 0; }
    )");
    CHECK(r.theme->resolve("A", "", {}).padding == wb::Insets{4, 1, 2, 3});
    CHECK(r.theme->resolve("B", "", {}).padding == wb::Insets{12, 6, 12, 6});
    CHECK(r.theme->resolve("C", "", {}).padding == wb::Insets::all(5));
    CHECK(r.theme->resolve("D", "", {}).padding == wb::Insets{0, 2, 0, 2});
    CHECK(hasErrorContaining(wb::parseTheme("A { padding: 1 2 3 }"), "1, 2 or 4"));
    CHECK(errorCount(wb::parseTheme("A { padding: 1 2 3 4 5 }")) == 1);
}

TEST_CASE("numbers convert exactly like the C++ float literals") {
    auto r = parseOk(R"(
        A { transition: 0.12; radius: 1.5; border-width: -2; font-size: 007.250 }
        B { transition: 0.1; radius: 123456.7; border-width: 0.3333333 }
        C { transition: 16777216; radius: 0.000001 }
    )");
    const wb::Theme& t = *r.theme;
    CHECK(t.resolve("A", "", {}).transitionSeconds == 0.12f);
    CHECK(t.resolve("A", "", {}).radius == 1.5f);
    CHECK(t.resolve("A", "", {}).borderWidth == -2.f);
    CHECK(t.resolve("A", "", {}).fontSize == 7.25f);
    CHECK(t.resolve("B", "", {}).transitionSeconds == 0.1f);
    CHECK(t.resolve("B", "", {}).radius == 123456.7f);
    CHECK(t.resolve("B", "", {}).borderWidth == 0.3333333f);
    CHECK(t.resolve("C", "", {}).transitionSeconds == 16777216.f);
    CHECK(t.resolve("C", "", {}).radius == 0.000001f);
}

TEST_CASE("tokens: known names set ThemeTokens, custom names are variables, references resolve") {
    auto r = parseOk(R"(
        @tokens {
            primary: #FF0000;
            accent: $primary;
            pad: 5;
            radius-md: 9;
            font-family: "Inter Display";
            elevation-1: 0 2 4 #00000080;
            light: true;
            transition: 0.25;
            soft: $elevation-1;
        }
        Button { background: $accent; padding: $pad; radius: $radius-md; shadow: $soft }
    )");
    const wb::Theme& t = *r.theme;
    CHECK(t.tokens().palette.primary == wb::Color{255, 0, 0, 255});
    CHECK(t.tokens().radiusMd == 9.f);
    CHECK(t.tokens().fontFamily == "Inter Display");
    CHECK(t.tokens().elevation1 == wb::Shadow{{0, 2}, 4, wb::Color{0, 0, 0, 0x80}});
    CHECK(t.tokens().isLight);
    CHECK(t.tokens().transitionSeconds == 0.25f);
    // Untouched known tokens keep the dark defaults.
    CHECK(t.tokens().palette.surface == wb::themes::darkTokens().palette.surface);
    wb::Style s = t.resolve("Button", "", {});
    CHECK(s.background == wb::Color{255, 0, 0, 255});
    CHECK(s.padding == wb::Insets::all(5));
    CHECK(s.radius == 9.f);
    CHECK(s.shadow == wb::Shadow{{0, 2}, 4, wb::Color{0, 0, 0, 0x80}});
    CHECK(s.fontFamily == "Inter Display");

    CHECK(hasErrorContaining(wb::parseTheme("A { color: $nope }"), "unknown token"));
    CHECK(hasErrorContaining(wb::parseTheme("A { color: $later } @tokens { later: #fff; }"),
                             "unknown token"));
    CHECK(errorCount(wb::parseTheme("@tokens { primary: 5; }")) == 1);
    CHECK(errorCount(wb::parseTheme("@tokens { radius-sm: #fff; }")) == 1);
    CHECK(errorCount(wb::parseTheme("@tokens { light: maybe; }")) == 1);
    CHECK(errorCount(wb::parseTheme("@tokens { pad: 5; } A { color: $pad }")) == 1);
    CHECK(errorCount(wb::parseTheme("@tokens { white: #fff; }")) == 1);
}

TEST_CASE("a reference is accepted wherever a literal of its type is, function arguments included") {
    auto r = parseOk(R"(
        @tokens { t: white; a: 12%; base: #000000; half: 50%; }
        B { background: #000000 }
        B:pressed { background: mix($t, $a) }
        C { background: mix($base, $t, $half); color: alpha($t, $half) }
    )");
    wb::Theme expected(r.theme->tokens());
    expected.rule({"B"}, {.background = kBlack});
    expected.rule({"B", "", wb::WidgetState::Pressed}, {.backgroundMix = wb::ColorMix{kWhite, 0.12f}});
    checkSameStyles(*r.theme, expected, "B");
    CHECK(r.theme->resolve("C", "", {}).background == wb::Color{128, 128, 128, 255});
    CHECK(r.theme->resolve("C", "", {}).foreground == wb::Color{255, 255, 255, 128});
    CHECK(errorCount(wb::parseTheme("@tokens { a: 12; } B { background: mix(white, $a) }")) == 1);
}

TEST_CASE("tokens share one scope in inlined text order across imports") {
    MapReader m;
    m.files["child.wbtheme"] = "@tokens { y: alpha($x, 50%); } A { background: $x; color: $y }";
    m.files["late.wbtheme"] = "B { background: $z }";
    auto r = parseOk("@tokens { x: #102030; } @import \"child.wbtheme\"; C { border-color: $y }",
                     {.path = "main.wbtheme", .read = m.reader()});
    CHECK(r.theme->resolve("A", "", {}).background == wb::Color{0x10, 0x20, 0x30, 0xFF});
    CHECK(r.theme->resolve("A", "", {}).foreground == wb::Color{0x10, 0x20, 0x30, 0x80});
    CHECK(r.theme->resolve("C", "", {}).border == wb::Color{0x10, 0x20, 0x30, 0x80});

    // A token defined after the @import is not visible inside it.
    auto bad = wb::parseTheme("@import \"late.wbtheme\"; @tokens { z: #fff; }",
                              {.path = "main.wbtheme", .read = m.reader()});
    REQUIRE(errorCount(bad) == 1);
    CHECK(bad.diagnostics[0].file == "late.wbtheme");
}

TEST_CASE("@base dark regenerates built-in rules from the final tokens") {
    auto r = parseOk("@base dark; @tokens { primary: #E0457B; }");
    CHECK(r.theme->resolve("Button", "primary", {}).background == wb::Color::fromHex(0xE0457BFF));
    CHECK(r.theme->resolve("Slider", "", {}, "fill").background == wb::Color::fromHex(0xE0457BFF));

    auto d = parseOk("@base dark;");
    checkSameStyles(*d.theme, *wb::themes::dark(), "Button", "danger");
    checkSameStyles(*d.theme, *wb::themes::dark(), "Checkbox", "", "indicator");
    auto l = parseOk("@base light; Label.heading { font-size: 18 }");
    CHECK(l.theme->tokens().isLight);
    checkSameStyles(*l.theme, *wb::themes::light(), "Button");
    checkSameStyles(*l.theme, *wb::themes::light(), "Dropdown");
    CHECK(l.theme->resolve("Label", "heading", {}).fontSize == 18.f);

    // No @base (or none): dark tokens and no built-in rules.
    for (const char* src : {"", "@base none;"}) {
        auto n = parseOk(src);
        CHECK(n.theme->tokens().palette.primary == wb::themes::darkTokens().palette.primary);
        CHECK(n.theme->resolve("Button", "", {}).background == wb::Color{0, 0, 0, 0});
    }
    CHECK(hasErrorContaining(wb::parseTheme("@base sepia;"), "@base"));
}

TEST_CASE("@base after another statement, or in an import, is an error") {
    CHECK(errorCount(wb::parseTheme("A { radius: 1 } @base dark;")) == 1);
    CHECK(errorCount(wb::parseTheme("@base dark; @base light;")) == 1);
    // Comments and whitespace are not statements.
    CHECK(parseOk("/* header */ // more\n  @base light;").theme->tokens().isLight);
    MapReader m;
    m.files["x.wbtheme"] = "@base dark;";
    auto r = wb::parseTheme("@import \"x.wbtheme\";", {.path = "main.wbtheme", .read = m.reader()});
    REQUIRE(errorCount(r) == 1);
    CHECK(r.diagnostics[0].file == "x.wbtheme");
    CHECK(r.diagnostics[0].line == 1);
    CHECK(r.diagnostics[0].column == 1);
}

TEST_CASE("@import inlines at its position, relative to the importing file") {
    MapReader m;
    m.files["a/parts/x.wbtheme"] = "Button { radius: 2; padding: 3 }";
    auto r = parseOk(R"(
        Button { radius: 1; font-size: 20 }
        @import "parts/x.wbtheme";
        Button { padding: 4 }
    )",
                     {.path = "a/main.wbtheme", .read = m.reader()});
    CHECK(*m.asked == std::vector<std::string>{"a/parts/x.wbtheme"});
    wb::Style s = r.theme->resolve("Button", "", {});
    CHECK(s.radius == 2.f);
    CHECK(s.fontSize == 20.f);
    CHECK(s.padding == wb::Insets::all(4));
    CHECK(r.files == std::vector<std::string>{"a/main.wbtheme", "a/parts/x.wbtheme"});

    // From memory the root is not a file.
    m.files["x.wbtheme"] = "A { radius: 1 }";
    auto mem = parseOk("@import \"x.wbtheme\";", {.read = m.reader()});
    CHECK(mem.files == std::vector<std::string>{"x.wbtheme"});

    // An import nested in an import is relative to its own file, and a diamond reads once.
    MapReader d;
    d.files["t/root.wbtheme"] = "";
    d.files["t/a/one.wbtheme"] = "@import \"../common.wbtheme\"; A { radius: 1 }";
    d.files["t/common.wbtheme"] = "B { radius: 2 }";
    d.files["t/two.wbtheme"] = "@import \"a/../common.wbtheme\";";
    auto dr = parseOk("@import \"a/one.wbtheme\"; @import \"two.wbtheme\";",
                      {.path = "t/root.wbtheme", .read = d.reader()});
    CHECK(dr.theme->resolve("B", "", {}).radius == 2.f);
    CHECK(dr.files == std::vector<std::string>{"t/root.wbtheme", "t/a/one.wbtheme",
                                               "t/common.wbtheme", "t/two.wbtheme"});
    CHECK(d.asked->size() == 3);
}

TEST_CASE("a missing import or a missing reader is an error at the @import") {
    MapReader m;
    auto r = wb::parseTheme("A { radius: 1 }\n  @import \"gone.wbtheme\";",
                            {.path = "main.wbtheme", .read = m.reader()});
    REQUIRE(errorCount(r) == 1);
    CHECK(r.diagnostics[0].file == "main.wbtheme");
    CHECK(r.diagnostics[0].line == 2);
    CHECK(r.diagnostics[0].column == 11);
    CHECK(r.files == std::vector<std::string>{"main.wbtheme", "gone.wbtheme"});
    CHECK(errorCount(wb::parseTheme("@import \"x.wbtheme\";")) == 1);
}

TEST_CASE("an import cycle is an error, not a hang") {
    MapReader m;
    m.files["a.wbtheme"] = "@import \"b.wbtheme\"; A { radius: 1 }";
    m.files["b.wbtheme"] = "@import \"a.wbtheme\";";
    auto r = wb::parseTheme(m.files["a.wbtheme"], {.path = "a.wbtheme", .read = m.reader()});
    CHECK_FALSE(r.ok());
    CHECK_FALSE(r.theme);
    CHECK(hasErrorContaining(r, "cycle"));
    CHECK(errorCount(r) == 1);

    // Self-import.
    m.files["s.wbtheme"] = "@import \"s.wbtheme\";";
    CHECK(hasErrorContaining(wb::parseTheme(m.files["s.wbtheme"], {.path = "s.wbtheme", .read = m.reader()}),
                             "cycle"));
}

TEST_CASE("adversarial imports: depth, spelling cycles and fan-out stay bounded") {
    // A respelled cycle ("y/../x") normalises to the same path: an import cycle.
    auto respell = [](const std::string&) -> std::optional<std::string> {
        return std::string("@import \"y/../x.wbtheme\";");
    };
    auto c = wb::parseTheme("@import \"x.wbtheme\";", {.path = "root.wbtheme", .read = respell});
    CHECK_FALSE(c.ok());
    CHECK(hasErrorContaining(c, "import cycle"));

    // A path that grows forever ("a/x", "a/a/x", ...) never repeats: the depth limit cuts it.
    auto grow = [](const std::string&) -> std::optional<std::string> {
        return std::string("@import \"a/x.wbtheme\";");
    };
    auto r = wb::parseTheme("@import \"x.wbtheme\";", {.path = "root.wbtheme", .read = grow});
    CHECK_FALSE(r.ok());
    CHECK(hasErrorContaining(r, "deeper than 16"));

    // A 17-deep chain of distinct files fails, a 16-deep one parses.
    auto chain = [](int depth) {
        return [depth](const std::string& path) -> std::optional<std::string> {
            int n = std::stoi(path.substr(1));
            if (n >= depth) return std::string("A { radius: 1 }");
            return "@import \"f" + std::to_string(n + 1) + "\";";
        };
    };
    CHECK(wb::parseTheme("@import \"f1\";", {.read = chain(16)}).ok());
    CHECK_FALSE(wb::parseTheme("@import \"f1\";", {.read = chain(17)}).ok());

    // Each file imports the next one ten times: inlining is capped, not exponential.
    auto fan = [](const std::string& path) -> std::optional<std::string> {
        int n = std::stoi(path.substr(1));
        std::string s;
        for (int i = 0; i < 10; ++i) s += "@import \"f" + std::to_string(n + 1) + "\";\n";
        return n < 12 ? s : std::string("A { radius: 1 }");
    };
    auto f = wb::parseTheme("@import \"f1\";", {.read = fan});
    CHECK_FALSE(f.ok());
    CHECK(hasErrorContaining(f, "too many imports"));
    CHECK(f.diagnostics.size() <= 51);
}

TEST_CASE("@font records family and path") {
    MapReader m;
    m.files["themes/sub/x.wbtheme"] = "@font \"Brand Bold\" \"fonts/brand-bold.ttf\";";
    auto r = parseOk(R"(
        @font "Brand" "fonts/brand.ttf";
        @import "sub/x.wbtheme";
        Label { font-family: "Brand" }
    )",
                     {.path = "themes/main.wbtheme", .read = m.reader()});
    REQUIRE(r.fonts.size() == 2);
    CHECK(r.fonts[0].family == "Brand");
    CHECK(r.fonts[0].path == "themes/fonts/brand.ttf");
    CHECK(r.fonts[1].family == "Brand Bold");
    CHECK(r.fonts[1].path == "themes/sub/fonts/brand-bold.ttf");
    // Where each @font names its file.
    CHECK(r.fonts[0].file == "themes/main.wbtheme");
    CHECK(r.fonts[0].line == 2);
    CHECK(r.fonts[0].column == 23);
    CHECK(r.fonts[1].file == "themes/sub/x.wbtheme");
    CHECK(r.fonts[1].line == 1);
    CHECK(r.fonts[1].column == 20);
    CHECK(r.theme->resolve("Label", "", {}).fontFamily == "Brand");
    CHECK(errorCount(wb::parseTheme("@font \"Brand\";")) == 1);
}

TEST_CASE("strings take the escapes backslash-quote and backslash-backslash") {
    auto r = parseOk(R"(A { font-family: "a \"b\" \\ c" })");
    CHECK(r.theme->resolve("A", "", {}).fontFamily == R"(a "b" \ c)");
    CHECK(hasErrorContaining(wb::parseTheme(R"(A { font-family: "a\n" })"), "escape"));
}

TEST_CASE("skin parses nine-slice with an image region") {
    std::vector<std::string> asked;
    wb::ImageResolver resolve = [&](const std::string& path) -> std::optional<wb::ResolvedImage> {
        asked.push_back(path);
        if (path == "skins/missing.png") return std::nullopt;
        return wb::ResolvedImage{wb::TextureId{7}, {64, 64}};
    };
    auto r = parseOk(R"(
        Button { skin: nine-slice(image("btn.png", 32, 0, 32, 32), 8) }
        Panel { skin: nine-slice(image("panel.png"), 1 2 3 4) }
        Panel.plain { skin: none }
    )",
                     {.path = "skins/main.wbtheme", .resolveImage = resolve});
    CHECK(asked == std::vector<std::string>{"skins/btn.png", "skins/panel.png"});
    CHECK(r.files == std::vector<std::string>{"skins/main.wbtheme", "skins/btn.png", "skins/panel.png"});
    auto skin = r.theme->resolve("Button", "", {}).skin;
    REQUIRE(skin);
    // resolve sanitises skins, which sets columns 0 to the frame count.
    wb::NineSlice want{wb::TextureId{7}, wb::Insets::all(8), {64, 64}, {32, 0, 32, 32}};
    wb::detail::sanitize(want);
    CHECK(*skin == want);
    auto panel = r.theme->resolve("Panel", "", {}).skin;
    REQUIRE(panel);
    CHECK(panel->slice == wb::Insets{4, 1, 2, 3});
    CHECK(panel->region == wb::Rect{});
    CHECK_FALSE(r.theme->resolve("Panel", "plain", {}).skin);

    auto none = wb::parseTheme("Button { skin: nine-slice(image(\"btn.png\"), 8) }");
    CHECK(hasErrorContaining(none, "resolver"));
    auto missing = wb::parseTheme("Button { skin: nine-slice(image(\"missing.png\"), 8) }",
                                  {.path = "skins/main.wbtheme", .resolveImage = resolve});
    CHECK(hasErrorContaining(missing, "skins/missing.png"));
    CHECK(missing.files == std::vector<std::string>{"skins/main.wbtheme", "skins/missing.png"});
    CHECK(errorCount(wb::parseTheme("A { skin: nine-slice(image(\"b.png\", 1, 2), 8) }",
                                    {.resolveImage = resolve})) == 1);
    CHECK(errorCount(wb::parseTheme("A { skin: nine-slice(image(\"b.png\"), 1 2 3) }",
                                    {.resolveImage = resolve})) == 1);
}

TEST_CASE("shadow, focus-ring and none") {
    auto r = parseOk(R"(
        A { shadow: 0 1 3 #00000059; focus-ring: 3 1 #FF0000 }
        A.flat { shadow: none; focus-ring: none }
        B { focus-ring: 2 -1.5 white }
    )");
    wb::Style a = r.theme->resolve("A", "", {});
    CHECK(a.shadow == wb::Shadow{{0, 1}, 3, wb::Color::fromHex(0x00000059)});
    CHECK(a.focusRing == wb::FocusRing{wb::Color{255, 0, 0, 255}, 3, 1});
    wb::Style flat = r.theme->resolve("A", "flat", {});
    CHECK_FALSE(flat.shadow);
    CHECK(flat.focusRing.color.a == 0);
    CHECK(r.theme->resolve("B", "", {}).focusRing == wb::FocusRing{kWhite, 2, -1.5f});
    CHECK(errorCount(wb::parseTheme("A { shadow: 0 1 #000 }")) == 1);
    CHECK(errorCount(wb::parseTheme("A { focus-ring: 3 #000 }")) == 1);
}

TEST_CASE("a later declaration of the same property wins") {
    auto r = parseOk(R"(
        A { shadow: none; shadow: 0 1 3 #000; background: mix(white, 5%); background: #102030 }
        B { background: #000000 }
        B:hover { background: #102030; background: mix(white, 50%) }
    )");
    CHECK(r.theme->resolve("A", "", {}).shadow);
    CHECK(r.theme->resolve("A", "", {}).background == wb::Color{0x10, 0x20, 0x30, 0xFF});
    CHECK(r.theme->resolve("B", "", wb::WidgetState::Hovered).background == wb::Color{128, 128, 128, 255});
}

TEST_CASE("an unknown property warns and the rest of the block applies") {
    auto r = wb::parseTheme("Button {\n  colour: red blue(1, 2);\n  radius: 5\n}");
    CHECK(r.ok());
    REQUIRE(r.theme);
    REQUIRE(r.diagnostics.size() == 1);
    CHECK(r.diagnostics[0].severity == wb::ThemeDiagnostic::Severity::Warning);
    CHECK(r.diagnostics[0].line == 2);
    CHECK(r.diagnostics[0].column == 3);
    CHECK(r.diagnostics[0].format() == "<memory>:2:3: warning: unknown property 'colour'");
    CHECK(r.theme->resolve("Button", "", {}).radius == 5.f);
}

TEST_CASE("errors carry file, line and column, and parsing continues to the next block") {
    auto r = wb::parseTheme("A { radius: ; }\nB { radius: 2 }\nC { radius: x }");
    REQUIRE(r.diagnostics.size() == 2);
    CHECK(r.diagnostics[0].severity == wb::ThemeDiagnostic::Severity::Error);
    CHECK(r.diagnostics[0].file == "<memory>");
    CHECK(r.diagnostics[0].line == 1);
    CHECK(r.diagnostics[0].column == 13);
    CHECK(r.diagnostics[0].format() == "<memory>:1:13: error: expected a number");
    // B parsed: had it been skipped, C would not have been reached and reported.
    CHECK(r.diagnostics[1].line == 3);
    CHECK(r.diagnostics[1].column == 13);

    // An error in a semicolon statement skips only that statement.
    auto s = wb::parseTheme("@base 5;\nB { radius: }");
    REQUIRE(s.diagnostics.size() == 2);
    CHECK(s.diagnostics[1].line == 2);
    // A missing closing brace is reported at the end.
    auto e = wb::parseTheme("A { radius: 1;\n");
    REQUIRE(e.diagnostics.size() == 1);
    CHECK(e.diagnostics[0].line == 2);
    CHECK(e.diagnostics[0].column == 1);
    CHECK(errorCount(wb::parseTheme("A { radius: 1 2 }")) == 1);
    CHECK(errorCount(wb::parseTheme("A { radius 1 }")) == 1);
    CHECK(errorCount(wb::parseTheme("} A { radius: 1 }")) == 1);
    CHECK(errorCount(wb::parseTheme("@media { A { radius: 1 } } B { radius: 1 }")) == 1);
    CHECK(errorCount(wb::parseTheme("A { radius: 12px }")) == 1);
}

TEST_CASE("a result with an error has no theme") {
    auto r = wb::parseTheme("A { radius: 1 }\nB { radius: oops }");
    CHECK_FALSE(r.ok());
    CHECK_FALSE(r.theme);
    auto w = wb::parseTheme("A { nope: 1 }");
    CHECK(w.ok());
    CHECK(w.theme);
}

TEST_CASE("a BOM, CRLF line endings and tabs parse") {
    auto r = parseOk("\xEF\xBB\xBF@base dark;\r\n\tButton {\r\n\t\tradius: 3;\r\n\t}\r\n");
    CHECK(r.theme->resolve("Button", "", {}).radius == 3.f);
    // Columns count bytes after the BOM: a tab is one column.
    auto e = wb::parseTheme("\xEF\xBB\xBF" "A {\r\n\tradius: x;\r\n}");
    REQUIRE(e.diagnostics.size() == 1);
    CHECK(e.diagnostics[0].line == 2);
    CHECK(e.diagnostics[0].column == 10);
    auto first = wb::parseTheme("\xEF\xBB\xBF" "@nope;");
    REQUIRE(first.diagnostics.size() == 1);
    CHECK(first.diagnostics[0].column == 1);
}

TEST_CASE("comments are skipped") {
    auto r = parseOk("/* a { */ A { /* x */ radius: /**/ 4; // trailing } \n } // end");
    CHECK(r.theme->resolve("A", "", {}).radius == 4.f);
}

TEST_CASE("numbers parse the same under a decimal-comma C locale") {
    struct Restore {
        ~Restore() { std::setlocale(LC_NUMERIC, "C"); }
    } restore;
    const char* loc = std::setlocale(LC_NUMERIC, "de_DE.UTF-8");
    if (!loc) loc = std::setlocale(LC_NUMERIC, "de_DE");
    if (!loc) {
        MESSAGE("no de_DE locale installed: the decimal-comma check was skipped");
        return;
    }
    REQUIRE(std::localeconv()->decimal_point[0] == ',');
    auto r = parseOk("A { radius: 1.5; transition: 0.12 } B { background: mix(#000000, #FFFFFF, 70%) }");
    CHECK(r.theme->resolve("A", "", {}).radius == 1.5f);
    CHECK(r.theme->resolve("A", "", {}).transitionSeconds == 0.12f);
    CHECK(r.theme->resolve("B", "", {}).background.r == 179);
}

TEST_CASE("malformed input gives diagnostics, never a crash or a hang") {
    using namespace std::string_literals;
    const std::vector<std::string> inputs = {
        "A { font-family: \"unterminated }",
        "A { font-family: \"line\nbreak\" }",
        "/* never closed",
        "A { radius: 1 } /* never closed",
        "A { radius: 99999999999999999999999999999999999999 }",
        "A { radius: 0.0000000000000000000000000000000000001 }",
        "A { radius: 1"s + std::string(1, '\0') + " }",
        "A\0B { radius: 1 }"s,
        "A { font-family: \"\xC3\x28\" }",
        "A { radius: 1 } \xFF\xFE B { radius: 2 }",
        "A { color: mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(mix(white, 1%) }",
        "{{{{{{{{{{{{{{{{{{{{{{{{{{{{{{{{{{{{{{{{",
        "}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}",
        "@tokens { a: ",
        "@tokens",
        "@import",
        "@import \"",
        "A:",
        "A::",
        "A.",
        "$",
        "#",
        "-",
        "A { radius: - }",
        "A { skin: nine-slice(image(\"x\"",
        "A { padding: 1 2 3 4",
    };
    for (const std::string& src : inputs) {
        INFO(src);
        auto r = wb::parseTheme(src);
        CHECK_FALSE(r.ok());
        CHECK_FALSE(r.theme);
        CHECK(r.diagnostics.size() <= 51);
        for (const auto& d : r.diagnostics) {
            CHECK(d.line >= 1);
            CHECK(d.column >= 1);
        }
    }
    // Garbage everywhere stops collecting at the cap.
    std::string many;
    for (int i = 0; i < 500; ++i) many += "A { radius: x }\n";
    auto r = wb::parseTheme(many);
    CHECK_FALSE(r.ok());
    CHECK(r.diagnostics.size() == 50);
    // Warnings past the cap never hide a later error.
    std::string warnings;
    for (int i = 0; i < 80; ++i) warnings += "A { nope: 1 }\n";
    auto w = wb::parseTheme(warnings + "B { radius: x }");
    CHECK_FALSE(w.ok());
    CHECK_FALSE(w.theme);
    // Every byte value as a one-byte file.
    for (int b = 0; b < 256; ++b) {
        std::string one(1, static_cast<char>(b));
        auto x = wb::parseTheme(one);
        CHECK(x.diagnostics.size() <= 1);
    }
}

TEST_CASE("joinThemePath handles relative, absolute and drive paths") {
    CHECK(wb::joinThemePath("a/b.wbtheme", "c.png") == "a/c.png");
    CHECK(wb::joinThemePath("a\\b.wbtheme", "c.png") == "a\\c.png");
    CHECK(wb::joinThemePath("a/b", "/x") == "/x");
    CHECK(wb::joinThemePath("a/b", "\\x") == "\\x");
    CHECK(wb::joinThemePath("a/b", "C:/x") == "C:/x");
    CHECK(wb::joinThemePath("a/b", "c:x") == "c:x");
    CHECK(wb::joinThemePath("b", "c") == "c");
    CHECK(wb::joinThemePath("<memory>", "c") == "c");
    CHECK(wb::joinThemePath("/abs/dir/t.wbtheme", "p/q.png") == "/abs/dir/p/q.png");
}

TEST_CASE("joinThemePath normalises dot segments without leaving a relative root") {
    CHECK(wb::joinThemePath("a/b.wbtheme", "../c") == "c");
    CHECK(wb::joinThemePath("a/b/c.wbtheme", "../d.png") == "a/d.png");
    CHECK(wb::joinThemePath("a/b.wbtheme", "./c") == "a/c");
    CHECK(wb::joinThemePath("a/b.wbtheme", "x/./y/../z") == "a/x/z");
    CHECK(wb::joinThemePath("a/b", "../../y") == "../y");
    CHECK(wb::joinThemePath("b.wbtheme", "../c") == "../c");
    CHECK(wb::joinThemePath("../x/t.wbtheme", "../y") == "../y");
    CHECK(wb::joinThemePath("../t.wbtheme", "../y") == "../../y");
    CHECK(wb::joinThemePath("/abs/t.wbtheme", "../../x") == "/x");
    CHECK(wb::joinThemePath("a/b", "/x/./y/../z") == "/x/z");
    CHECK(wb::joinThemePath("a\\b\\c.wbtheme", "..\\d") == "a\\d");
    CHECK(wb::joinThemePath("C:/a/t.wbtheme", "../b") == "C:/b");
    CHECK(wb::joinThemePath("C:\\a\\t.wbtheme", "..\\..\\b") == "C:\\b");
    CHECK(wb::joinThemePath("a/b", "x/..") == "a");
    CHECK(wb::joinThemePath("b", "x/..") == ".");
    CHECK(wb::joinThemePath("a/b", ".") == "a");
    CHECK(wb::joinThemePath("a/b", "x..y/..z") == "a/x..y/..z");
}

TEST_CASE("ThemeDiagnostic::format names the severity") {
    wb::ThemeDiagnostic d{wb::ThemeDiagnostic::Severity::Warning, "x.wbtheme", 3, 7, "careful"};
    CHECK(d.format() == "x.wbtheme:3:7: warning: careful");
    d.severity = wb::ThemeDiagnostic::Severity::Error;
    CHECK(d.format() == "x.wbtheme:3:7: error: careful");
    d.line = d.column = 0;  // a whole file
    CHECK(d.format() == "x.wbtheme: error: careful");
}

namespace {

std::vector<std::string> messages(const wb::ThemeParseResult& r) {
    std::vector<std::string> out;
    for (const auto& d : r.diagnostics) out.push_back(d.message);
    return out;
}

bool contains(const std::vector<std::string>& v, const std::string& s) {
    for (const auto& x : v)
        if (x == s) return true;
    return false;
}

}  // namespace

TEST_CASE("without a root, absolute and dot-dot paths are read") {
    MapReader m;
    m.files["/etc/shared.wbtheme"] = "Button { radius: 2; }";
    m.files["shared.wbtheme"] = "Label { radius: 3; }";
    auto r = parseOk("@import \"/etc/shared.wbtheme\";\n@import \"../shared.wbtheme\";",
                     {.path = "t/a.wbtheme", .read = m.reader()});
    CHECK(*m.asked == std::vector<std::string>{"/etc/shared.wbtheme", "shared.wbtheme"});
}

TEST_CASE("a root refuses imports, images and fonts that escape it lexically") {
    MapReader m;
    m.files["t/in.wbtheme"] = "Button { radius: 2; }";
    m.files["t/sub/deep.wbtheme"] = "@import \"../in.wbtheme\";\n@import \"../../out.wbtheme\";";
    m.files["out.wbtheme"] = "Label { radius: 3; }";
    m.files["/etc/passwd"] = "root:x:0:0";
    std::vector<std::string> images;
    wb::ThemeParseOptions opts{.path = "t/a.wbtheme", .read = m.reader(),
                               .resolveImage = [&](const std::string& p) -> std::optional<wb::ResolvedImage> {
                                   images.push_back(p);
                                   return wb::ResolvedImage{wb::TextureId{7}, {4, 4}};
                               }};
    opts.root = "t";
    auto r = wb::parseTheme("@import \"sub/deep.wbtheme\";\n"
                            "@import \"/etc/passwd\";\n"
                            "@import \"./sub/../in.wbtheme\";\n"
                            "@font \"F\" \"../fonts/f.ttf\";\n"
                            "@font \"G\" \"fonts/g.ttf\";\n"
                            "Button { skin: nine-slice(image(\"../x.png\"), 1) }\n"
                            "Label { skin: nine-slice(image(\"img/y.png\"), 1) }\n",
                            opts);
    const auto msgs = messages(r);
    for (const auto& d : r.diagnostics) MESSAGE(d.format());
    CHECK(contains(msgs, "'out.wbtheme' is outside the theme root 't'"));
    CHECK(contains(msgs, "'/etc/passwd' is outside the theme root 't'"));
    CHECK(contains(msgs, "'fonts/f.ttf' is outside the theme root 't'"));
    CHECK(contains(msgs, "'x.png' is outside the theme root 't'"));
    CHECK(r.diagnostics.size() == 4);
    // Nothing outside the root was read or resolved.
    CHECK(*m.asked == std::vector<std::string>{"t/sub/deep.wbtheme", "t/in.wbtheme"});
    CHECK(images == std::vector<std::string>{"t/img/y.png"});
    REQUIRE(r.fonts.size() == 1);
    CHECK(r.fonts[0].path == "t/fonts/g.ttf");
}

TEST_CASE("a root compares normalised paths: absolute roots, drives and dot segments") {
    MapReader m;
    m.files["/srv/themes/x.wbtheme"] = "";
    m.files["C:\\themes\\x.wbtheme"] = "";
    m.files["../shared/x.wbtheme"] = "";
    const auto run = [&](const char* path, const char* root, const char* import,
                         wb::PathStyle style = wb::PathStyle::Posix) {
        wb::ThemeParseOptions o{.path = path, .read = m.reader()};
        o.root = root;
        o.pathStyle = style;
        return wb::parseTheme(std::string("@import \"") + import + "\";", o).ok();
    };
    CHECK(run("/srv/themes/a.wbtheme", "/srv/themes/", "x.wbtheme"));
    CHECK(run("/srv/themes/a.wbtheme", "/srv/./themes", "x.wbtheme"));
    CHECK_FALSE(run("/srv/themes/a.wbtheme", "/srv/themes", "../themes2/x.wbtheme"));
    CHECK_FALSE(run("/srv/themes/a.wbtheme", "/srv/them", "x.wbtheme"));  // a name prefix is not a directory
    CHECK(run("C:\\themes\\a.wbtheme", "C:/themes", "x.wbtheme", wb::PathStyle::Windows));
    CHECK_FALSE(run("C:\\themes\\a.wbtheme", "D:/themes", "x.wbtheme", wb::PathStyle::Windows));
    // Under Posix rules "C:" is an ordinary segment and '\\' an ordinary character: "C:/themes"
    // is a relative root that does not contain "C:\\themes\\x.wbtheme".
    CHECK_FALSE(run("C:\\themes\\a.wbtheme", "C:/themes", "x.wbtheme", wb::PathStyle::Posix));
    CHECK(run("a.wbtheme", "", "../shared/x.wbtheme") == false);  // "" is the current directory
    CHECK(run("../shared/a.wbtheme", "../shared", "x.wbtheme"));
    CHECK_FALSE(run("/srv/themes/a.wbtheme", "themes", "x.wbtheme"));  // relative root, absolute path
}

TEST_CASE("a theme root under Windows rules refuses a trailing-dot escape and accepts another case") {
    MapReader m;
    m.files["C:\\THEMES\\a.wbtheme"] = "Button { radius: 2; }";
    m.files["C:\\themes\\.. \\x.wbtheme"] = "Label { radius: 3; }";
    wb::ThemeParseOptions o{.path = "C:\\themes\\main.wbtheme", .read = m.reader()};
    o.root = "C:\\themes";
    o.pathStyle = wb::PathStyle::Windows;
    auto r = wb::parseTheme("@import \"C:\\\\THEMES\\\\a.wbtheme\";\n"
                            "@import \"C:\\\\themes\\\\.. \\\\x.wbtheme\";\n",
                            o);
    for (const auto& d : r.diagnostics) MESSAGE(d.format());
    const auto msgs = messages(r);
    REQUIRE(r.diagnostics.size() == 1);
    CHECK(contains(msgs, "'C:\\themes\\.. \\x.wbtheme' is outside the theme root 'C:\\themes'"));
    CHECK(*m.asked == std::vector<std::string>{"C:\\THEMES\\a.wbtheme"});
}

TEST_CASE("echoed names in diagnostics are cut to 64 bytes") {
    const std::string longName(300, 'k');
    auto r = wb::parseTheme("@" + longName + " x;\nButton:" + longName + " { radius: 1 }\nLabel { " + longName +
                            ": 1; color: $" + longName + "; background: #" + longName + " }");
    REQUIRE(r.diagnostics.size() >= 4);
    for (const auto& d : r.diagnostics) {
        MESSAGE(d.message);
        CHECK(d.message.size() < 140);
        CHECK(d.message.find(std::string(64, 'k')) != std::string::npos);
        CHECK(d.message.find(std::string(65, 'k')) == std::string::npos);
    }
}

TEST_CASE("a bad byte inside a string is reported at that byte") {
    //                         col: 1   5    10   15   20
    auto esc = wb::parseTheme("A { font-family: \"ab\\q\" }");
    REQUIRE(esc.diagnostics.size() == 1);
    CHECK(esc.diagnostics[0].column == 21);  // the backslash
    CHECK(esc.diagnostics[0].message.find("escape") != std::string::npos);
    auto ctl = wb::parseTheme("A { font-family: \"abc\x01\" }");
    REQUIRE(ctl.diagnostics.size() == 1);
    CHECK(ctl.diagnostics[0].column == 22);
    auto utf = wb::parseTheme("\nA { font-family: \"\\\\x\xFF\" }");
    REQUIRE(utf.diagnostics.size() == 1);
    CHECK(utf.diagnostics[0].line == 2);
    CHECK(utf.diagnostics[0].column == 22);  // after the escape \\ and the x
    CHECK(utf.diagnostics[0].message == "invalid UTF-8 in a string");
    // An unterminated string is reported where it starts.
    auto open = wb::parseTheme("A { font-family: \"abc\n}");
    REQUIRE(open.diagnostics.size() >= 1);
    CHECK(open.diagnostics[0].column == 18);
}

TEST_CASE("an unknown property's value is skipped with its braces") {
    auto r = wb::parseTheme("A { bogus: { x; y }; radius: 3 }\nB { other: f(a; b) { c } ; radius: 4 }");
    for (const auto& d : r.diagnostics) MESSAGE(d.format());
    CHECK(r.ok());
    CHECK(r.diagnostics.size() == 2);
    REQUIRE(r.theme);
    CHECK(r.theme->resolve("A", "", {}).radius == 3);
    CHECK(r.theme->resolve("B", "", {}).radius == 4);
}

TEST_CASE("an error inside @tokens skips only that definition") {
    auto r = wb::parseTheme("@tokens { a: #12345; b: #FFF; c: 3 4; d: 3; e: {x; y}; f: 5 }\n"
                            "A { color: $b; radius: $d; border-width: $f }");
    for (const auto& d : r.diagnostics) MESSAGE(d.format());
    CHECK(r.diagnostics.size() == 3);  // a, c and e only: b, d and f are defined
    CHECK(errorCount(r) == 3);
    // The backstop: a token whose definition failed is not reported again where it is used.
    auto s = wb::parseTheme("@tokens { a: #12345; }\nA { color: $a }\nB { color: $nope }");
    for (const auto& d : s.diagnostics) MESSAGE(d.format());
    CHECK(s.diagnostics.size() == 1);
    CHECK_FALSE(s.ok());
    // Without an @tokens error, an unknown token is still an error.
    CHECK(errorCount(wb::parseTheme("A { color: $nope }")) == 1);
}

TEST_CASE("@base editor-dark starts from the editor tokens") {
    auto r = wb::parseTheme("@base editor-dark;");
    REQUIRE(r.ok());
    CHECK(r.theme->tokens().fontSize == 12);
    CHECK(r.theme->resolve("Button", "", {}).padding == wb::Insets{8, 3, 8, 3});
    auto l = wb::parseTheme("@base editor-light;");
    REQUIRE(l.ok());
    CHECK(l.theme->tokens().isLight);
    CHECK(l.theme->tokens().panelPad == 6);
    checkSameStyles(*l.theme, *wb::themes::editorLight(), "Button");
    checkSameStyles(*r.theme, *wb::themes::editorDark(), "Panel");
}

TEST_CASE("the density tokens are known names") {
    auto r = wb::parseTheme("@tokens { control-pad-x: 9; control-pad-y: 2; item-pad-x: 3; item-pad-y: 4; "
                            "panel-pad: 5; success: #00FF00; warning: #FFFF00; scrim: #00000080; }");
    REQUIRE(r.ok());
    const auto& k = r.theme->tokens();
    CHECK(k.controlPadX == 9);
    CHECK(k.controlPadY == 2);
    CHECK(k.itemPadX == 3);
    CHECK(k.itemPadY == 4);
    CHECK(k.panelPad == 5);
    CHECK(k.palette.success == wb::Color::fromHex(0x00FF00FF));
    CHECK(k.palette.warning == wb::Color::fromHex(0xFFFF00FF));
    CHECK(k.palette.scrim == wb::Color::fromHex(0x00000080));
}

TEST_CASE("a density or palette token of the wrong type is an error") {
    auto r = wb::parseTheme("@tokens { success: 5; }");
    CHECK_FALSE(r.ok());
    CHECK(hasErrorContaining(r, "token 'success' must be a colour"));
    auto p = wb::parseTheme("@tokens { control-pad-y: #fff; }");
    CHECK_FALSE(p.ok());
    CHECK(hasErrorContaining(p, "token 'control-pad-y' must be a number"));
}

TEST_CASE("an unknown @base editor is an error") {
    auto r = wb::parseTheme("@base editor;");
    CHECK_FALSE(r.ok());
    CHECK(hasErrorContaining(r, "editor-dark, editor-light or none after @base"));
}

TEST_CASE("overscroll parses platform, none, bounce and stretch and rejects other words") {
    auto r = parseOk(
        "ScrollArea { overscroll: bounce } ScrollArea.s { overscroll: stretch } "
        "ScrollArea.n { overscroll: none } ScrollArea.p { overscroll: platform }");
    const wb::Theme& t = *r.theme;
    CHECK(t.resolve("ScrollArea", "", {}).overscroll == wb::Overscroll::Bounce);
    CHECK(t.resolve("ScrollArea", "s", {}).overscroll == wb::Overscroll::Stretch);
    CHECK(t.resolve("ScrollArea", "n", {}).overscroll == wb::Overscroll::Off);
    CHECK(t.resolve("ScrollArea", "p", {}).overscroll == wb::Overscroll::Platform);
    CHECK(t.resolve("Button", "", {}).overscroll == wb::Overscroll::Platform);  // no rule sets it
    auto bad = wb::parseTheme("ScrollArea { overscroll: wobble }");
    CHECK_FALSE(bad.ok());
    CHECK(hasErrorContaining(bad, "expected platform, none, bounce or stretch"));
}
