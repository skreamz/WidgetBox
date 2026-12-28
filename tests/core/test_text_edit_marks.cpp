// TextEdit with direction marks shown (setDirectionMarksShown): each one a box, one caret stop wide, and none
// obeyed.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bidi_support.hpp"
#include "test_support.hpp"
#include "text_edit_bidi_support.hpp"
#include "text_edit_detail.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/unicode_text.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/theme.hpp"

namespace {

using namespace wb::test::edit;
using wb::Key;
using wb::TextDirection;
using wb::TextPosition;
using wb::TextSelection;
using wb::test::bidiText;

struct Mark {
    std::string_view bytes, code;
};
constexpr std::array<Mark, 12> kMarks{{{"\xD8\x9C", "061C"},
                                       {"\xE2\x80\x8E", "200E"},
                                       {"\xE2\x80\x8F", "200F"},
                                       {"\xE2\x80\xAA", "202A"},
                                       {"\xE2\x80\xAB", "202B"},
                                       {"\xE2\x80\xAC", "202C"},
                                       {"\xE2\x80\xAD", "202D"},
                                       {"\xE2\x80\xAE", "202E"},
                                       {"\xE2\x81\xA6", "2066"},
                                       {"\xE2\x81\xA7", "2067"},
                                       {"\xE2\x81\xA8", "2068"},
                                       {"\xE2\x81\xA9", "2069"}}};

// The samples of "Trojan Source: Invisible Vulnerabilities" (Boucher and Anderson, 2021): early return, commenting
// out (two lines) and stretched string.
constexpr std::array<std::string_view, 4> kTrojan{
    "''' Subtract funds from bank account then \xE2\x81\xA7''' ;return",
    "/*\xE2\x80\xAE } \xE2\x81\xA6if (isAdmin)\xE2\x81\xA9 \xE2\x81\xA6 begin admins only */",
    "/* end admins only \xE2\x80\xAE { \xE2\x81\xA6*/",
    "if (accessLevel != \"user\xE2\x80\xAE \xE2\x81\xA6// Check if admin\xE2\x81\xA9 \xE2\x81\xA6\") {"};

struct Shown : Fix {
    explicit Shown(std::string_view text = {}, int cells = 0, TextDirection d = TextDirection::Auto, float fontSize = 0)
        : Fix(text, cells, d, fontSize) {
        te.setDirectionMarksShown(true);
        ctx.update(0);
    }
    float x(std::size_t byte, std::uint8_t side = wb::detail::kBefore) const { return Impl::xOf(line(0), byte, side); }
};

// Whether each byte of the line stands right of the one before it.
bool inByteOrder(const Fix& f) {
    const std::string s = f.te.text();
    float last = -1;
    for (std::size_t i = 0; i < s.size(); wb::detail::decodeUtf8(s, i)) {
        const float at = Impl::xOf(f.line(0), i);
        if (!(at > last)) return false;
        last = at;
    }
    return std::ranges::none_of(f.line(0).segments, [](const auto& g) { return g.rtl; });
}

// Keeps what it is asked to shape and measure.
class WatchFont : public wb::MonoTestFont {
public:
    std::vector<std::string> shaped, measured;
    wb::GlyphRun shape(std::string_view s, std::string_view family, float size, float scale,
                       const wb::TextOptions& o) override {
        shaped.emplace_back(s);
        return MonoTestFont::shape(s, family, size, scale, o);
    }
    std::vector<wb::CaretStop> caretStopsFor(std::string_view s, const wb::FontKey& font, float size, float scale,
                                             const wb::TextOptions& o) override {
        measured.emplace_back(s);
        return MonoTestFont::caretStopsFor(s, font, size, scale, o);
    }
};

// The boxes of the marks' part, as painted in one colour.
std::vector<wb::Rect> markBoxes(Fix& f, wb::Color colour) {
    std::vector<wb::Rect> out;
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    const std::uint32_t packed = colour.packABGR();
    for (const auto& cmd : dl.commands) {
        if (cmd.effect != wb::Effect::Solid) continue;
        for (std::uint32_t i = cmd.indexOffset; i + 5 < cmd.indexOffset + cmd.indexCount; i += 3) {
            const auto &a = dl.vertices[dl.indices[i]], &b = dl.vertices[dl.indices[i + 1]],
                       &c = dl.vertices[dl.indices[i + 2]];
            if (a.color != packed || b.color != packed || c.color != packed) continue;
            if (a.pos.y != b.pos.y || b.pos.x != c.pos.x || !(b.pos.x > a.pos.x) || !(c.pos.y > b.pos.y)) continue;
            out.push_back({a.pos.x, a.pos.y, b.pos.x - a.pos.x, c.pos.y - b.pos.y});
        }
    }
    return out;
}
void squareMarks(Fix& f) {
    auto th = std::make_shared<wb::Theme>(f.ctx.theme());
    th->rule({"TextEdit", "", {}, "direction-mark"},
             {.background = kMark, .border = wb::Color{0, 0, 0, 0}, .borderWidth = 0.f, .radius = 0.f});
    f.ctx.setTheme(th);
    f.ctx.update(0);
}

}  // namespace

