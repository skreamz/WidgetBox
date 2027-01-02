// RichText (markup, plain text) and rich text laid out by FontProvider::shapeRunsFor's default (a
// provider that does not override it: MonoTestFont) and drawn by Label.
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "bidi_support.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/rich_text.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/text_cache.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::RichText;
using wb::RichSpan;
using wb::test::bidiText;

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

TEST_CASE("the default shapeRunsFor keeps Korean words whole across runs when asked to") {
    wb::MonoTestFont mono;
    // A word, the Latin one in it and its particle in runs of their own, six cells wide.
    const wb::TextRun runs[] = {textRun("\uAC00 \uB098\uB2E4"), textRun("API"), textRun("\uB97C \uBC14")};
    wb::TextOptions o = wrapAt(36);
    CHECK(linesOf(mono.shapeRunsFor(runs, 1, o)) == std::vector<int>{0, 0, 0, 1, 1, 1, 1, 1});
    o.keepKoreanWords = true;
    CHECK(linesOf(mono.shapeRunsFor(runs, 1, o)) == std::vector<int>{0, 1, 1, 1, 1, 1, 1, 2});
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

namespace {

// The left edges of the quads with their characters, from left to right.
std::vector<std::pair<char, float>> placed(std::string_view text, const wb::GlyphRun& g) {
    std::vector<std::pair<char, float>> out;
    for (std::size_t i = 0; i < g.dst.size(); ++i)
        out.push_back({wb::test::bidiChar(text, g.clusters[i]), g.dst[i].x});
    std::ranges::stable_sort(out, {}, &std::pair<char, float>::second);
    return out;
}

// A provider from before CaretStop::before: family-only calls, a cell of `size` per code point, options
// ignored. What it does with Hebrew is up to `order`.
struct OldProvider : wb::FontProvider {
    enum class Order {
        Cells,     // left to right, as MonoTestFont was
        Reversed,  // right to left, blanks at the end left out of the quads, as FontSystem was
        Runs,      // each Hebrew word reversed where it stands, the words left to right
    };
    Order order = Order::Cells;

    struct Cell {
        std::uint32_t byte;
        float x;
        bool rtl, blank;
    };
    std::vector<Cell> cells(std::string_view s, float size) const {
        std::vector<Cell> out;
        bool any = false;
        for (std::size_t i = 0; i < s.size();) {
            const auto at = static_cast<std::uint32_t>(i);
            const char32_t cp = wb::detail::decodeUtf8(s, i);
            const bool heb = cp >= 0x5D0 && cp <= 0x5EA;
            any = any || heb;
            out.push_back({at, static_cast<float>(out.size()) * size, heb && order != Order::Cells, cp == U' '});
        }
        if (order == Order::Reversed && any)
            for (std::size_t k = 0; k < out.size(); ++k) {
                out[k].x = static_cast<float>(out.size() - 1 - k) * size;
                out[k].rtl = true;
            }
        if (order == Order::Runs)
            for (std::size_t a = 0; a < out.size(); ++a) {
                std::size_t b = a;
                while (b < out.size() && out[b].rtl) ++b;
                for (std::size_t k = a; k < b; ++k) out[k].x = static_cast<float>(a + b - 1 - k) * size;
                if (b > a) a = b - 1;
            }
        return out;
    }
    wb::FontMetrics metrics(std::string_view, float size, float) override {
        return {0.8f * size, 0.2f * size, 1.2f * size};
    }
    wb::Size measure(std::string_view s, std::string_view family, float size, float scale,
                     const wb::TextOptions& o) override {
        return shape(s, family, size, scale, o).size;
    }
    wb::GlyphRun shape(std::string_view s, std::string_view, float size, float, const wb::TextOptions&) override {
        wb::GlyphRun r;
        r.atlas = wb::TextureId{1};
        std::vector<Cell> c = cells(s, size);
        while (order == Order::Reversed && !c.empty() && c.back().blank && c.back().rtl) c.pop_back();
        float left = 0;
        if (order == Order::Reversed && !c.empty() && c.back().rtl) left = c.back().x;
        std::ranges::sort(c, {}, &Cell::x);
        for (const Cell& k : c) {
            r.size.w = std::max(r.size.w, k.x - left + size);
            if (k.blank) continue;
            r.dst.push_back({k.x - left, 0, size, size});
            r.uv.push_back({0, 0, 1, 1});
            r.clusters.push_back(k.byte);
        }
        r.size.h = 1.2f * size;
        r.lineCount = 1;
        return r;
    }
    std::vector<wb::CaretStop> caretStops(std::string_view s, std::string_view, float size, float) override {
        const std::vector<Cell> c = cells(s, size);
        std::vector<wb::CaretStop> out;
        for (const Cell& k : c) out.push_back({k.byte, k.rtl ? k.x + size : k.x});
        const float end = c.empty() ? 0.0f : c.back().rtl ? c.back().x : c.back().x + size;
        out.push_back({static_cast<std::uint32_t>(s.size()), end});
        return out;
    }
};

}  // namespace

TEST_CASE("the default shapeRunsFor puts quads where the stops are, blanks included") {
    wb::MonoTestFont f;
    const std::string ab = bidiText("AB "), all = ab + "cd";
    const wb::TextRun runs[] = {textRun(ab), textRun("cd")};
    using Placed = std::vector<std::pair<char, float>>;
    // Right to left: "cd" at the left, the blank, then the Hebrew word.
    CHECK(placed(all, f.shapeRunsFor(runs, 1, {})) == Placed{{'c', 0.f}, {'d', 6.f}, {'B', 18.f}, {'A', 24.f}});
    wb::TextOptions ltr;
    ltr.direction = wb::TextDirection::LeftToRight;
    CHECK(placed(all, f.shapeRunsFor(runs, 1, ltr)) == Placed{{'B', 0.f}, {'A', 6.f}, {'c', 18.f}, {'d', 24.f}});
    CHECK(f.shapeRunsFor(runs, 1, {}).size.w == 30);
}

TEST_CASE("the default shapeRunsFor: runs cut anywhere are laid out as their text in one") {
    wb::MonoTestFont f;
    std::mt19937 rng(3);
    const std::vector<std::string> parts = {"A", "B", "C", "a", "b", " ", " ", "1", "23", "(", ")", ".", "\n", "-", "/",
                                            "\u200F", "\u202E", "\u202C", "\u2067", "\u2069", "\u0627", "\u0661",
                                            "\u4E2D", "\u3002", "\u0E01", "\u0301", "\U0001F3FD"};
    int withItems = 0;
    for (int n = 0; n < 1500; ++n) {
        // Runs of text and items; `all` has U+FFFC for each item, which is what the rules take it for.
        std::vector<std::string> texts(1 + rng() % 6);
        std::vector<std::uint32_t> itemAt;  // bytes of `all`
        std::vector<bool> isItem;
        std::string raw, all;
        for (std::string& t : texts) {
            isItem.push_back(!isItem.empty() && rng() % 4 == 0);
            if (isItem.back()) {
                itemAt.push_back(static_cast<std::uint32_t>(all.size()));
                raw += "[]";
                all += "\uFFFC";
                continue;
            }
            for (std::size_t k = rng() % 6; k > 0; --k) t += parts[rng() % parts.size()];
            raw += "[" + t + "]";
            t = bidiText(t);
            all += t;
        }
        if (texts[0].empty()) continue;  // an ellipsis takes its font from a run of text
        std::vector<wb::TextRun> runs;
        for (std::size_t r = 0; r < texts.size(); ++r) runs.push_back(isItem[r] ? item({6, 8}) : textRun(texts[r]));
        wb::TextOptions o;
        if (rng() % 3 != 0) o.maxWidth = 6 * static_cast<float>(rng() % 13);
        o.wrap = rng() % 2 == 0;
        o.elide = !o.wrap;
        o.direction = static_cast<wb::TextDirection>(rng() % 3);
        o.singleRun = rng() % 5 == 0;
        CAPTURE(raw);
        CAPTURE(o.maxWidth);
        CAPTURE(o.wrap);
        CAPTURE(static_cast<int>(o.direction));
        CAPTURE(o.singleRun);
        const wb::GlyphRun rich = f.shapeRunsFor(runs, 1, o), plain = f.shapeFor(all, {"x"}, 10, 1, o);
        CHECK(rich.lineCount == plain.lineCount);
        CHECK(rich.elided == plain.elided);
        CHECK(rich.size.w == doctest::Approx(plain.size.w).epsilon(0.001));
        // An item that is shown is a box where the plain text has its character's quad. One that was
        // dropped can be what the ellipsis names. A line of items alone is lower than one with text.
        std::vector<bool> shown(itemAt.size());
        for (std::size_t r = 0, k = 0; r < texts.size(); ++r)
            if (isItem[r]) shown[k++] = std::ranges::contains(rich.inlineBoxes, r, &wb::InlineBox::run);
        std::vector<std::uint32_t> clusters;
        std::vector<wb::Rect> dst;
        std::vector<float> boxes(itemAt.size());
        for (std::size_t i = 0; i < plain.dst.size(); ++i) {
            const auto it = std::ranges::lower_bound(itemAt, plain.clusters[i]);
            const auto k = static_cast<std::size_t>(it - itemAt.begin());
            if (it != itemAt.end() && *it == plain.clusters[i] && shown[k]) {
                boxes[k] = plain.dst[i].x;
                continue;
            }
            clusters.push_back(plain.clusters[i] - 3 * static_cast<std::uint32_t>(k));
            dst.push_back(plain.dst[i]);
        }
        REQUIRE(rich.clusters == clusters);
        for (std::size_t i = 0; i < rich.dst.size(); ++i) {
            CHECK(std::fabs(rich.dst[i].x - dst[i].x) < 0.01f);
            if (itemAt.empty()) CHECK(std::fabs(rich.dst[i].y - dst[i].y) < 0.01f);
        }
        std::size_t box = 0;
        for (std::size_t k = 0; k < itemAt.size(); ++k)
            if (shown[k]) CHECK(std::fabs(rich.inlineBoxes[box++].rect.x - boxes[k]) < 0.01f);
        withItems += box > 0;
    }
    CHECK(withItems > 200);
}

TEST_CASE("the default shapeRunsFor: a line is as tall as its ellipsis") {
    wb::MonoTestFont f;
    // The item does not fit, so the first line shows the ellipsis alone.
    const wb::TextRun runs[] = {item({100, 4}), textRun("\nab")};
    const wb::GlyphRun g = f.shapeRunsFor(runs, 1, {.maxWidth = 30, .elide = true});
    REQUIRE(g.clusters == std::vector<std::uint32_t>{0, 1, 2});
    CHECK(g.dst[0].y == 0);
    CHECK(g.dst[1].y == g.dst[0].h);
    CHECK(g.size.h == 24);
}

TEST_CASE("the default shapeRunsFor asks for letter spacing in the text's own font") {
    // A provider with one font, whose family it must be asked for.
    struct OneFamily : wb::MonoTestFont {
        std::vector<wb::CaretStop> caretStopsFor(std::string_view s, const wb::FontKey& font, float size, float scale,
                                                 const wb::TextOptions& o) override {
            std::vector<wb::CaretStop> out = MonoTestFont::caretStopsFor(s, font, size, scale, o);
            if (font.family != "x" || size != 10) return {{0, 0, 0}, {static_cast<std::uint32_t>(s.size()), 0, 0}};
            const bool rtl = out.front().rtl;
            const auto n = static_cast<float>(out.size() - 1);
            for (std::size_t i = 0; i < out.size(); ++i) {
                const float gaps = o.letterSpacing * std::min(static_cast<float>(i), n - 1);
                out[i].x += rtl ? o.letterSpacing * (n - 1) - gaps : gaps;
                out[i].before = out[i].x;
            }
            return out;
        }
    } f;
    const std::string text = bidiText("AB c");
    const wb::TextRun runs[] = {textRun(text)};
    // "c" at the left, the blank, then two Hebrew letters: three gaps.
    CHECK(f.shapeRunsFor(runs, 1, {.letterSpacing = 2}).size.w == 4 * 6 + 3 * 2);
}

TEST_CASE("the default shapeRunsFor with a provider that knows nothing of direction") {
    using Order = OldProvider::Order;
    OldProvider f;
    const auto chars = [&](const std::vector<std::string>& texts, const wb::TextOptions& o) {
        std::string all;
        std::vector<wb::TextRun> runs;
        for (const std::string& t : texts) {
            runs.push_back(textRun(t));
            all += t;
        }
        std::string out;
        for (const auto& [c, x] : placed(all, f.shapeRunsFor(runs, 1, o))) out.push_back(c);
        return out;
    };
    // The blank that such a provider leaves out of its quads keeps its room.
    f.order = Order::Reversed;
    const std::string ab = bidiText("AB "), all = ab + "cd";
    const wb::TextRun two[] = {textRun(ab), textRun("cd")};
    using Placed = std::vector<std::pair<char, float>>;
    CHECK(placed(all, f.shapeRunsFor(two, 1, {})) == Placed{{'c', 0.f}, {'d', 10.f}, {'B', 30.f}, {'A', 40.f}});
    CHECK(chars({bidiText("ab C"), bidiText("D ef")}, {}) == "abDCef");

    // Whatever it does with Hebrew, every glyph is there once and none lies on another.
    std::mt19937 rng(9);
    const std::vector<std::string> parts = {"A", "B", "C", "a", "b", " ", " ", "1", "(", ".", "\u202D", "\u202E"};
    for (int n = 0; n < 900; ++n) {
        f.order = static_cast<Order>(n % 3);
        std::vector<std::string> texts(1 + rng() % 4);
        std::string raw;
        std::size_t ink = 0;
        for (std::string& t : texts) {
            for (std::size_t k = 1 + rng() % 6; k > 0; --k) {
                const std::string& p = parts[rng() % parts.size()];
                t += p;
                ink += p != " ";
            }
            raw += "[" + t + "]";
            t = bidiText(t);
        }
        std::vector<wb::TextRun> runs;
        for (const std::string& t : texts) runs.push_back(textRun(t));
        wb::TextOptions o;
        o.wrap = rng() % 2 == 0;
        if (o.wrap) o.maxWidth = 25 + static_cast<float>(rng() % 60);
        if (rng() % 3 == 0) o.letterSpacing = 3;  // it ignores this one too
        o.direction = static_cast<wb::TextDirection>(rng() % 3);
        CAPTURE(raw);
        CAPTURE(n % 3);
        CAPTURE(o.maxWidth);
        CAPTURE(o.letterSpacing);
        CAPTURE(static_cast<int>(o.direction));
        const wb::GlyphRun g = f.shapeRunsFor(runs, 1, o);
        CHECK(g.dst.size() == ink);
        for (std::size_t i = 0; i < g.dst.size(); ++i) {
            CHECK(g.dst[i].x > -0.01f);
            for (std::size_t j = 0; j < i; ++j)
                if (g.dst[i].y == g.dst[j].y) CHECK(std::fabs(g.dst[i].x - g.dst[j].x) > 9.9f);
        }
    }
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

// A quadratic parse of 40000 tags takes far longer; a linear one well under a second, or a few
// seconds under a sanitizer (CI's thread-sanitizer job took 4.4 s), which gets a looser limit.
#if defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__)
#define WB_TEST_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer) || __has_feature(address_sanitizer)
#define WB_TEST_SANITIZED 1
#endif
#endif
#if defined(WB_TEST_SANITIZED)
constexpr double kLinearParseLimit = 15.0;
#else
constexpr double kLinearParseLimit = 1.0;
#endif

TEST_CASE("RichText::parse is linear on hostile markup") {
    using Clock = std::chrono::steady_clock;
    const auto seconds = [](Clock::time_point a, Clock::time_point b) {
        return std::chrono::duration<double>(b - a).count();
    };
    constexpr int n = 40000;
    std::string closes, opens, tail, pairs;
    for (int i = 0; i < n; ++i) {
        closes += "[/b]x";  // close tags with nothing open, between text
        opens += "[b]";     // 40000 opens, then 40000 closes of another kind
        tail += "[/i]";
        pairs += "[b]x[/b]y";  // a style change, then a merge back, every few bytes
    }
    opens += tail;
    const std::string longFont = "[font=" + std::string(300, 'f') + "]";
    const std::string fonts = longFont + pairs + "[/font]";
    const std::string* const hostile[] = {&closes, &opens, &pairs, &fonts};
    for (const std::string* m : hostile) {
        CAPTURE(m->size());
        const auto t0 = Clock::now();
        const RichText r = RichText::parse(*m);
        const auto t1 = Clock::now();
        CHECK(seconds(t0, t1) < kLinearParseLimit);
        CHECK_FALSE(r.items.empty());
    }
    // Nothing is dropped: the unpaired tags are text.
    CHECK(RichText::parse(closes).plainText() == closes);
    CHECK(RichText::parse(opens).plainText() == opens);
    CHECK(RichText::parse(pairs).plainText().size() == 2u * n);
    // A font name over 256 bytes is not a font: the tag is text.
    CHECK(RichText::parse(longFont + "a[/font]").plainText() == longFont + "a[/font]");
}

// ---- Shrink to fit ----

namespace {
struct Extent {
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    wb::Size size() const { return {x1 - x0, y1 - y0}; }
};
// The quads of `dl` on `texture`, in order.
std::vector<Extent> quadsOn(const wb::DrawList& dl, wb::TextureId texture) {
    std::vector<Extent> out;
    for (const auto& c : dl.commands) {
        if (c.texture != texture) continue;
        for (unsigned q = 0; q + 6 <= c.indexCount; q += 6) {
            Extent e;
            for (unsigned i = 0; i < 6; ++i) {
                const wb::Vec2 v = dl.vertices[dl.indices[c.indexOffset + q + i]].pos;
                e.x0 = std::min(e.x0, v.x);
                e.y0 = std::min(e.y0, v.y);
                e.x1 = std::max(e.x1, v.x);
                e.y1 = std::max(e.y1, v.y);
            }
            out.push_back(e);
        }
    }
    return out;
}

// A rich Label of font size 20 without padding, 300 high and as wide as `width` says.
struct ShrinkingRich {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{800, 400}});
    wb::Label& l = win.root().add<wb::Canvas>().add<wb::Label>("");
    explicit ShrinkingRich(RichText t) {
        l.setStylePatch(wb::StylePatch{.padding = wb::Insets{}, .fontSize = 20});
        l.setRichText(std::move(t)).setShrinkToFit(5);
    }
    const wb::DrawList& draw(float width, float height = 300) {
        l.layout().offsets = wb::Insets{0, 0, width, height};
        ctx.update(0);
        return ctx.paintWindow(win);
    }
};
}  // namespace

