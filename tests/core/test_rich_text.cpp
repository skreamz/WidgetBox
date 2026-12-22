// RichText (markup, plain text) and rich text laid out by FontProvider::shapeRunsFor's default (a
// provider that does not override it: MonoTestFont) and drawn by Label.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <string>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/rich_text.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/text_cache.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::RichText;
using wb::RichSpan;

const RichSpan& span(const RichText& r, std::size_t i) {
    REQUIRE(i < r.items.size());
    const auto* s = std::get_if<RichSpan>(&r.items[i]);
    REQUIRE(s != nullptr);
    return *s;
}

RichSpan plain(std::string t) {
    RichSpan s;
    s.text = std::move(t);
    return s;
}

// The parse of text holding no valid tag is the text itself, in one unstyled span.
void checkLiteral(std::string_view markup, std::string_view shown) {
    CAPTURE(markup);
    const RichText r = RichText::parse(markup);
    REQUIRE(r.items.size() == 1);
    CHECK(span(r, 0) == plain(std::string(shown)));
}

wb::TextRun textRun(std::string_view t, float size = 10) {
    wb::TextRun r;
    r.utf8 = t;
    r.font = {"x"};
    r.size = size;
    return r;
}

wb::TextRun item(wb::Size box) {
    wb::TextRun r;
    r.font = {"x"};
    r.size = 10;
    r.inlineBox = box;
    return r;
}

wb::TextOptions wrapAt(float w) {
    wb::TextOptions o;
    o.maxWidth = w;
    o.wrap = true;
    return o;
}

// The line (0, 1, ...) of each glyph, from its quad's top in a mono layout of equal 12-high lines.
std::vector<int> linesOf(const wb::GlyphRun& g) {
    std::vector<int> out;
    for (const wb::Rect& d : g.dst) out.push_back(static_cast<int>(std::lround(d.y / 12)));
    return out;
}

struct LabelFixture {
    wb::test::RecordingRenderer renderer;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 300}});
    wb::Canvas& canvas = win.root().add<wb::Canvas>();
    wb::Label& label = canvas.add<wb::Label>("");
    LabelFixture() {
        ctx.setRenderer(&renderer);
        label.setStylePatch(wb::StylePatch{.padding = wb::Insets{}, .fontSize = 10.f});
    }
    void frame() {
        ctx.update(0);
        ctx.render();
    }
    // The glyph quads of the last frame (MonoTestFont draws from TextureId{1}), in draw order.
    std::vector<std::pair<wb::Rect, std::uint32_t>> glyphs() const {
        std::vector<std::pair<wb::Rect, std::uint32_t>> out;
        const auto& dl = renderer.renderCalls.back()[0].drawList;
        for (const auto& c : dl.commands) {
            if (c.texture != wb::TextureId{1}) continue;
            for (std::uint32_t i = 0; i + 6 <= c.indexCount; i += 6) {
                const auto& a = dl.vertices[dl.indices[c.indexOffset + i]];
                const auto& b = dl.vertices[dl.indices[c.indexOffset + i + 2]];
                out.push_back({{a.pos.x, a.pos.y, b.pos.x - a.pos.x, b.pos.y - a.pos.y}, a.color});
            }
        }
        return out;
    }
};

}  // namespace