TEST_CASE("TextEdit marks: not shown unless asked for") {
    Fix f("ab\xE2\x80\xAE" "cd");
    CHECK_FALSE(f.te.directionMarksShown());
    CHECK(Impl::xOf(f.line(0), 5) != doctest::Approx(2 * kCell + kMarkCell));
    f.te.setDirectionMarksShown(true);
    CHECK(f.te.directionMarksShown());
    f.ctx.update(0);
    CHECK(Impl::xOf(f.line(0), 5) == doctest::Approx(2 * kCell + kMarkCell));
}

TEST_CASE("TextEdit marks: published attacks show each token in its byte order") {
    for (const std::string_view s : kTrojan) {
        CAPTURE(s);
        Fix hidden;
        hidden.te.setText(s);  // as it is: its capitals are Latin
        hidden.ctx.update(0);
        CHECK_FALSE(inByteOrder(hidden));  // so the check below can fail
        for (const TextDirection d : {TextDirection::Auto, TextDirection::LeftToRight}) {
            Shown f({}, 0, d);
            f.te.setText(s);
            f.ctx.update(0);
            CHECK(inByteOrder(f));
            CHECK(placedAsPlain(f.line(0), f.te.text(), d, kCell, nullptr, kMarkCell));
        }
    }
}

TEST_CASE("TextEdit marks: each of the twelve is a small box with its code") {
    for (const Mark& m : kMarks) {
        CAPTURE(m.code);
        Shown f;
        auto font = std::make_unique<WatchFont>();
        WatchFont& watch = *font;
        f.ctx.setFontProvider(std::move(font));
        squareMarks(f);
        const float high = f.te.lineHeight();
        f.te.setText("ab" + std::string(m.bytes) + "cd");
        f.ctx.update(0);
        const std::size_t end = 2 + m.bytes.size();
        CHECK(f.x(2) == doctest::Approx(2 * kCell));
        CHECK(f.x(end) == doctest::Approx(2 * kCell + kMarkCell));
        CHECK(f.x(end + 2) == doctest::Approx(4 * kCell + kMarkCell));
        const std::vector<wb::Rect> boxes = markBoxes(f, kMark);
        REQUIRE(boxes.size() == 1);
        CHECK(boxes[0].x >= kX + 2 * kCell);
        CHECK(boxes[0].x + boxes[0].w <= kX + 2 * kCell + kMarkCell);
        CHECK(boxes[0].w > kMarkCell * 0.8f);
        CHECK(boxes[0].y >= kY);
        CHECK(boxes[0].y + boxes[0].h <= kY + kLine);
        CHECK(f.te.lineHeight() == high);
        CHECK(std::ranges::count(watch.shaped, std::string(m.code)) == 1);
        // Never the mark itself: a font may have a picture of its own for it.
        CHECK(std::ranges::none_of(watch.shaped, [&](const std::string& s) { return s.contains(m.bytes); }));
        CHECK(std::ranges::none_of(watch.measured, [&](const std::string& s) { return s.contains(m.bytes); }));
    }
}

