// Marks that reach into the line above or below (an Arabic letter's dots, a Vietnamese accent) in plain
// text of several lines: each stays with its letter, whatever its height.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

using doctest::Approx;
using wb::Align;
using wb::LayoutDirection;
using wb::Rect;

// Never inlined, so gcc -O3 does not devirtualize speculatively (see tests/core/test_hud.cpp).
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

// Hebrew letters, two bytes each. The font below gives Zayin and Het the marks of j and i.
#define WB_ALEF "\xD7\x90"
#define WB_ZAYIN "\xD7\x96"
#define WB_HET "\xD7\x97"

// MonoTestFont with a mark of its own under every j, whose middle is in the next line, and one over every i,
// whose middle is in the line before. It knows line heights. A quad's uv.x is its byte, and a mark's has
// kMark more.
class MarkFont : public wb::MonoTestFont {
public:
    static constexpr float kFirst = 1000, kMark = 5000;  // a picture's uv are 0 to 1
    static constexpr float kIndent = 4;                  // of a mark in its letter's cell
    enum class Lines { Told, NotTold, Stale, Unsorted };
    Lines lines = Lines::Told;

    WB_TEST_NOINLINE wb::GlyphRun shape(std::string_view t, std::string_view family, float size, float scale,
                                        const wb::TextOptions& o) override {
        const wb::GlyphRun cells = MonoTestFont::shape(t, family, size, scale, o);
        const float fontLine = 1.2f * size, pitch = o.lineHeight > 0 ? fontLine * o.lineHeight : fontLine;
        wb::GlyphRun run = cells;
        run.dst.clear();
        run.uv.clear();
        run.clusters.clear();
        run.lines.assign(static_cast<std::size_t>(cells.lineCount), {});
        const auto add = [&](Rect d, std::uint32_t byte, float mark) {
            run.dst.push_back(d);
            run.uv.push_back({kFirst + mark + static_cast<float>(byte), 0, 0, 0});
            run.clusters.push_back(byte);
        };
        for (std::size_t i = 0; i < cells.dst.size(); ++i) {
            const auto line = static_cast<std::size_t>(std::lround(cells.dst[i].y / fontLine));
            const float top = static_cast<float>(line) * pitch;
            Rect d = cells.dst[i];
            d.y = top + (pitch - fontLine) / 2;
            const std::uint32_t byte = cells.clusters[i];
            add(d, byte, 0);
            const std::string_view at = t.substr(byte);
            if (at.starts_with("j") || at.starts_with(WB_ZAYIN)) add({d.x + kIndent, top + pitch + 1, 4, 4}, byte, kMark);
            if (at.starts_with("i") || at.starts_with(WB_HET)) add({d.x + kIndent, top - 5, 4, 4}, byte, kMark);
            run.lines[line].glyphEnd = static_cast<std::uint32_t>(run.dst.size());
        }
        for (std::size_t l = 1; l < run.lines.size(); ++l)
            run.lines[l].glyphEnd = std::max(run.lines[l].glyphEnd, run.lines[l - 1].glyphEnd);
        if (lines == Lines::NotTold) run.lines.clear();
        if (lines == Lines::Stale) run.lines.back().glyphEnd += 7;
        if (lines == Lines::Unsorted) run.lines.front().glyphEnd = run.lines.back().glyphEnd + 1;
        run.size.h = pitch * static_cast<float>(run.lineCount);
        return run;
    }
};

struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    MarkFont* font = nullptr;
    explicit Fixture(LayoutDirection d) : win(ctx.createWindow({.size = {400, 300}})) {
        auto own = std::make_unique<MarkFont>();
        font = own.get();
        ctx.setFontProvider(std::move(own));
        ctx.setLayoutDirection(d);
    }
    // At r, with text of 12 x 24 cells and no padding.
    wb::Label& label(Rect r, std::string text, Align a, wb::StylePatch patch = {}) {
        auto& l = win.root().add<wb::Canvas>().add<wb::Label>(std::move(text));
        l.layout().offsets = {r.x, r.y, 0, 0};
        l.layout().preferred = wb::Size{r.w, r.h};
        patch.padding = wb::Insets{};
        patch.fontSize = 20;
        l.setStylePatch(patch);
        l.setTextAlign(a);
        return l;
    }
    // Where the quads are, by their uv.x without kFirst: of text in `color` when one is given.
    std::map<int, Rect> quads(const wb::Color* color = nullptr) {
        ctx.update(0);
        const wb::DrawList& dl = ctx.paintWindow(win);
        std::map<int, Rect> out;
        for (const wb::DrawCmd& c : dl.commands)
            for (std::uint32_t i = c.indexOffset; i + 6 <= c.indexOffset + c.indexCount; i += 6) {
                const auto &a = dl.vertices[dl.indices[i]], &b = dl.vertices[dl.indices[i + 2]];
                if (a.uv.x < MarkFont::kFirst || (color && a.color != color->packABGR())) continue;
                out[static_cast<int>(a.uv.x - MarkFont::kFirst)] = {a.pos.x, a.pos.y, b.pos.x - a.pos.x,
                                                                   b.pos.y - a.pos.y};
            }
        return out;
    }
};