TEST_CASE("RichText::parse reads styles, nesting and inline items") {
    const RichText r = RichText::parse("a [b]bold[/b] [i]it[/i] [u]u[/u] [font=Mono]m[/font]");
    REQUIRE(r.items.size() == 8);
    CHECK(span(r, 0) == plain("a "));
    CHECK(span(r, 1).text == "bold");
    CHECK(span(r, 1).weight == 700);
    CHECK_FALSE(span(r, 1).italic.has_value());
    CHECK(span(r, 3).italic == true);
    CHECK(span(r, 5).underline);
    CHECK(span(r, 7).family == "Mono");

    // Colours: #rgb, #rrggbb, #rrggbbaa; the innermost wins and the outer comes back.
    const RichText c = RichText::parse("[color=#f00]r[color=#00ff0080]g[/color]r[/color][color=#0000FF]b[/color]");
    REQUIRE(c.items.size() == 4);
    CHECK(span(c, 0).color == wb::Color{255, 0, 0, 255});
    CHECK(span(c, 1).color == wb::Color{0, 255, 0, 128});
    CHECK(span(c, 2).color == wb::Color{255, 0, 0, 255});
    CHECK(span(c, 3).color == wb::Color{0, 0, 255, 255});

    // Sizes are clamped to [1, 512]; nested sizes restore.
    const RichText s = RichText::parse("[size=600]a[size=0]b[/size]c[/size][size=12.5]d[/size]");
    REQUIRE(s.items.size() == 4);
    CHECK(span(s, 0).size == 512.f);
    CHECK(span(s, 1).size == 1.f);
    CHECK(span(s, 2).size == 512.f);
    CHECK(span(s, 3).size == 12.5f);

    // Prompts: a gamepad name (case and hyphens ignored), else a Shortcut.
    const RichText p = RichText::parse("[prompt=A][prompt=dpad-up][prompt=Ctrl+S][img=coin 16 12]");
    REQUIRE(p.items.size() == 4);
    CHECK(std::get<wb::InlinePrompt>(p.items[0]).input == decltype(wb::InlinePrompt::input){wb::GamepadButton::A});
    CHECK(std::get<wb::InlinePrompt>(p.items[1]).input ==
          decltype(wb::InlinePrompt::input){wb::GamepadButton::DPadUp});
    CHECK(std::get<wb::InlinePrompt>(p.items[2]).input ==
          decltype(wb::InlinePrompt::input){*wb::Shortcut::parse("Ctrl+S")});
    CHECK(std::get<wb::InlineImage>(p.items[3]) == wb::InlineImage{"coin", {16, 12}});

    // Adjacent text of one style is one span, and a tag pair around nothing adds nothing.
    const RichText m = RichText::parse("ab[b][/b]cd");
    REQUIRE(m.items.size() == 1);
    CHECK(span(m, 0) == plain("abcd"));
    CHECK(RichText::parse("").items.empty());
}

TEST_CASE("RichText::parse shows malformed markup as text and never drops a character") {
    checkLiteral("[b]never closed", "[b]never closed");
    checkLiteral("closed [/i] without opening", "closed [/i] without opening");
    checkLiteral("[color=#12]bad[/color]", "[color=#12]bad[/color]");
    checkLiteral("[color=red]named[/color]", "[color=red]named[/color]");
    checkLiteral("[color=#ggg]x[/color]", "[color=#ggg]x[/color]");
    checkLiteral("[size=big]x[/size]", "[size=big]x[/size]");
    checkLiteral("[size=-3]x[/size]", "[size=-3]x[/size]");
    checkLiteral("[b=1]x[/b]", "[b=1]x[/b]");
    checkLiteral("[font=]x[/font]", "[font=]x[/font]");
    checkLiteral("press [prompt=Nope] now", "press [prompt=Nope] now");
    checkLiteral("[prompt=]", "[prompt=]");
    checkLiteral("[img=coin 16]", "[img=coin 16]");
    checkLiteral("[img=coin a b]", "[img=coin a b]");
    checkLiteral("[unknown]x[/unknown]", "[unknown]x[/unknown]");
    checkLiteral("a[ b] c]", "a[ b] c]");
    checkLiteral("trailing [", "trailing [");
    checkLiteral("[b\n]x", "[b\n]x");
    checkLiteral("x[[b]]y", "x[b]]y");  // [[ is a literal [

    // A literal "[[" before a real tag still lets the tag work.
    const RichText e = RichText::parse("[[[b]x[/b]");
    REQUIRE(e.items.size() == 2);
    CHECK(span(e, 0) == plain("["));
    CHECK(span(e, 1).weight == 700);

    // Overlapping tags: [i] closed out of order stays text, as does the stray [/i].
    const RichText o = RichText::parse("[b][i]x[/b][/i]");
    REQUIRE(o.items.size() == 2);
    CHECK(span(o, 0).text == "[i]x");
    CHECK(span(o, 0).weight == 700);
    CHECK(span(o, 1) == plain("[/i]"));

    // A bad colour is text; the first [/color] closes the good one, so the second is text too.
    const RichText n = RichText::parse("[color=#f00]a[color=nope]b[/color][/color]");
    REQUIRE(n.items.size() == 2);
    CHECK(span(n, 0).text == "a[color=nope]b");
    CHECK(span(n, 0).color == wb::Color{255, 0, 0, 255});
    CHECK(span(n, 1) == plain("[/color]"));

    // Random bracket soup: never throws, and every character that is not part of a valid tag or a
    // "[[" pair comes through, so text with no '[' at all is always kept whole.
    std::mt19937 rng(7);
    const std::string alphabet = "[]/=#bicuolrszepmgf0123456789 aZ\n+";
    for (int k = 0; k < 2000; ++k) {
        std::string s;
        const int n0 = static_cast<int>(rng() % 24);
        for (int j = 0; j < n0; ++j) s.push_back(alphabet[rng() % alphabet.size()]);
        const RichText t = RichText::parse(s);
        const std::string flat = t.plainText();
        if (s.find('[') == std::string::npos) CHECK(flat == s);
        CHECK(flat.size() <= s.size() + 64);
    }
}

