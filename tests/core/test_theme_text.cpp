// The text styling fields of Style and StylePatch, and their theme file properties.
#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <memory>
#include <string_view>

#include "widgetbox/theme.hpp"
#include "widgetbox/theme_file.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace {

constexpr wb::Color kRed{255, 0, 0, 255};
constexpr wb::Color kBlack{0, 0, 0, 255};

wb::ThemeParseResult parseOk(std::string_view src) {
    auto r = wb::parseTheme(src);
    for (const auto& d : r.diagnostics) MESSAGE(d.format());
    REQUIRE(r.ok());
    REQUIRE(r.theme);
    CHECK(r.diagnostics.empty());
    return r;
}

int errorCount(const wb::ThemeParseResult& r) {
    int n = 0;
    for (const auto& d : r.diagnostics) n += d.severity == wb::ThemeDiagnostic::Severity::Error;
    return n;
}

wb::Style resolve(const wb::ThemeParseResult& r, std::string_view type, std::string_view tag = {}) {
    return r.theme->resolve(type, tag, {});
}

}  // namespace

TEST_CASE("text style defaults change nothing") {
    const wb::Style s;
    CHECK(s.fontWeight == 400);
    CHECK_FALSE(s.fontItalic);
    CHECK(s.lineHeight == 0.f);
    CHECK(s.letterSpacing == 0.f);
    CHECK_FALSE(s.textOutline);
    CHECK_FALSE(s.textShadow);
    const wb::TextOutline o;
    CHECK(o.width == 1.f);
    const wb::TextShadow sh;
    CHECK(sh.offset == wb::Vec2{1, 1});
    CHECK(sh.blur == 0.f);
    // A theme without the new properties resolves to the defaults.
    const wb::Style b = wb::themes::dark()->resolve("Label", "", {});
    CHECK(b.fontWeight == 400);
    CHECK_FALSE(b.textOutline);
}

TEST_CASE("font-weight takes 100 to 900, normal and bold, clamped") {
    auto r = parseOk(R"(
        A { font-weight: 600 }
        B { font-weight: bold }
        C { font-weight: normal }
        D { font-weight: 50 }
        E { font-weight: 1200 }
        F { font-weight: 449.6 }
    )");
    CHECK(resolve(r, "A").fontWeight == 600);
    CHECK(resolve(r, "B").fontWeight == 700);
    CHECK(resolve(r, "C").fontWeight == 400);
    CHECK(resolve(r, "D").fontWeight == 100);
    CHECK(resolve(r, "E").fontWeight == 900);
    CHECK(resolve(r, "F").fontWeight == 450);
    CHECK(errorCount(wb::parseTheme("A { font-weight: heavy }")) == 1);
    CHECK(errorCount(wb::parseTheme("A { font-weight: #fff }")) == 1);
}

TEST_CASE("font-style takes normal and italic") {
    auto r = parseOk("A { font-style: italic } A.plain { font-style: normal }");
    CHECK(resolve(r, "A").fontItalic);
    CHECK_FALSE(resolve(r, "A", "plain").fontItalic);
    CHECK(errorCount(wb::parseTheme("A { font-style: oblique }")) == 1);
    CHECK(errorCount(wb::parseTheme("A { font-style: 3 }")) == 1);
}

TEST_CASE("line-height and letter-spacing take a number or normal") {
    auto r = parseOk(R"(
        A { line-height: 1.5; letter-spacing: 2 }
        B { line-height: -1; letter-spacing: -0.5 }
        C { line-height: normal; letter-spacing: normal }
    )");
    CHECK(resolve(r, "A").lineHeight == 1.5f);
    CHECK(resolve(r, "A").letterSpacing == 2.f);
    CHECK(resolve(r, "B").lineHeight == 0.f);  // clamped: the font's own
    CHECK(resolve(r, "B").letterSpacing == -0.5f);
    CHECK(resolve(r, "C").lineHeight == 0.f);
    CHECK(resolve(r, "C").letterSpacing == 0.f);
    CHECK(errorCount(wb::parseTheme("A { line-height: tall }")) == 1);
    CHECK(errorCount(wb::parseTheme("A { letter-spacing: \"2\" }")) == 1);
}