TEST_CASE("rich text shrinks as a whole, images included") {
    constexpr wb::TextureId coin{55};
    RichText t;
    t.items.push_back(plain("abcd"));
    RichSpan big = plain("ef");
    big.size = 40.f;
    big.underline = true;
    t.items.push_back(big);
    t.items.push_back(wb::InlineImage{"coin", {24, 12}});
    ShrinkingRich s(t);
    s.ctx.setTextureResolver([&](std::string_view) { return std::optional(wb::TextureRef{coin, {24, 12}, {}}); });
    // 48 + 48 + 24 wide.
    CHECK(s.l.measure({800, 400}).w == doctest::Approx(120));
    for (const auto& [width, factor] : {std::pair{200.f, 1.f}, std::pair{120.f, 1.f}, std::pair{61.f, 0.5f},
                                        std::pair{60.f, 0.5f}, std::pair{90.f, 0.75f}, std::pair{10.f, 0.25f}}) {
        CAPTURE(width);
        s.draw(width);
        const wb::DrawList& dl = s.draw(width);  // the image's texture is known now
        const auto glyphs = quadsOn(dl, wb::TextureId{1});
        REQUIRE(glyphs.size() == 6);
        CHECK(glyphs[0].size().h == doctest::Approx(24 * factor).epsilon(0.05));
        CHECK(glyphs[4].size().h == doctest::Approx(48 * factor).epsilon(0.05));
        const auto images = quadsOn(dl, coin);
        REQUIRE(images.size() == 1);
        CHECK(images[0].size().w == doctest::Approx(24 * factor));
        CHECK(images[0].size().h == doctest::Approx(12 * factor));
        CHECK(images[0].x0 == doctest::Approx(96 * factor));
        CHECK(s.l.measure({800, 400}).w == doctest::Approx(120));
    }
}