TEST_CASE("RichText::plainText reads prompts by their names and images as nothing") {
    const RichText r =
        RichText::parse("Press [prompt=A] or [prompt=dpad-left] or [prompt=Ctrl+S] to [b]boost[/b][img=x 1 1]!");
    CHECK(r.plainText() == "Press A or D-pad Left or Ctrl+S to boost!");
    RichText built;
    built.items.push_back(wb::InlinePrompt{wb::GamepadButton::LeftShoulder});
    built.items.push_back(plain(" up"));
    CHECK(built.plainText() == "LB up");
}

TEST_CASE("the default shapeRunsFor wraps across runs at spaces, never inside a word") {
    wb::MonoTestFont mono;
    wb::FontProvider& f = mono;
    // "aaaa bb|bb cc" in three runs, 5 cells (30) wide: "aaaa", "bbbb", "cc"; the word split
    // between two runs stays whole.
    const wb::TextRun runs[] = {textRun("aaaa bb"), textRun("bb c"), textRun("c")};
    const wb::GlyphRun g = f.shapeRunsFor(runs, 1, wrapAt(30));
    CHECK(g.lineCount == 3);
    CHECK(g.size == wb::Size{24, 36});
    CHECK(g.clusters == std::vector<std::uint32_t>{0, 1, 2, 3, 5, 6, 7, 8, 10, 11});
    CHECK(linesOf(g) == std::vector<int>{0, 0, 0, 0, 1, 1, 1, 1, 2, 2});
    // Each line starts at x 0; the second run's glyphs follow the first's on line 1.
    CHECK(g.dst[4].x == 0);
    CHECK(g.dst[6].x == 12);
    CHECK(g.dst[8].x == 0);
    CHECK(g.colors.empty());
    CHECK(g.underlines.empty());
    CHECK(g.inlineBoxes.empty());

    // A line break in a run starts a new line; without wrap there are no other breaks.
    const wb::TextRun br[] = {textRun("ab\ncd"), textRun("ef")};
    const wb::GlyphRun b = f.shapeRunsFor(br, 1, {});
    CHECK(b.lineCount == 2);
    CHECK(linesOf(b) == std::vector<int>{0, 0, 1, 1, 1, 1});
    CHECK(b.size == wb::Size{24, 24});

    // A word longer than the line breaks between clusters.
    const wb::TextRun lw[] = {textRun("abc"), textRun("defg")};
    const wb::GlyphRun l = f.shapeRunsFor(lw, 1, wrapAt(18));
    CHECK(l.lineCount == 3);
    CHECK(linesOf(l) == std::vector<int>{0, 0, 0, 1, 1, 1, 2});

    // Nothing to lay out: empty.
    CHECK(f.shapeRunsFor({}, 1, {}).lineCount == 0);
    const wb::TextRun none[] = {textRun("")};
    CHECK(f.shapeRunsFor(none, 1, {}).size == wb::Size{});
}