TEST_CASE("TextEdit marks: other invisible characters are left as they are") {
    Shown f("a\xE2\x80\x8D" "b\xE2\x80\x8B" "c\xE2\x81\xA0" "d\xEF\xBB\xBF" "e");
    for (const auto& c : f.line(0).chunks) CHECK(c.mark == 0);
}

TEST_CASE("TextEdit marks: Hebrew reads right to left between its neighbours, whatever marks are there") {
    // The letters stand in one run where their bytes are, the last one leftmost.
    for (const std::string_view s : {"s = \"\xE2\x80\xAE" "SHALOM\xE2\x81\xA6\"; // x", "s = \"SHALOM\"; \xE2\x80\xAE// x",
                                     "\xE2\x81\xA7// SHALOM\xE2\x81\xA9 end", "\xE2\x80\xAA(SHALOM)\xE2\x80\xAC"}) {
        CAPTURE(s);
        Shown f(s, 0, TextDirection::LeftToRight);
        const std::string t = f.te.text();
        const std::size_t a = t.find('\xD7'), b = t.rfind('\xD7') + 2;
        REQUIRE(b - a == 12);
        const float left = f.x(b, wb::detail::kAfter);
        for (std::size_t k = 0; k < 6; ++k) {
            CAPTURE(k);
            CHECK(f.x(a + 2 * k) == doctest::Approx(left + kCell * static_cast<float>(6 - k)));
        }
        CHECK(placedAsPlain(f.line(0), t, TextDirection::LeftToRight, kCell, nullptr, kMarkCell));
        // What is before them is on their left, what is after them on their right.
        for (std::size_t i = 0; i < t.size(); wb::detail::decodeUtf8(t, i)) {
            if (i < a) CHECK(f.x(i) < left);
            if (i >= b) CHECK(f.x(i) >= left + 6 * kCell - 0.01f);
        }
    }
    // Between letters a mark goes with them, as a symbol does: D C mark B A.
    Shown f("AB\xE2\x80\xAE" "CD", 0, TextDirection::LeftToRight);
    CHECK(f.x(4) == doctest::Approx(2 * kCell + kMarkCell));
    CHECK(f.x(7) == doctest::Approx(2 * kCell));
    CHECK(f.x(0) == doctest::Approx(4 * kCell + kMarkCell));
}

namespace {
void compareMarkedLines(unsigned seed, int count) {
    std::mt19937 rng(seed);
    Shown wrapped("", 14, TextDirection::Auto, kEvenSize), wide("", 0, TextDirection::Auto, kEvenSize);
    const auto layer = wrapped.te.spanLayer("s", 1);
    const std::uint16_t family = wrapped.te.spanClass("fam");
    wrapped.te.setSpanStyle("fam", wb::TextSpanStyle{.fontFamily = "Other"});
    std::size_t marks = 0;
    for (int i = 0; i < count; ++i) {
        std::string s;
        for (std::size_t n = 1 + rng() % 12; n > 0; --n) {
            s += randomLine(rng, rng() % 4);
            if (rng() % 3 == 0) s += kMarks[rng() % kMarks.size()].bytes;
        }
        CAPTURE(s);
        const TextDirection d = std::array{TextDirection::Auto, TextDirection::LeftToRight,
                                           TextDirection::RightToLeft}[rng() % 3];
        Shown& f = rng() % 3 == 0 ? wide : wrapped;
        f.te.setTextDirection(d);
        f.te.setText(s);
        if (&f == &wrapped && rng() % 2 == 0 && s.size() > 4) {
            const auto a = static_cast<std::uint32_t>(rng() % s.size()), b = static_cast<std::uint32_t>(rng() % s.size());
            const wb::TextSpan span{std::min(a, b), std::max(a, b), family};
            f.te.setLineSpans(layer, 0, std::span<const wb::TextSpan>(&span, 1));
        }
        f.ctx.update(0);
        REQUIRE(placedAsPlain(f.line(0), f.te.text(), d, kEven, nullptr, kMarkEven));
        for (const auto& c : f.line(0).chunks) {
            marks += c.mark != 0;
            if (c.mark != 0) REQUIRE(c.stops.size() == 2);
        }
    }
    CHECK(marks > static_cast<std::size_t>(count));
}
}  // namespace