constexpr int kMark = static_cast<int>(MarkFont::kMark);

// Three lines of 4, 2 and 4 letters in a box of 5: a mark of the first and one of the last reach into the
// second. `first`, `second` and `third` are the bytes of each line's leftmost letter.
struct Sample {
    std::string text;
    int first, second, third;
    int low, high;  // the letters with the marks
};
const Sample kLatin{"abcj ef iabc", 0, 5, 8, 3, 8};
const Sample kHebrew{WB_ZAYIN WB_ALEF WB_ALEF WB_ALEF " " WB_ALEF WB_ALEF " " WB_ALEF WB_ALEF WB_ALEF WB_HET, 6, 11, 20, 0, 20};

// The fraction of the free room before a text aligned `a` in a layout from `d`.
float before(Align a, LayoutDirection d) {
    if (a == Align::Center) return 0.5f;
    return (a == Align::End) == (d == LayoutDirection::LeftToRight) ? 1.f : 0.f;
}

}  // namespace

TEST_CASE("wrapped marks: each goes with its letter, and widens no other line") {
    for (const LayoutDirection d : {LayoutDirection::LeftToRight, LayoutDirection::RightToLeft})
        for (const Align a : {Align::Start, Align::Center, Align::End, Align::Fill})
            for (const Sample* s : {&kLatin, &kHebrew})
                for (const float lineHeight : {0.f, 0.75f, 1.f, 1.25f}) {
                    CAPTURE(static_cast<int>(d));
                    CAPTURE(static_cast<int>(a));
                    CAPTURE(s->text);
                    CAPTURE(lineHeight);
                    Fixture f(d);
                    f.label({40, 20, 60, 120}, s->text, a, {.lineHeight = lineHeight}).setWrap(true);
                    const auto q = f.quads();
                    REQUIRE(q.size() == 12);
                    const float at = before(a, d);
                    CHECK(q.at(s->first).x == Approx(40 + 12 * at));
                    CHECK(q.at(s->second).x == Approx(40 + 36 * at));
                    CHECK(q.at(s->third).x == Approx(40 + 12 * at));
                    for (const int letter : {s->low, s->high})
                        CHECK(q.at(kMark + letter).x == Approx(q.at(letter).x + MarkFont::kIndent));
                }
}

TEST_CASE("wrapped marks: a shadow keeps them too") {
    const wb::Color shadow{0, 0, 200, 255};
    Fixture f(LayoutDirection::LeftToRight);
    f.label({40, 20, 60, 120}, kLatin.text, Align::Center, {.textShadow = wb::TextShadow{{3, 5}, 0, shadow}})
        .setWrap(true);
    const auto under = f.quads(&shadow);
    REQUIRE(under.size() == 12);
    CHECK(under.at(5).x == Approx(40 + 18 + 3));
    CHECK(under.at(kMark + 3).x == Approx(under.at(3).x + MarkFont::kIndent));
    CHECK(under.at(kMark + 8).x == Approx(under.at(8).x + MarkFont::kIndent));
}

TEST_CASE("wrapped marks: a line too wide for its box shows its start though a mark of another reaches into it") {
    // The short Hebrew line holds the mark of the long English one before it.
    Fixture f(LayoutDirection::LeftToRight);
    f.label({100, 20, 60, 120}, "abcdefgj\n" WB_ALEF WB_ALEF "\nab", Align::Start);
    const auto q = f.quads();
    CHECK(q.at(0).x == Approx(100));
    CHECK(q.at(kMark + 7).x == Approx(100 + 84 + MarkFont::kIndent));
    CHECK(q.at(11).x == Approx(100));  // it fits, so it stays at the left
    CHECK(q.at(9).x == Approx(112));
}