TEST_CASE("the default shapeRunsFor sizes lines by their tallest run and puts items on the baseline") {
    wb::MonoTestFont mono;
    wb::FontProvider& f = mono;
    // Size 10: ascent 8, line 12. Size 20: ascent 16, line 24.
    const wb::TextRun mixed[] = {textRun("a"), textRun("b", 20)};
    const wb::GlyphRun m = f.shapeRunsFor(mixed, 1, {});
    CHECK(m.size == wb::Size{18, 24});
    REQUIRE(m.dst.size() == 2);
    CHECK(m.dst[0] == wb::Rect{0, 8, 6, 12});   // its baseline (8 down in its own quad) at 16
    CHECK(m.dst[1] == wb::Rect{6, 0, 12, 24});

    // An item 10 x 20 sits on the baseline, raising the line's ascent to 20.
    const wb::TextRun withItem[] = {textRun("ab"), item({10, 20}), textRun("c")};
    const wb::GlyphRun i = f.shapeRunsFor(withItem, 1, {});
    REQUIRE(i.inlineBoxes.size() == 1);
    CHECK(i.inlineBoxes[0].run == 1);
    CHECK(i.inlineBoxes[0].rect == wb::Rect{12, 0, 10, 20});
    CHECK(i.dst[0].y == 12);  // baseline 20, ascent 8
    CHECK(i.dst[2].x == 22);
    CHECK(i.size == wb::Size{28, 24});
    // The runs' bytes laid end to end: "c" is byte 2 (the item has none).
    CHECK(i.clusters == std::vector<std::uint32_t>{0, 1, 2});

    // A line height multiplier applies to text, half above and half below.
    wb::TextOptions tall;
    tall.lineHeight = 2;
    const wb::TextRun two[] = {textRun("a\nb")};
    const wb::GlyphRun t = f.shapeRunsFor(two, 1, tall);
    CHECK(t.size.h == 48);
    CHECK(t.dst[0].y == 6);
    CHECK(t.dst[1].y == 30);
}

TEST_CASE("the default shapeRunsFor aligns each line, colours glyphs and underlines runs") {
    wb::MonoTestFont mono;
    wb::FontProvider& f = mono;
    wb::TextRun red = textRun("bb cc");
    red.color = wb::Color{255, 0, 0, 255};
    red.underline = true;
    const wb::TextRun runs[] = {textRun("aaaa "), red};
    wb::TextOptions o = wrapAt(30);
    o.align = wb::Align::Center;
    // "aaaa" (24), "bb cc" (30): line 0 is centred in the widest line's 30.
    const wb::GlyphRun g = f.shapeRunsFor(runs, 1, o);
    REQUIRE(g.lineCount == 2);
    CHECK(g.size.w == 30);
    CHECK(g.dst[0].x == 3);
    CHECK(g.dst[4].x == 0);
    o.align = wb::Align::End;
    CHECK(f.shapeRunsFor(runs, 1, o).dst[0].x == 6);
    o.align = wb::Align::Fill;
    CHECK(f.shapeRunsFor(runs, 1, o).dst[0].x == 0);

    // Colours: per glyph, unset for the plain run.
    REQUIRE(g.colors.size() == g.dst.size());
    CHECK_FALSE(g.colors[0].has_value());
    CHECK(g.colors[4] == wb::Color{255, 0, 0, 255});
    // The underline spans the red run's visible text on its line, below the baseline.
    REQUIRE(g.underlines.size() == 1);
    CHECK(g.underlines[0].rect.x == 0);
    CHECK(g.underlines[0].rect.w == 30);
    CHECK(g.underlines[0].rect.y > 12 + 8);
    CHECK(g.underlines[0].rect.y < 24);
    CHECK(g.underlines[0].color == red.color);
}