TEST_CASE("TextEdit marks: a line is placed as one plain layout with boxes in it is") { compareMarkedLines(31, 1000); }
TEST_CASE("TextEdit marks: a line is placed as one plain layout with boxes in it is, more lines") {
    compareMarkedLines(32, 1000);
}

TEST_CASE("TextEdit marks: random edits keep it so") { editRandomly(33, 14, 60, 500, true); }
TEST_CASE("TextEdit marks: random edits keep it so without wrapping") { editRandomly(34, 0, 60, 500, true); }
TEST_CASE("TextEdit marks: random edits keep it so over several chunks") { editRandomly(35, 30, 3000, 150, true); }

TEST_CASE("TextEdit marks: at a line's ends, side by side and alone") {
    Shown f("\xE2\x80\xAE" "ab\xE2\x81\xA6\xE2\x81\xA6" "c\xE2\x80\xAC");
    CHECK(f.x(0) == 0);
    CHECK(f.x(3) == doctest::Approx(kMarkCell));
    CHECK(f.x(5) == doctest::Approx(kMarkCell + 2 * kCell));
    CHECK(f.x(8) == doctest::Approx(2 * kMarkCell + 2 * kCell));
    CHECK(f.x(11) == doctest::Approx(3 * kMarkCell + 2 * kCell));
    CHECK(f.x(15) == doctest::Approx(4 * kMarkCell + 3 * kCell));
    f.te.setText("\xE2\x80\xAE");
    f.ctx.update(0);
    CHECK(f.x(3) == doctest::Approx(kMarkCell));
    CHECK(inByteOrder(f));
}

TEST_CASE("TextEdit marks: a wrapped row counts them, and breaks where it did") {
    // Seven cells and a mark in a row of 12 cells: the next word does not fit, and no row starts at a mark
    // that belongs to the word before it.
    Shown f("abc def\xE2\x80\xAE ghi", 12);
    REQUIRE(f.line(0).rows == 2);
    CHECK(Impl::rowIn(f.line(0), 7) == 0);
    CHECK(Impl::rowIn(f.line(0), 11) == 1);
    f.te.setDirectionMarksShown(false);
    f.ctx.update(0);
    CHECK(f.line(0).rows == 1);
    // A mark that does not fit takes the word it ends to the next row.
    f.te.setDirectionMarksShown(true);
    f.te.setText("abcde fgh\xE2\x81\xA9 i");
    f.ctx.update(0);
    REQUIRE(f.line(0).rows == 2);
    CHECK(Impl::rowIn(f.line(0), 6) == 1);
    CHECK(Impl::rowIn(f.line(0), 9) == 1);
}

TEST_CASE("TextEdit marks: the caret, clicks and edits take one for the character it is") {
    Shown f("ab\xE2\x80\xAE" "cd", 0, TextDirection::LeftToRight);
    f.te.setSelection({{0, 0}, {0, 0}});
    std::vector<std::size_t> way;
    for (int i = 0; i < 5; ++i) {
        f.key(Key::Right);
        way.push_back(f.te.caret().column);
    }
    CHECK(way == std::vector<std::size_t>{1, 2, 5, 6, 7});
    way.clear();
    for (int i = 0; i < 5; ++i) {
        f.key(Key::Left);
        way.push_back(f.te.caret().column);
    }
    CHECK(way == std::vector<std::size_t>{6, 5, 2, 1, 0});
    // Its two halves.
    f.click(2 + 0.3f * kMarkCell / kCell);
    CHECK(f.te.caret().column == 2);
    CHECK(f.caretX() == doctest::Approx(2 * kCell));
    f.click(2 + 0.7f * kMarkCell / kCell);
    CHECK(f.te.caret().column == 5);
    CHECK(f.caretX() == doctest::Approx(2 * kCell + kMarkCell));
    const std::string before = f.te.text();
    f.key(Key::Backspace);
    CHECK(f.te.text() == "abcd");
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == before);
    f.te.setSelection({{0, 2}, {0, 2}});
    f.key(Key::Delete);
    CHECK(f.te.text() == "abcd");
    f.key(Key::Z, ctrl());
    // Selected and copied as itself.
    f.te.setSelection({{0, 2}, {0, 2}});
    f.key(Key::Right, shift());
    CHECK(f.te.selectedText() == "\xE2\x80\xAE");
    f.key(Key::C, ctrl());
    CHECK(f.platform.clipboard == "\xE2\x80\xAE");
    // Pasted, and found.
    f.key(Key::End);
    f.key(Key::V, ctrl());
    CHECK(f.te.text() == before + "\xE2\x80\xAE");
    CHECK(f.caretX() == doctest::Approx(4 * kCell + 2 * kMarkCell));
    f.te.setSearch("\xE2\x80\xAE", {});
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(wb::TestAccess::textEdit(f.te).find.matches.size() == 2);
}