TEST_CASE("a shrunk rich label's underline is as long as its words") {
    RichText t;
    RichSpan u = plain("abcdefghij");
    u.underline = true;
    t.items.push_back(u);
    ShrinkingRich s(t);
    s.draw(60);
    const wb::DrawList& dl = s.draw(60);
    float right = 0;
    for (const auto& v : dl.vertices) right = std::max(right, v.pos.x);
    CHECK(right == doctest::Approx(60).epsilon(0.02));
    CHECK(quadsOn(dl, wb::TextureId{1}).front().size().h == doctest::Approx(12).epsilon(0.05));
}

TEST_CASE("a prompt shrinks with the rich text around it") {
    RichText t;
    t.items.push_back(plain("press "));
    t.items.push_back(wb::InlinePrompt{*wb::Shortcut::parse("Ctrl+S")});
    t.items.push_back(plain(" now"));
    ShrinkingRich s(t);
    const float full = s.l.measure({800, 400}).w;
    REQUIRE(full > 120);
    const auto right = [&](const wb::DrawList& dl) {
        float x = 0;
        for (const auto& v : dl.vertices) x = std::max(x, v.pos.x);
        return x;
    };
    CHECK(right(s.draw(full)) == doctest::Approx(full).epsilon(0.01));
    const std::size_t quads = quadsOn(s.draw(full), wb::TextureId{1}).size();
    const wb::DrawList half = s.draw(full / 2);
    CHECK(right(half) == doctest::Approx(full / 2).epsilon(0.02));
    CHECK(quadsOn(half, wb::TextureId{1}).size() == quads);
    CHECK(s.l.text().starts_with("press "));
}

TEST_CASE("wrapped rich text shrinks to its height, its line limit and its widest piece") {
    RichText t;
    t.items.push_back(plain("aaaa aa"));
    t.items.push_back(plain("aa aaaa aaaa"));
    ShrinkingRich s(t);
    s.l.setWrap(true);
    const auto size = [&](float w, float h) { return quadsOn(s.draw(w, h), wb::TextureId{1}).front().size().h / 1.2f; };
    CHECK(size(110, 48) == doctest::Approx(20).epsilon(0.03));
    CHECK(size(110, 23) == doctest::Approx(9.5f).epsilon(0.03));
    CHECK(size(36, 300) == doctest::Approx(15).epsilon(0.03));  // a word over two spans
    s.l.setMaxLines(1);
    CHECK(size(110, 300) == doctest::Approx(9.5f).epsilon(0.03));
    s.l.setMaxLines(0);
    CHECK(size(110, 300) == doctest::Approx(20).epsilon(0.03));
}