TEST_CASE("the default shapeRunsFor: maxLines and the ellipsis with runs and items") {
    wb::MonoTestFont mono;
    wb::FontProvider& f = mono;
    wb::TextOptions o = wrapAt(30);
    o.maxLines = 2;
    // "aaaa bbbb cccc" over runs, items on the dropped line are left out.
    wb::TextRun big = textRun("bbbb ", 10);
    big.color = wb::Color{0, 0, 255, 255};
    const wb::TextRun runs[] = {textRun("aaaa "), big, textRun("cc"), item({6, 6}), textRun("cc")};
    const wb::GlyphRun g = f.shapeRunsFor(runs, 1, o);
    CHECK(g.lineCount == 2);
    CHECK(g.elided);
    CHECK(g.inlineBoxes.empty());
    // Line 1: "bbbb" and the ellipsis, in the blue run's colour (that line's last text run); the
    // ellipsis names the first byte dropped (the space after "bbbb").
    REQUIRE(g.dst.size() == 9);
    CHECK(g.clusters.back() == 9);
    CHECK(g.dst.back() == wb::Rect{24, 12, 6, 12});
    REQUIRE(g.colors.size() == 9);
    CHECK(g.colors.back() == wb::Color{0, 0, 255, 255});
    CHECK(g.size == wb::Size{30, 24});

    // One word longer than the line, cut to one line: "ab" and the ellipsis.
    o.maxLines = 1;
    o.maxWidth = 18;
    const wb::TextRun longWord[] = {textRun("abc"), textRun("defgh")};
    const wb::GlyphRun w = f.shapeRunsFor(longWord, 1, o);
    CHECK(w.lineCount == 1);
    CHECK(w.elided);
    CHECK(w.clusters == std::vector<std::uint32_t>{0, 1, 2});
    CHECK(w.size.w <= 18);

    // An item on the kept line that the ellipsis displaces is left out too.
    const wb::TextRun itemCut[] = {textRun("ab"), item({12, 8}), textRun(" cd")};
    o.maxWidth = 24;
    const wb::GlyphRun ic = f.shapeRunsFor(itemCut, 1, o);
    CHECK(ic.elided);
    CHECK(ic.inlineBoxes.empty());
    CHECK(ic.size.w <= 24);

    // Items only, cut: no text run to take an ellipsis from, so none is drawn.
    const wb::TextRun items[] = {item({20, 8}), item({20, 8})};
    const wb::GlyphRun io = f.shapeRunsFor(items, 1, o);
    CHECK(io.elided);
    CHECK(io.dst.empty());
    CHECK(io.inlineBoxes.size() == 1);

    // Empty rich text with maxLines: nothing.
    CHECK(f.shapeRunsFor({}, 1, o).lineCount == 0);

    // Without wrap, maxLines 1 elides an overflowing line as elide does, and so does elide.
    wb::TextOptions e;
    e.maxWidth = 24;
    e.maxLines = 1;
    const wb::TextRun one[] = {textRun("abc"), textRun("def")};
    const wb::GlyphRun ml = f.shapeRunsFor(one, 1, e);
    CHECK(ml.elided);
    CHECK(ml.clusters == std::vector<std::uint32_t>{0, 1, 2, 3});
    e.maxLines = 0;
    e.elide = true;
    CHECK(f.shapeRunsFor(one, 1, e).clusters == ml.clusters);
}

TEST_CASE("the default shapeRunsVariantFor is nullopt without variant glyphs") {
    wb::MonoTestFont mono;
    wb::FontProvider& f = mono;
    const wb::TextRun runs[] = {textRun("ab")};
    CHECK_FALSE(f.shapeRunsVariantFor(runs, 1, {}, {2, 0}).has_value());
    wb::TextCache cache;
    CHECK(cache.shapeRunsVariant(f, runs, 1, {}, {2, 0}) == nullptr);
    const auto a = cache.shapeRuns(f, runs, 1, {});
    CHECK(a == cache.shapeRuns(f, runs, 1, {}));
    // The key holds the runs whole: another colour, size or text is another entry.
    wb::TextRun red = runs[0];
    red.color = wb::Color{255, 0, 0, 255};
    const wb::TextRun reds[] = {red};
    CHECK(cache.shapeRuns(f, reds, 1, {}) != a);
    const wb::TextRun other[] = {textRun("ac")};
    CHECK(cache.shapeRuns(f, other, 1, {}) != a);
    wb::TextOptions centred;
    centred.align = wb::Align::Center;
    CHECK(cache.shapeRuns(f, runs, 1, centred) != a);
}