TEST_CASE("TextEdit marks: a removed mark has no direction of its own") {
    // U+200F counts as a right-to-left letter where it is obeyed. Removed with a letter that reads right, the
    // caret stands with that letter's neighbour.
    Shown f("abc\xE2\x80\x8F" "DE", 0, TextDirection::LeftToRight);
    f.te.setSelection({{0, 2}, {0, 6}});
    f.key(Key::Backspace);
    CHECK(f.te.text() == bidiText("abDE"));
    CHECK(f.caretX() == doctest::Approx(2 * kCell));
    // The letter's neighbour is the text after it here.
    Shown g("DEb\xE2\x80\x8F" "cd", 0, TextDirection::LeftToRight);
    g.te.setSelection({{0, 4}, {0, 8}});
    g.key(Key::Backspace);
    CHECK(g.te.text() == bidiText("DEcd"));
    CHECK(g.caretX() == doctest::Approx(2 * kCell));
}

TEST_CASE("TextEdit marks: a selected one shows the selection behind it") {
    Shown f("ab\xE2\x80\xAE" "cd");
    squareMarks(f);
    f.te.setSelection({{0, 1}, {0, 6}});
    f.ctx.update(0);
    const std::vector<wb::Rect> sel = markBoxes(f, kSel), box = markBoxes(f, kMark);
    REQUIRE(sel.size() == 1);
    REQUIRE(box.size() == 1);
    CHECK(sel[0].x == doctest::Approx(kX + kCell));
    CHECK(sel[0].w == doctest::Approx(2 * kCell + kMarkCell));
    // Around it on every side, even with a box that hides what is behind it.
    CHECK(box[0].y > sel[0].y);
    CHECK(box[0].y + box[0].h < sel[0].y + sel[0].h);
    CHECK(box[0].x > kX + 2 * kCell);
    CHECK(box[0].x + box[0].w < kX + 2 * kCell + kMarkCell);
}

TEST_CASE("TextEdit marks: switched while the editor is used") {
    std::string text;
    for (int i = 0; i < 200; ++i) text += "word \xE2\x80\xAE word \xE2\x81\xA6 word \xE2\x81\xA9 word\n";
    Fix f("", 16);
    f.te.setText(text);
    f.ctx.update(0);
    f.te.setScrollOffset({0, 90 * kLine});
    f.ctx.update(0);
    const TextSelection sel{{120, 3}, {121, 8}};
    f.te.setSelection(sel);
    f.ctx.update(0);
    f.te.setScrollOffset({0, 90 * kLine});
    f.ctx.update(0);
    const TextPosition top = f.te.positionAt({kX + 1, kY + 1});
    REQUIRE(top.line > 10);
    for (const bool on : {true, false, true}) {
        CAPTURE(on);
        f.te.setDirectionMarksShown(on);
        for (int i = 0; i < 8; ++i) f.ctx.update(0);
        CHECK(f.te.positionAt({kX + 1, kY + 1}).line == top.line);
        CHECK(f.te.selections() == std::vector<TextSelection>{sel});
        // As an editor that never knew the other way.
        const auto& L = f.line(top.line);
        Fix fresh("", 16);
        fresh.te.setDirectionMarksShown(on);
        fresh.te.setText(f.te.document().text({{top.line, 0}, {top.line + 1, 0}}));
        fresh.ctx.update(0);
        CHECK(sameLayout(L, fresh.line(0)));
    }
}