TEST_CASE("text-outline takes width and colour, or none") {
    auto r = parseOk(R"(
        A { text-outline: 2 #FF0000 }
        A.flat { text-outline: none }
        B { text-outline: -3 black }
    )");
    CHECK(resolve(r, "A").textOutline == wb::TextOutline{2, kRed});
    CHECK_FALSE(resolve(r, "A", "flat").textOutline);
    CHECK(resolve(r, "B").textOutline == wb::TextOutline{0, kBlack});  // clamped: draws none
    CHECK(errorCount(wb::parseTheme("A { text-outline: #000 }")) == 1);
    CHECK(errorCount(wb::parseTheme("A { text-outline: 2 }")) == 1);
    CHECK(errorCount(wb::parseTheme("A { text-outline: 2 #GG0000 }")) == 1);
}

TEST_CASE("text-shadow takes x y, an optional blur and a colour, a shadow token, or none") {
    auto r = parseOk(R"(
        @tokens { hud-shadow: 0 2 4 #00000080; }
        A { text-shadow: 1 2 #FF0000 }
        B { text-shadow: -1 3 2.5 black }
        C { text-shadow: $hud-shadow }
        C.flat { text-shadow: none }
        D { text-shadow: 1 1 -4 black }
    )");
    CHECK(resolve(r, "A").textShadow == wb::TextShadow{{1, 2}, 0, kRed});
    CHECK(resolve(r, "B").textShadow == wb::TextShadow{{-1, 3}, 2.5f, kBlack});
    CHECK(resolve(r, "C").textShadow == wb::TextShadow{{0, 2}, 4, wb::Color::fromHex(0x00000080)});
    CHECK_FALSE(resolve(r, "C", "flat").textShadow);
    CHECK(resolve(r, "D").textShadow == wb::TextShadow{{1, 1}, 0, kBlack});  // blur clamped
    CHECK(errorCount(wb::parseTheme("A { text-shadow: 1 #000 }")) == 1);
    CHECK(errorCount(wb::parseTheme("A { text-shadow: 1 2 }")) == 1);
    CHECK(errorCount(wb::parseTheme("A { text-shadow: 1 2 3 }")) == 1);
    CHECK(errorCount(wb::parseTheme("A { text-shadow: 1 2 \"x\" }")) == 1);
    CHECK(errorCount(wb::parseTheme("A { text-shadow: big }")) == 1);
}

TEST_CASE("a later rule's none clears a text decoration a lower one set") {
    auto r = parseOk(R"(
        Label { text-outline: 1 black; text-shadow: 1 1 black }
        Label.plain { text-outline: none; text-shadow: none }
    )");
    CHECK(resolve(r, "Label").textOutline);
    CHECK(resolve(r, "Label").textShadow);
    CHECK_FALSE(resolve(r, "Label", "plain").textOutline);
    CHECK_FALSE(resolve(r, "Label", "plain").textShadow);
}

TEST_CASE("StylePatch text fields apply, and clear wins over a value in the same patch") {
    wb::Style s;
    wb::StylePatch p{.fontWeight = 700,
                     .fontItalic = true,
                     .lineHeight = 1.25f,
                     .letterSpacing = 1.5f,
                     .textOutline = wb::TextOutline{2, kRed},
                     .textShadow = wb::TextShadow{{2, 3}, 1, kBlack}};
    p.applyTo(s);
    CHECK(s.fontWeight == 700);
    CHECK(s.fontItalic);
    CHECK(s.lineHeight == 1.25f);
    CHECK(s.letterSpacing == 1.5f);
    CHECK(s.textOutline == wb::TextOutline{2, kRed});
    CHECK(s.textShadow == wb::TextShadow{{2, 3}, 1, kBlack});
    wb::StylePatch clear{.textOutline = wb::TextOutline{}, .textShadow = wb::TextShadow{},
                         .clearTextOutline = true, .clearTextShadow = true};
    clear.applyTo(s);
    CHECK_FALSE(s.textOutline);
    CHECK_FALSE(s.textShadow);
    CHECK(s.fontWeight == 700);  // unset fields stay
}

TEST_CASE("style equality sees every text field") {
    const wb::Style base;
    auto differs = [&](auto change) {
        wb::Style s;
        change(s);
        return !(s == base);
    };
    CHECK(differs([](wb::Style& s) { s.fontWeight = 500; }));
    CHECK(differs([](wb::Style& s) { s.fontItalic = true; }));
    CHECK(differs([](wb::Style& s) { s.lineHeight = 2; }));
    CHECK(differs([](wb::Style& s) { s.letterSpacing = 1; }));
    CHECK(differs([](wb::Style& s) { s.textOutline = wb::TextOutline{}; }));
    CHECK(differs([](wb::Style& s) { s.textShadow = wb::TextShadow{}; }));
    CHECK(wb::TextOutline{2, kRed} != wb::TextOutline{3, kRed});
    CHECK(wb::TextShadow{{1, 1}, 0, kRed} != wb::TextShadow{{1, 1}, 1, kRed});
}

TEST_CASE("lerp: spacing and line height interpolate, weight and italic snap, decoration colours and offsets blend, widths and blurs snap") {
    wb::Style a, b;
    a.letterSpacing = 0;
    b.letterSpacing = 4;
    a.lineHeight = 1;
    b.lineHeight = 2;
    b.fontWeight = 700;
    b.fontItalic = true;
    a.textOutline = wb::TextOutline{1, wb::Color{0, 0, 0, 255}};
    b.textOutline = wb::TextOutline{3, wb::Color{200, 0, 0, 255}};
    b.textShadow = wb::TextShadow{{2, 2}, 4, kBlack};
    const wb::Style q = wb::lerp(a, b, 0.25f);
    CHECK(q.letterSpacing == doctest::Approx(1));
    CHECK(q.lineHeight == doctest::Approx(1.25));
    CHECK(q.fontWeight == 400);
    CHECK_FALSE(q.fontItalic);
    REQUIRE(q.textOutline);
    CHECK(q.textOutline->width == 1.f);  // snaps at the middle
    CHECK(q.textOutline->color.r == 50);
    CHECK_FALSE(q.textShadow);  // only b has one: snaps at the middle
    const wb::Style h = wb::lerp(a, b, 0.5f);
    CHECK(h.fontWeight == 700);
    CHECK(h.fontItalic);
    CHECK(h.textShadow == b.textShadow);
    REQUIRE(h.textOutline);
    CHECK(h.textOutline->width == 3.f);
    a.textShadow = wb::TextShadow{{0, 0}, 0, kBlack};
    const wb::Style m = wb::lerp(a, b, 0.5f);
    REQUIRE(m.textShadow);
    CHECK(m.textShadow->offset == wb::Vec2{1, 1});
    CHECK(m.textShadow->blur == 4.f);  // snapped to b's
    const wb::Style e = wb::lerp(a, b, 0.25f);
    REQUIRE(e.textShadow);
    CHECK(e.textShadow->offset == wb::Vec2{0.5f, 0.5f});
    CHECK(e.textShadow->blur == 0.f);
}

TEST_CASE("a style patch that sets a text layout field re-measures") {
    for (int field = 0; field < 4; ++field) {
        CAPTURE(field);
        wb::Context ctx;
        auto& win = ctx.createWindow({.size = {400, 300}});
        auto& canvas = win.root().add<wb::Canvas>();
        auto& label = canvas.add<wb::Label>("Some text");
        ctx.update(0);
        wb::StylePatch p;
        if (field == 0) p.fontWeight = 700;
        if (field == 1) p.fontItalic = true;
        if (field == 2) p.lineHeight = 2.f;
        if (field == 3) p.letterSpacing = 1.f;
        const std::uint64_t measures = wb::test::measureCalls();
        label.setStylePatch(p);
        ctx.update(0);
        CHECK(wb::test::measureCalls() > measures);
    }
}

TEST_CASE("lerp: a line height to or from the font's own (0) snaps half-way") {
    wb::Style a, b;
    b.lineHeight = 1.5f;
    for (const float t : {0.0f, 0.05f, 0.25f, 0.49f, 0.5f, 0.75f, 1.0f}) {
        CAPTURE(t);
        const float l = wb::lerp(a, b, t).lineHeight;
        CHECK(l == (t < 0.5f ? 0.0f : 1.5f));
        CHECK(wb::lerp(b, a, t).lineHeight == (t < 0.5f ? 1.5f : 0.0f));
    }
    // Both set: it interpolates.
    a.lineHeight = 1;
    CHECK(wb::lerp(a, b, 0.5f).lineHeight == doctest::Approx(1.25));

}