TEST_CASE("a rich Label: spans inherit the style, text() is the plain text, setText clears it") {
    LabelFixture fx;
    wb::Label& l = fx.label;
    CHECK(l.richText() == nullptr);
    CHECK(&l.setRichText(RichText::parse("ab[size=20]cd[/size]")) == &l);
    REQUIRE(l.richText() != nullptr);
    CHECK(l.text() == "abcd");
    fx.frame();
    // "ab" at the style's 10 (6 a cell), "cd" at 20 (12 a cell); the line is the taller one's.
    CHECK(l.bounds().w == 36);
    CHECK(l.bounds().h == 24);
    // The style's size reaches every span that does not set one.
    l.setStylePatch(wb::StylePatch{.padding = wb::Insets{}, .fontSize = 20.f});
    fx.frame();
    CHECK(l.bounds().w == 48);
    // The accessible name is the plain text.
    l.setRichText(RichText::parse("Press [prompt=A] to [b]jump[/b]"));
    wb::AccessInfo info;
    l.describeAccessibilityInto(info);
    CHECK(info.name == "Press A to jump");
    CHECK(l.text() == "Press A to jump");
    // setText clears the rich text, even to the same text.
    l.setText("Press A to jump");
    CHECK(l.richText() == nullptr);
    fx.frame();
    CHECK(l.bounds().h == 24);
}

TEST_CASE("a rich Label draws through a provider without shapeRunsFor: colours and underlines") {
    LabelFixture fx;
    wb::Label& l = fx.label;
    l.setRichText(RichText::parse("a[color=#ff0000]b[/color][u]c[/u]"));
    fx.frame();
    const auto g = fx.glyphs();
    REQUIRE(g.size() == 3);
    const std::uint32_t fill = l.style().foreground.packABGR();
    CHECK(g[0].second == fill);
    CHECK(g[1].second == wb::Color{255, 0, 0, 255}.packABGR());
    CHECK(g[2].second == fill);
    CHECK(g[1].first.x == g[0].first.x + 6);
    // The underline is a filled rect under "c", in the fill colour.
    const auto& dl = fx.renderer.renderCalls.back()[0].drawList;
    bool underline = false;
    for (const auto& v : dl.vertices)
        if (v.color == fill && v.pos.y > g[2].first.y + 8 && v.pos.y < g[2].first.y + 12 && v.pos.x >= 12)
            underline = true;
    CHECK(underline);
}

TEST_CASE("a rich Label wraps, aligns and clamps lines across spans") {
    LabelFixture fx;
    wb::Label& l = fx.label;
    l.setRichText(RichText::parse("aaaa [b]bb[/b]bb cc dd"));
    l.setWrap(true);
    l.layout().preferred.w = 30;
    fx.frame();
    CHECK(l.bounds().h == 36);
    l.setTextAlign(wb::Align::Center);
    fx.frame();
    const auto g = fx.glyphs();
    REQUIRE(g.size() == 12);
    // "aaaa" and "bbbb" fill 24 of 30: each starts 3 in; "cc dd" fills 30.
    CHECK(g[0].first.x == l.bounds().x + 3);
    CHECK(g[4].first.x == l.bounds().x + 3);
    CHECK(g[8].first.x == l.bounds().x);
    l.setMaxLines(2);
    fx.frame();
    CHECK(l.bounds().h == 24);
    CHECK(fx.glyphs().size() == 9);  // "aaaa", "bbbb" and an ellipsis
}

TEST_CASE("an inline prompt sits on the baseline and follows the input family") {
    LabelFixture fx;
    wb::Label& l = fx.label;
    fx.ctx.setInputFamily(wb::InputFamily::Xbox);
    l.setRichText(RichText::parse("x[prompt=A]y[prompt=LeftShoulder]"));
    fx.frame();
    // Xbox: A is a circle as tall as the ascent (8); LB is a pill, wider.
    const float xbox = l.bounds().w;
    CHECK(xbox > 6 + 8 + 6 + 8);
    CHECK(l.bounds().h == 12);
    // The icon's plate is drawn in the box: vertices other than glyphs land inside [6, 14) x [0, 8).
    const auto inBox = [&] {
        const auto& dl = fx.renderer.renderCalls.back()[0].drawList;
        int n = 0;
        for (const auto& c : dl.commands) {
            if (c.texture == wb::TextureId{1}) continue;
            for (std::uint32_t i = 0; i < c.indexCount; ++i) {
                const auto& v = dl.vertices[dl.indices[c.indexOffset + i]];
                if (v.pos.x >= l.bounds().x + 6 && v.pos.x <= l.bounds().x + 14 && v.pos.y >= l.bounds().y &&
                    v.pos.y <= l.bounds().y + 8)
                    ++n;
            }
        }
        return n;
    };
    CHECK(inBox() > 0);
    // KeyboardMouse shows nothing for a pad button (as ButtonPrompt does): the label shrinks.
    const std::uint64_t measures = wb::test::measureCalls();
    fx.ctx.setInputFamily(wb::InputFamily::KeyboardMouse);
    fx.frame();
    CHECK(wb::test::measureCalls() > measures);
    CHECK(l.bounds().w == 12);
    CHECK(inBox() == 0);
    // Back to a pad family: the prompts come back.
    fx.ctx.setInputFamily(wb::InputFamily::Xbox);
    fx.frame();
    CHECK(l.bounds().w == xbox);
    // A Shortcut prompt always shows its keycap.
    l.setRichText(RichText::parse("x[prompt=Ctrl+S]"));
    fx.ctx.setInputFamily(wb::InputFamily::PlayStation);
    fx.frame();
    CHECK(l.bounds().w > 6 + 8);
    // A prompt takes the size of the span before it.
    l.setRichText(RichText::parse("[size=20]x[/size][prompt=A]"));
    fx.frame();
    CHECK(l.bounds().w == 12 + 16);
}