TEST_CASE("TextEdit marks: the line of a composition shows them too") {
    Shown f("ab\xE2\x80\xAE" "cd", 0, TextDirection::LeftToRight);
    f.te.setSelection({{0, 6}, {0, 6}});
    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{"xy", 2, 0});
    f.ctx.update(0);
    CHECK(f.caretX() == doctest::Approx(5 * kCell + kMarkCell));
}

TEST_CASE("TextEdit marks: a provider that knows no direction shows them too") {
    class OldFont : public wb::MonoTestFont {
    public:
        std::vector<wb::CaretStop> caretStopsFor(std::string_view s, const wb::FontKey& font, float size, float scale,
                                                 const wb::TextOptions& o) override {
            std::vector<wb::CaretStop> out;
            for (const wb::CaretStop& st : MonoTestFont::caretStopsFor(s, font, size, scale, o)) out.push_back({st.byte, st.x});
            return out;
        }
    };
    Shown f;
    f.ctx.setFontProvider(std::make_unique<OldFont>());
    f.te.setText("ab\xE2\x80\xAE" "cd");
    f.ctx.update(0);
    CHECK_FALSE(f.line(0).mixed());
    CHECK(f.x(5) == doctest::Approx(2 * kCell + kMarkCell));
    f.te.document().replace({{0, 7}, {0, 7}}, "\xE2\x80\xAE" "e");
    f.ctx.update(0);
    CHECK(f.x(10) == doctest::Approx(4 * kCell + 2 * kMarkCell));
    f.ctx.paintWindow(f.win);
}

TEST_CASE("TextEdit marks: assistive technology and text() get the text as it is") {
    const std::string s = "ab\xE2\x80\xAE" "cd";
    Shown f(s);
    CHECK(f.te.text() == s);
    wb::AccessInfo info;
    f.te.describeAccessibilityInto(info);
    CHECK(info.value == s);
}

TEST_CASE("TextEdit marks: many in one line take linear time, and a label is measured and shaped once") {
    Shown f;
    auto font = std::make_unique<WatchFont>();
    WatchFont& watch = *font;
    f.ctx.setFontProvider(std::move(font));
    std::string all;
    for (int i = 0; i < 60000; ++i) all += i % 3 == 0 ? "\xE2\x80\xAE" "a" : "\xE2\x81\xA6";
    const auto start = std::chrono::steady_clock::now();
    for (const TextDirection d : {TextDirection::LeftToRight, TextDirection::RightToLeft}) {
        f.te.setTextDirection(d);
        f.te.setText(all);
        f.ctx.update(0);
        f.ctx.paintWindow(f.win);
        f.te.setSelection({{0, 5}, {0, 5}});
        f.type("x");
        f.ctx.paintWindow(f.win);
    }
    // Far more than it needs, far less than anything quadratic would take.
    CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < 20);
    CHECK(f.line(0).chunks.size() < 90000);
    CHECK(std::ranges::count(watch.shaped, std::string("202E")) <= 2);  // once for each key: the direction is part of it
    CHECK(std::ranges::count(watch.measured, std::string("202E")) <= 2);
}

TEST_CASE("TextEdit marks: the built-in themes give the box a look") {
    for (const auto& theme : {wb::themes::dark(), wb::themes::light(), wb::themes::editorDark(), wb::themes::editorLight()}) {
        const wb::Style plain = theme->resolve("TextEdit", "", {});
        const wb::Style st = theme->resolve("TextEdit", "", {}, "direction-mark");
        CHECK(st.foreground.a == 255);
        CHECK(st.border.a > 0);
        CHECK(st.borderWidth > 0);
        CHECK(st.border != plain.border);
        // What is behind it, a selection say, shows through.
        CHECK(st.background.a > 0);
        CHECK(st.background.a < 128);
    }
}