TEST_CASE("wrapped marks: a font provider that tells no lines, or wrong ones, has its text placed by height") {
    for (const auto lines : {MarkFont::Lines::NotTold, MarkFont::Lines::Stale, MarkFont::Lines::Unsorted})
        for (const Align a : {Align::Center, Align::End}) {
            CAPTURE(static_cast<int>(lines));
            CAPTURE(static_cast<int>(a));
            Fixture f(LayoutDirection::LeftToRight);
            f.font->lines = lines;
            f.label({40, 20, 60, 120}, "abcj ef\n\nabc", a).setWrap(true);
            const auto q = f.quads();
            const float at = before(a, LayoutDirection::LeftToRight);
            CHECK(q.at(0).x == Approx(40 + 12 * at));
            // The mark of the j is in the second line by its height: that line is as wide as it reaches, and
            // takes it along.
            CHECK(q.at(5).x == Approx(40 + 16 * at));
            CHECK(q.at(kMark + 3).x == Approx(40 + 36 + MarkFont::kIndent + 16 * at));
            CHECK(q.at(9).x == Approx(40 + 24 * at));
        }
}

TEST_CASE("wrapped marks: the default maxLines keeps each with its line") {
    MarkFont font;
    wb::FontProvider& f = font;
    // "aj", "ib", "ef": cells of 6 x 12, three to a line.
    const wb::TextOptions o{.maxWidth = 18, .wrap = true, .maxLines = 2};
    const wb::GlyphRun r = f.shapeFor("aj ib ef", {"x"}, 10, 1, o);
    CHECK(r.lineCount == 2);
    CHECK(r.clusters == std::vector<std::uint32_t>{0, 1, 1, 3, 3, 4, 5});
    CHECK(r.size == wb::Size{18, 24});
    CHECK(r.size == f.measureFor("aj ib ef", {"x"}, 10, 1, o));
    REQUIRE(r.lines.size() == 2);
    CHECK(r.lines[0].glyphEnd == 3);
    CHECK(r.lines[1].glyphEnd == 7);
    // Without lines the heights decide, and the run tells none either.
    font.lines = MarkFont::Lines::NotTold;
    const wb::GlyphRun n = f.shapeFor("ab ab ef", {"x"}, 10, 1, o);
    CHECK(n.clusters == std::vector<std::uint32_t>{0, 1, 3, 4, 5});
    CHECK(n.lines.empty());
    font.lines = MarkFont::Lines::Unsorted;
    CHECK(f.shapeFor("ab ab ef", {"x"}, 10, 1, o).clusters == n.clusters);
}

TEST_CASE("wrapped marks: MonoTestFont tells the lines of plain text as of rich text") {
    wb::MonoTestFont font;
    wb::FontProvider& f = font;
    const float unbounded = std::numeric_limits<float>::infinity();
    for (const std::string text :
         {"ab", "ab  ", "abcd ef  gh", "a\n\n bc \n", "\n", "abcdefgh\nij", "ab " WB_ALEF WB_ALEF " cd\n" WB_ALEF " ab",
          WB_ALEF WB_ALEF WB_ALEF WB_ALEF WB_ALEF " 12\n\nab"})
        for (const wb::TextOptions& o :
             {wb::TextOptions{}, wb::TextOptions{.maxWidth = 30, .wrap = true}, wb::TextOptions{.maxWidth = 24, .elide = true},
              wb::TextOptions{.maxWidth = 30, .wrap = true, .maxLines = 2}, wb::TextOptions{.maxWidth = unbounded, .maxLines = 1}}) {
            CAPTURE(text);
            CAPTURE(o.maxWidth);
            CAPTURE(o.maxLines);
            const wb::GlyphRun plain = f.shapeFor(text, {"x"}, 10, 1, o);
            const wb::TextRun run{.utf8 = text, .font = {"x"}, .size = 10};
            const wb::GlyphRun rich = f.shapeRunsFor({&run, 1}, 1, o);
            REQUIRE(plain.lines.size() == static_cast<std::size_t>(plain.lineCount));
            REQUIRE(plain.lines.size() == rich.lines.size());
            for (std::size_t l = 0; l < plain.lines.size(); ++l) {
                CAPTURE(l);
                CHECK(plain.lines[l].glyphEnd == rich.lines[l].glyphEnd);
                CHECK(plain.lines[l].width == Approx(rich.lines[l].width));
                CHECK(plain.lines[l].rightToLeft == rich.lines[l].rightToLeft);
            }
        }
}