TEST_CASE("an inline prompt with a key shows the button in a pad family and the key in KeyboardMouse") {
    // Markup: button|key, spaces around either half trimmed; single forms unchanged.
    const RichText p = RichText::parse("[prompt=A|E][prompt= B | Escape ][prompt=A][prompt=Ctrl+S]");
    REQUIRE(p.items.size() == 4);
    CHECK(std::get<wb::InlinePrompt>(p.items[0]) ==
          wb::InlinePrompt{wb::GamepadButton::A, *wb::Shortcut::parse("E")});
    CHECK(std::get<wb::InlinePrompt>(p.items[1]) ==
          wb::InlinePrompt{wb::GamepadButton::B, wb::Shortcut{wb::Key::Escape}});
    CHECK(std::get<wb::InlinePrompt>(p.items[2]) == wb::InlinePrompt{wb::GamepadButton::A});
    CHECK_FALSE(std::get<wb::InlinePrompt>(p.items[2]).key.has_value());
    CHECK(std::get<wb::InlinePrompt>(p.items[3]).input ==
          decltype(wb::InlinePrompt::input){*wb::Shortcut::parse("Ctrl+S")});
    // The plain text reads the button, as for the generic gamepad.
    CHECK(RichText::parse("[prompt=A|Enter] pick up").plainText() == "A pick up");
    // A bad half, or a key first, makes the whole tag literal text.
    checkLiteral("[prompt=A|Nope] go", "[prompt=A|Nope] go");
    checkLiteral("[prompt=Nope|E] go", "[prompt=Nope|E] go");
    checkLiteral("[prompt=E|A] go", "[prompt=E|A] go");
    checkLiteral("[prompt=A|B|C]", "[prompt=A|B|C]");

    // Shown per family exactly as the single forms: the button's glyph, or the key's keycap.
    LabelFixture fx;
    wb::Label& l = fx.label;
    const auto widthOf = [&](std::string_view markup, wb::InputFamily family) {
        fx.ctx.setInputFamily(family);
        l.setRichText(RichText::parse(markup));
        fx.frame();
        return l.bounds().w;
    };
    const float button = widthOf("x[prompt=A]", wb::InputFamily::Xbox);
    const float keycap = widthOf("x[prompt=Enter]", wb::InputFamily::KeyboardMouse);
    REQUIRE(keycap != button);
    CHECK(widthOf("x[prompt=A|Enter]", wb::InputFamily::Xbox) == button);
    // A family switch alone re-lays the label out with the key.
    fx.ctx.setInputFamily(wb::InputFamily::KeyboardMouse);
    fx.frame();
    CHECK(l.bounds().w == keycap);
    fx.ctx.setInputFamily(wb::InputFamily::PlayStation);
    fx.frame();
    const float playStation = l.bounds().w;
    CHECK(playStation == widthOf("x[prompt=A]", wb::InputFamily::PlayStation));
    // Without a key, KeyboardMouse shows nothing for the button.
    CHECK(widthOf("x[prompt=A]", wb::InputFamily::KeyboardMouse) == 6);
}

TEST_CASE("an inline image takes its size and draws its named texture once resolved") {
    LabelFixture fx;
    wb::Label& l = fx.label;
    l.setRichText(RichText::parse("a[img=coin 16 20]b"));
    fx.frame();
    CHECK(l.bounds().w == 6 + 16 + 6);
    CHECK(l.bounds().h == 20 + 4);  // the image on the baseline, plus the text's descent
    const auto drawsCoin = [&] {
        for (const auto& c : fx.renderer.renderCalls.back()[0].drawList.commands)
            if (c.texture == wb::TextureId{77}) return true;
        return false;
    };
    CHECK_FALSE(drawsCoin());  // no resolver: nothing drawn, the box kept
    fx.ctx.setTextureResolver([](std::string_view name) -> std::optional<wb::TextureRef> {
        if (name != "coin") return std::nullopt;
        return wb::TextureRef{wb::TextureId{77}, {32, 32}, {}, 1};
    });
    fx.frame();
    fx.frame();
    CHECK(drawsCoin());
    CHECK(l.bounds().w == 28);
}

TEST_CASE("a rich Label re-lays out when its rich text changes, and not when it is the same") {
    LabelFixture fx;
    wb::Label& l = fx.label;
    l.setRichText(RichText::parse("ab[size=20]cd[/size]"));
    fx.frame();
    CHECK(l.bounds().w == 36);
    // Same plain text, another size: the cache is keyed on the runs, not the plain text.
    l.setRichText(RichText::parse("ab[size=30]cd[/size]"));
    fx.frame();
    CHECK(l.bounds().w == 12 + 36);
    const std::uint64_t measures = wb::test::measureCalls();
    l.setRichText(RichText::parse("ab[size=30]cd[/size]"));
    fx.frame();
    CHECK(wb::test::measureCalls() == measures);
}

TEST_CASE("RichText::parse is linear on hostile markup") {
    // Linear, not quadratic: the time for 4n tags is compared with the time for n (best of three
    // each), so a slow machine or a sanitizer build doesn't fail it the way a fixed limit did.
    // Linear parsing gives about 4x; a quadratic one about 16x.
    using Clock = std::chrono::steady_clock;
    const auto build = [](int n) {
        std::string closes, opens, tail, pairs;
        for (int i = 0; i < n; ++i) {
            closes += "[/b]x";  // close tags with nothing open, between text
            opens += "[b]";     // n opens, then n closes of another kind
            tail += "[/i]";
            pairs += "[b]x[/b]y";  // a style change, then a merge back, every few bytes
        }
        opens += tail;
        const std::string longFont = "[font=" + std::string(300, 'f') + "]";
        return std::array<std::string, 4>{closes, opens, pairs, longFont + pairs + "[/font]"};
    };
    const auto bestSeconds = [](const std::string& m) {
        double best = 1e9;
        for (int run = 0; run < 3; ++run) {
            const auto t0 = Clock::now();
            const RichText r = RichText::parse(m);
            const auto t1 = Clock::now();
            CHECK_FALSE(r.items.empty());
            best = std::min(best, std::chrono::duration<double>(t1 - t0).count());
        }
        return best;
    };
    constexpr int n = 10000;
    const auto small = build(n);
    const auto large = build(4 * n);
    for (std::size_t i = 0; i < small.size(); ++i) {
        CAPTURE(i);
        const double a = bestSeconds(small[i]);
        const double b = bestSeconds(large[i]);
        CAPTURE(a);
        CAPTURE(b);
        CHECK(b < 10.0 * a + 0.005);  // 5 ms of slack for timer noise on tiny runs
    }
    const std::string& closes = large[0];
    const std::string& opens = large[1];
    const std::string& pairs = large[2];
    // Nothing is dropped: the unpaired tags are text.
    CHECK(RichText::parse(closes).plainText() == closes);
    CHECK(RichText::parse(opens).plainText() == opens);
    CHECK(RichText::parse(pairs).plainText().size() == 2u * 4u * n);
    // A font name over 256 bytes is not a font: the tag is text.
    const std::string longFont = "[font=" + std::string(300, 'f') + "]";
    CHECK(RichText::parse(longFont + "a[/font]").plainText() == longFont + "a[/font]");
}
