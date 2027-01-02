#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "text_edit_detail.hpp"
#include "unicode_walk.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/detail/unicode_text.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/rich_text.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/toast.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high.
// The editor's padding is {8, 6, 8, 6}: in a 100 x 400 window the text box is {8, 6, 84, 388},
// ten cells wide, and row r's top is at 6 + 16.8 r (unscrolled).

namespace {

using wb::Key;
using wb::PointerAction;
using wb::TextPosition;
using wb::TextSelection;

// Never inlined, so gcc -O3 does not devirtualize speculatively (see tests/core/test_hud.cpp).
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

constexpr float kCell = 8.4f;
constexpr float kLine = 16.8f;
constexpr float kX = 8;
constexpr float kY = 6;
constexpr float kPadH = 12;  // top + bottom padding

wb::Modifiers ctrl() { return {.ctrl = true}; }

TextSelection caretAt(std::size_t line, std::size_t column) { return {{line, column}, {line, column}}; }

std::string repeat(std::string_view s, std::size_t n) {
    std::string out;
    for (std::size_t i = 0; i < n; ++i) out += s;
    return out;
}

std::string numberedLines(int n) {
    std::string s;
    for (int i = 0; i < n; ++i) {
        if (i) s += '\n';
        s += "line " + std::to_string(i);
    }
    return s;
}

// A wrapping TextEdit filling a w x 400 window (w 100: a text box of ten cells).
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col;
    wb::TextEdit& te;

    explicit Fixture(std::string_view text = {}, float w = 100, wb::WrapMode mode = wb::WrapMode::Viewport)
        : win(ctx.createWindow({.size{w, 400}})), col(win.root().add<wb::Column>()), te(col.add<wb::TextEdit>()) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        te.setText(text);
        te.setWrapMode(mode);
        te.setHeightInLines(1, 0);  // measure() then counts every row
        te.layout().stretch = 1;
        ctx.update(0);
    }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void compose(std::string s, int cursor = -1) {
        ctx.queueEvent(win.id(), wb::TextEditingEvent{std::move(s), cursor, -1});
        ctx.update(0);
    }
    void click(wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Down, wb::PointerType::Mouse, p, 0, 0, 1, {}});
        ctx.update(0);
        ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Up, wb::PointerType::Mouse, p, 0, 0, 0, {}});
        ctx.update(0);
    }
    void focus() {
        te.focus();
        ctx.update(0);
    }
    // Updates until the row counts stop being refined (at most n updates).
    void settle(int n = 40) {
        for (int i = 0; i < n; ++i) ctx.update(0);
    }
    // The visual rows (the content height is at least the viewport's, so measure() counts them).
    long rows() { return std::lround((te.measure({1e6f, 1e9f}).h - kPadH) / kLine); }
    // The window y of the middle of visible row r (unscrolled).
    static float rowMid(std::size_t r) { return kY + (static_cast<float>(r) + 0.5f) * kLine; }
    // The column at the left edge of row r (unscrolled): the row's first stop.
    TextPosition rowStart(std::size_t r) const { return te.positionAt({kX, rowMid(r)}); }
    // The position at the text box's top-left corner: the first visible row's start.
    TextPosition topLeft() const { return te.positionAt({kX, kY + 0.5f}); }
};

// Solid axis-aligned rects of colour c in the draw list (Painter::fillRect's two triangles).
std::vector<wb::Rect> solidRects(const wb::DrawList& dl, wb::Color col) {
    std::vector<wb::Rect> out;
    const std::uint32_t packed = col.packABGR();
    for (const auto& cmd : dl.commands) {
        if (cmd.effect != wb::Effect::Solid) continue;
        for (std::uint32_t i = cmd.indexOffset; i + 5 < cmd.indexOffset + cmd.indexCount; i += 3) {
            const auto& a = dl.vertices[dl.indices[i]];
            const auto& b = dl.vertices[dl.indices[i + 1]];
            const auto& c = dl.vertices[dl.indices[i + 2]];
            if (a.color != packed || b.color != packed || c.color != packed) continue;
            if (a.pos.y != b.pos.y || b.pos.x != c.pos.x || !(b.pos.x > a.pos.x) || !(c.pos.y > b.pos.y))
                continue;
            out.push_back({a.pos.x, a.pos.y, b.pos.x - a.pos.x, c.pos.y - b.pos.y});
        }
    }
    return out;
}

// The caret's quad, if the editor paints one (a foreground rect at most 1 px wide).
std::optional<wb::Rect> caretQuad(Fixture& f) {
    for (const wb::Rect& r : solidRects(f.ctx.paintWindow(f.win), f.te.style().foreground))
        if (r.w <= 1.01f) return r;
    return std::nullopt;
}

wb::Color selectionColor(const wb::TextEdit& te) {
    wb::Color c = te.theme().tokens().palette.primary;
    c.a = 0x66;
    return c;
}

}  // namespace

namespace {

// A text cut where a line may start: '|' in `marked` is a place where the rules allow it.
struct Marked {
    std::string text;
    std::vector<std::size_t> starts;  // the bytes after 0 where a line may start
};
Marked unmark(std::string_view marked) {
    Marked m;
    for (const char c : marked) {
        if (c == '|') m.starts.push_back(m.text.size());
        else m.text += c;
    }
    return m;
}

// Where the lines of `m` start in `cells` cells, worked out from its marks alone: each piece goes on the
// line when what it shows still fits. No piece may be wider than the line.
std::vector<std::size_t> linesOf(const Marked& m, std::size_t cells) {
    const auto width = [&](std::size_t from, std::size_t to) {
        while (to > from && m.text[to - 1] == ' ') --to;
        std::size_t n = 0;
        for (std::size_t i = from; i < to; ++n) wb::detail::decodeUtf8(m.text, i);
        return n;
    };
    std::vector<std::size_t> out{0};
    for (std::size_t k = 0; k < m.starts.size(); ++k)
        if (width(out.back(), k + 1 < m.starts.size() ? m.starts[k + 1] : m.text.size()) > cells)
            out.push_back(m.starts[k]);
    return out;
}

// The cluster that each line's first quad has.
std::vector<std::size_t> lineStarts(const wb::GlyphRun& run) {
    std::vector<std::size_t> out;
    float y = -10;
    for (std::size_t i = 0; i < run.dst.size(); ++i) {
        if (run.dst[i].y > y + 1) out.push_back(run.clusters[i]);
        y = run.dst[i].y;
    }
    return out;
}

// The texts, with every place where a line may start.
const std::vector<std::string>& ruleTexts() {
    static const std::vector<std::string> texts = {
        "a |well-|known |word", "yes|\u2014|no |yes", "and/|or |both/|all",  // hyphen, em dash, slash
        "\u4E2D|\u6587|\u5B57 |ab",                                        // between ideographs
        "\u4E2D|\u6587\u3002|\u5B57", "\u4E2D|\u300C\u6587\u300D|\u5B57", "\u4E2D|(\u6587)|\u5B57",
        "ab |(cd) |ef", "costs |1,234.50 |now", "for |$5 |each", "a |word's |end", "wait ... |what?! |ok",
        "10\u00A0km |off", "see |http://|example.com/|a", "x |-1 |y", "\u30AB\u30FC|\u30C9", "\uD55C|\uAD6D |\uC5B4",
    };
    return texts;
}

}  // namespace

TEST_CASE("labels break by Unicode's rules") {
    wb::MonoTestFont font;
    for (const std::string& marked : ruleTexts()) {
        CAPTURE(marked);
        const Marked m = unmark(marked);
        std::vector<std::size_t> all{0};
        all.insert(all.end(), m.starts.begin(), m.starts.end());
        std::size_t widest = 0, total = 0;
        for (std::size_t k = 0; k < all.size(); ++k) {
            std::size_t i = all[k], n = 0;
            const std::size_t end = k + 1 < all.size() ? all[k + 1] : m.text.size();
            for (; i < end; ++n) wb::detail::decodeUtf8(m.text, i);
            total += n;
            widest = std::max(widest, m.text[end - 1] == ' ' ? n - 1 : n);
        }
        // The text in runs of one character, which changes no line.
        std::vector<wb::TextRun> runs;
        for (std::size_t i = 0; i < m.text.size();) {
            const std::size_t at = i;
            wb::detail::decodeUtf8(m.text, i);
            wb::TextRun r;
            r.utf8 = std::string_view(m.text).substr(at, i - at);
            r.size = 14;
            runs.push_back(r);
        }
        // No room: every piece on a line of its own.
        CHECK(lineStarts(font.shapeFor(m.text, {}, 14, 1, {.maxWidth = 0, .wrap = true})) == all);
        CHECK(lineStarts(font.shapeRunsFor(runs, 1, {.maxWidth = 0, .wrap = true})) == all);
        for (std::size_t cells = widest; cells <= total; ++cells) {
            CAPTURE(cells);
            const float width = static_cast<float>(cells) * kCell + 1;
            const std::vector<std::size_t> expected = linesOf(m, cells);
            const wb::TextOptions o{.maxWidth = width, .wrap = true};
            CHECK(lineStarts(font.shapeFor(m.text, {}, 14, 1, o)) == expected);
            CHECK(lineStarts(font.shapeRunsFor(runs, 1, o)) == expected);
            Fixture f(m.text, width + 2 * kX);
            REQUIRE(f.rows() == static_cast<long>(expected.size()));
            for (std::size_t r = 0; r < expected.size(); ++r) CHECK(f.rowStart(r) == TextPosition{0, expected[r]});
        }
    }
}

TEST_CASE("the narrowest width is the widest unbreakable piece") {
    wb::MonoTestFont font;
    const auto cells = [&](std::string_view text) {
        return std::lround(font.measureFor(text, {}, 14, 1, {.maxWidth = 0, .wrap = true}).w / kCell);
    };
    CHECK(cells("\u4E2D\u6587\u5B57") == 1);
    CHECK(cells("\u4E2D\u6587\u3002\u5B57") == 2);              // an ideograph with its full stop
    CHECK(cells("\u4E2D\u300C\u6587\u300D\u3002\u5B57") == 4);  // one in brackets, and a full stop
    CHECK(cells("a well-known word") == 5);
    CHECK(cells("  ab\u00A0cd e") == 7);
    // As a widget measures itself without room.
    wb::Context ctx;
    auto& l = ctx.createWindow({.size{400, 200}}).root().add<wb::Label>("\u4E2D\u6587\u3002\u5B57");
    l.setWrap(true);
    ctx.update(0);
    CHECK(l.measure({0, 0}).w == doctest::Approx(font.measureFor("ab", {}, l.style().fontSize, 1, {}).w +
                                                 l.style().padding.left + l.style().padding.right));
}

TEST_CASE("a line never starts inside a character") {
    // A skin tone, a flag's second letter, a mark on a blank: UAX #14 would let a line start at some of them,
    // and a piece too long for its line is cut between any two characters.
    wb::MonoTestFont font;
    for (const std::string& text : {std::string("a\U0001F3FD\U0001F3FDb"), std::string("ab \u0301cd"),
                                    std::string("\U0001F1EF\U0001F1F5\U0001F1FA\U0001F1F8\U0001F1EB\U0001F1F7"),
                                    std::string("xe\u0301\u0302\u0303\u0304y")}) {
        CAPTURE(text);
        for (std::size_t cells = 1; cells < 5; ++cells) {
            CAPTURE(cells);
            const float width = static_cast<float>(cells) * kCell + 1;
            const wb::TextOptions o{.maxWidth = width, .wrap = true};
            const std::vector<std::size_t> starts = lineStarts(font.shapeFor(text, {}, 14, 1, o));
            Fixture f(text, width + 2 * kX);
            REQUIRE(f.rows() == static_cast<long>(starts.size()));
            for (std::size_t r = 0; r < starts.size(); ++r) {
                const std::size_t b = f.rowStart(r).column;
                CHECK(wb::detail::graphemeBoundary(text, b));
                // A blank has no quad, so a line that starts with one shows its mark first.
                CHECK(starts[r] == (text[b] == ' ' ? b + 1 : b));
            }
        }
    }
}

TEST_CASE("a long line wraps at spaces and hangs the trailing space") {
    Fixture f("aaaaaa bbbbbb cccc");
    CHECK(f.te.document().lineCount() == 1);
    CHECK(f.rows() == 3);
    CHECK(f.rowStart(0) == TextPosition{0, 0});
    CHECK(f.rowStart(1) == TextPosition{0, 7});
    CHECK(f.rowStart(2) == TextPosition{0, 14});
    // The space before a break stays on its row.
    const auto space = f.te.rectAt({0, 6});
    REQUIRE(space.has_value());
    CHECK(space->y == doctest::Approx(kY));
    CHECK(space->x == doctest::Approx(kX + 6 * kCell));
    // A space past the right edge hangs there instead of forcing a break inside the word.
    f.te.setText("aaaaaaaaaa bbb");
    f.ctx.update(0);
    CHECK(f.rows() == 2);
    CHECK(f.rowStart(1) == TextPosition{0, 11});
    const auto hung = f.te.rectAt({0, 10});
    REQUIRE(hung.has_value());
    CHECK(hung->y == doctest::Approx(kY));
    CHECK(hung->x == doctest::Approx(kX + 10 * kCell));
    // Nine cells and a space fit ten cells: the third word goes alone.
    f.te.setText("aaaa bbbb cccc");
    f.ctx.update(0);
    CHECK(f.rows() == 2);
    CHECK(f.rowStart(1) == TextPosition{0, 10});
}

TEST_CASE("a word wider than the row breaks at the last stop that fits") {
    Fixture f("abcdefghijklmnop");
    CHECK(f.rows() == 2);
    CHECK(f.rowStart(1) == TextPosition{0, 10});
    const auto r = f.te.rectAt({0, 15});
    REQUIRE(r.has_value());
    CHECK(r->y == doctest::Approx(kY + kLine));
    CHECK(r->x == doctest::Approx(kX + 5 * kCell));
    // No break after an opening bracket or before a closing one; one after a hyphen.
    f.te.setText("aaaaaaaa-bbbb");
    f.ctx.update(0);
    CHECK(f.rowStart(1) == TextPosition{0, 9});
    f.te.setText("aaaaaa (bbb)");
    f.ctx.update(0);
    CHECK(f.rowStart(1) == TextPosition{0, 7});
}

TEST_CASE("a one-unit viewport gives one character per row") {
    // a, b with a combining acute, c, U+4E00, d: six code points, five characters.
    const std::string text = "ab\xCC\x81" "c\xE4\xB8\x80" "d";
    Fixture f(text, 17);
    REQUIRE(f.te.bounds().w - 16 == doctest::Approx(1));
    const std::vector<std::size_t> starts{0, 1, 4, 5, 8};
    CHECK(f.rows() == 5);
    for (std::size_t r = 0; r < starts.size(); ++r) {
        CAPTURE(r);
        CHECK(f.rowStart(r) == TextPosition{0, starts[r]});
        // The row's first stop is at its left edge; its next stop is the next row's start.
        const auto box = f.te.rectAt({0, starts[r]});
        REQUIRE(box.has_value());
        CHECK(box->y == doctest::Approx(kY + static_cast<float>(r) * kLine));
        CHECK(box->x == doctest::Approx(kX));
    }
    // Every line keeps at least one row, the empty one included.
    f.te.setText("\n\nab");
    f.ctx.update(0);
    CHECK(f.rows() == 4);
}

TEST_CASE("Up and Down move by visual rows inside a wrapped line") {
    Fixture f("abcdefghijklmnop\nxy");
    f.focus();
    f.te.setSelection(caretAt(0, 3));
    f.key(Key::Down);
    CHECK(f.te.caret() == TextPosition{0, 13});
    f.key(Key::Down);
    CHECK(f.te.caret() == TextPosition{1, 2});
    f.key(Key::Up);  // the sticky x is three cells
    CHECK(f.te.caret() == TextPosition{0, 13});
    f.key(Key::Up);
    CHECK(f.te.caret() == TextPosition{0, 3});
    f.key(Key::Up);
    CHECK(f.te.caret() == TextPosition{0, 0});
}

TEST_CASE("Home and End go to the row's ends") {
    Fixture f("abcdefghijklmnop");
    f.focus();
    // End on the first row stops at the break and keeps the caret drawn on that row.
    f.te.setSelection(caretAt(0, 3));
    f.key(Key::End);
    CHECK(f.te.caret() == TextPosition{0, 10});
    auto q = caretQuad(f);
    REQUIRE(q.has_value());
    CHECK(q->y == doctest::Approx(kY));
    CHECK(q->x == doctest::Approx(kX + 10 * kCell).epsilon(0.02));
    // Down from there keeps the end x (the second row ends at six cells).
    f.key(Key::Down);
    CHECK(f.te.caret() == TextPosition{0, 16});
    f.te.setSelection(caretAt(0, 3));
    f.key(Key::End);
    // Typing there inserts before the break.
    f.type("X");
    CHECK(f.te.text() == "abcdefghijXklmnop");
    // Home on a continuation row goes to the row's start, drawn at its left edge.
    f.te.setSelection(caretAt(0, 14));
    f.key(Key::Home);
    CHECK(f.te.caret() == TextPosition{0, 10});
    q = caretQuad(f);
    REQUIRE(q.has_value());
    CHECK(q->y == doctest::Approx(kY + kLine).epsilon(0.02));
    CHECK(q->x == doctest::Approx(kX).epsilon(0.02));
    // End on the last row goes to the line's end; Home on the first row to the first non-blank.
    f.key(Key::End);
    CHECK(f.te.caret() == TextPosition{0, 17});
    f.te.setSelection(caretAt(0, 4));
    f.key(Key::Home);
    CHECK(f.te.caret() == TextPosition{0, 0});
    // A row broken at a space: End goes before the hanging space.
    f.te.setText("aaaaaa bbbbbb cccc");
    f.te.setSelection(caretAt(0, 2));
    f.key(Key::End);
    CHECK(f.te.caret() == TextPosition{0, 6});
    // Primary+End still goes to the document's end.
    f.key(Key::End, ctrl());
    CHECK(f.te.caret() == TextPosition{0, 18});
}

TEST_CASE("a click past a row's last stop keeps the caret on that row") {
    Fixture f("abcdefghijklmnop");
    f.focus();
    f.click({kX + 84, Fixture::rowMid(0)});
    CHECK(f.te.caret() == TextPosition{0, 10});
    const auto q = caretQuad(f);
    REQUIRE(q.has_value());
    CHECK(q->y == doctest::Approx(kY));
    // At the next row's left edge the same byte is drawn there.
    f.click({kX, Fixture::rowMid(1)});
    CHECK(f.te.caret() == TextPosition{0, 10});
    const auto q2 = caretQuad(f);
    REQUIRE(q2.has_value());
    CHECK(q2->y == doctest::Approx(kY + kLine).epsilon(0.02));
}

TEST_CASE("RowMap maps rows to lines with hidden lines skipped") {
    wb::detail::RowMap m;
    m.reset(4, 1);
    m.setRows(1, 3);
    m.setRows(2, 0);
    m.setRows(3, 2);
    CHECK(m.totalRows() == 6);
    CHECK(m.lineAtRow(4) == std::pair<std::size_t, std::size_t>{3, 0});
    CHECK(m.lineAtRow(3) == std::pair<std::size_t, std::size_t>{1, 2});
    CHECK(m.firstRow(3) == 4);
    m.insertLines(2, 2, 1);  // 1 3 1 1 0 2
    CHECK(m.lineCount() == 6);
    CHECK(m.totalRows() == 8);
    CHECK(m.firstRow(5) == 6);
    CHECK(m.lineAtRow(6) == std::pair<std::size_t, std::size_t>{5, 0});
    CHECK(m.rows(4) == 0);
    m.eraseLines(1, 2);  // 1 1 0 2
    CHECK(m.totalRows() == 4);
    CHECK(m.lineAtRow(1) == std::pair<std::size_t, std::size_t>{1, 0});
    CHECK(m.lineAtRow(2) == std::pair<std::size_t, std::size_t>{3, 0});
    CHECK(m.firstRow(3) == 2);
}

namespace {
// 5000 lines of ten "aaaaaa " words: at ten cells a row holds one word and its space, so each
// line is ten rows; the byte estimate says seven.
std::string wordLines(std::size_t n) {
    std::string s;
    const std::string line = repeat("aaaaaa ", 10);
    for (std::size_t i = 0; i < n; ++i) {
        if (i) s += '\n';
        s += line;
    }
    return s;
}
}  // namespace

TEST_CASE("estimates refine in batches until exact") {
    Fixture f(wordLines(5000), 600);
    f.settle();
    f.win.resize({100, 400});
    f.te.resetStats();
    f.ctx.update(0);
    const auto visible = static_cast<std::uint64_t>(400 / kLine + 4);
    CHECK(f.te.stats().wrapLinesMeasured <= visible);
    // The estimate is right on average at once: within the rows' ratio.
    CHECK(f.te.contentSize().h < 5000 * 10 * kLine + kPadH);
    CHECK(f.te.contentSize().h >= 5000 * 6 * kLine);
    for (int i = 0; i < 12; ++i) {
        const std::uint64_t before = f.te.stats().wrapLinesMeasured;
        f.ctx.update(0);
        CHECK(f.te.stats().wrapLinesMeasured - before <= wb::TextEdit::kWrapBatchLines + visible);
    }
    CHECK(f.te.contentSize().h == doctest::Approx(5000 * 10 * kLine + kPadH).epsilon(1e-6));
    const std::uint64_t done = f.te.stats().wrapLinesMeasured;
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.te.stats().wrapLinesMeasured == done);
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("refining estimates above the view does not move it") {
    Fixture f(wordLines(5000), 600);
    f.settle();
    f.win.resize({100, 400});
    f.ctx.update(0);
    // Scrolled about to line 3000 of the estimated map.
    f.te.setScrollOffset({0, 3000 * 7 * kLine});
    f.ctx.update(0);
    const TextPosition top = f.topLeft();
    CHECK(top.line > 2000);
    const auto r = f.te.rectAt(top);
    REQUIRE(r.has_value());
    f.settle();
    CHECK(f.te.contentSize().h == doctest::Approx(5000 * 10 * kLine + kPadH).epsilon(1e-6));
    CHECK(f.topLeft() == top);
    const auto r2 = f.te.rectAt(top);
    REQUIRE(r2.has_value());
    CHECK(std::abs(r2->y - r->y) < 0.2f);  // float offsets near 10^6 units
    // A wheel scroll into estimated lines: the row it lands on stays put while they refine.
    f.win.resize({120, 400});
    f.ctx.update(0);
    f.te.setScrollOffset({0, 0});
    f.ctx.update(0);
    // 4000 notches (192000 units): past the lines refined so far (512 per update from line 0).
    f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{{50, 200}, {0, -4000}});
    f.ctx.update(0);
    const TextPosition wheelTop = f.topLeft();
    const auto w = f.te.rectAt(wheelTop);
    REQUIRE(w.has_value());
    f.settle();
    CHECK(f.topLeft() == wheelTop);
    const auto w2 = f.te.rectAt(wheelTop);
    REQUIRE(w2.has_value());
    CHECK(std::abs(w2->y - w->y) < 0.2f);
}

TEST_CASE("changing the width keeps the first visible line") {
    Fixture f(wordLines(5000), 600);
    f.settle();
    f.te.setScrollOffset({0, 4000 * kLine});  // one row per line at this width
    f.ctx.update(0);
    const TextPosition top = f.topLeft();
    REQUIRE(top == TextPosition{4000, 0});
    const auto r = f.te.rectAt(top);
    REQUIRE(r.has_value());
    for (float w : {100.f, 300.f, 57.f, 600.f}) {
        CAPTURE(w);
        f.win.resize({w, 400});
        f.ctx.update(0);
        CHECK(f.topLeft() == top);
        const auto now = f.te.rectAt(top);
        REQUIRE(now.has_value());
        CHECK(std::abs(now->y - r->y) < 0.2f);
        f.settle();
        CHECK(f.topLeft() == top);
    }
}

TEST_CASE("Enter at the last line keeps the caret visible") {
    std::string text = repeat("word ", 400);
    Fixture f(text);
    f.focus();
    f.key(Key::End, ctrl());
    REQUIRE(f.te.scrollOffset().y > 0);
    for (int i = 0; i < 3; ++i) {
        f.key(Key::Enter);
        f.type("more words here");
    }
    f.key(Key::Enter);
    CHECK(f.te.caret() == TextPosition{4, 0});
    const auto r = f.te.rectAt(f.te.caret());
    REQUIRE(r.has_value());
    const float boxBottom = f.te.bounds().y + f.te.bounds().h - f.te.style().padding.bottom;
    CHECK(r->y >= f.te.bounds().y);
    CHECK(r->y + r->h <= boxBottom + 0.01f);
    CHECK(f.te.scrollOffset().y == doctest::Approx(f.te.contentSize().h - f.te.viewportSize().h));
}

TEST_CASE("turning wrapping on keeps the selection") {
    Fixture f(repeat("abc ", 100) + "\nend", 600, wb::WrapMode::Off);
    f.te.setSelections({{{0, 5}, {0, 90}}, caretAt(1, 2)}, 1);
    f.ctx.update(0);
    const auto before = f.te.selections();
    CHECK(f.te.scrollsHorizontally());
    f.te.setWrapMode(wb::WrapMode::Viewport);
    f.ctx.update(0);
    CHECK(f.te.selections() == before);
    CHECK(f.te.primary() == 1);
    CHECK_FALSE(f.te.scrollsHorizontally());
    CHECK(f.te.contentSize().w == doctest::Approx(600));
    CHECK(f.rows() > 3);
    f.te.setWrapMode(wb::WrapMode::Off);
    f.ctx.update(0);
    CHECK(f.te.selections() == before);
    CHECK(f.te.scrollsHorizontally());
    CHECK(f.rows() == 2);
}

TEST_CASE("with wrapping off the content widens as longer lines are seen") {
    std::string text = numberedLines(100);
    text += "\n" + repeat("x", 300);
    Fixture f(text, 600, wb::WrapMode::Off);
    const float narrow = f.te.contentSize().w;
    CHECK(narrow < 300 * kCell);
    f.te.setScrollOffset({0, 1e9f});
    f.ctx.update(0);
    CHECK(f.te.contentSize().w == doctest::Approx(300 * kCell + 1 + 16).epsilon(1e-4));
    CHECK(f.rows() == 101);
}

TEST_CASE("lines inserted or removed above the view keep the first visible line with wrapping off") {
    Fixture f(numberedLines(60000), 600, wb::WrapMode::Off);
    f.te.setScrollOffset({0, 50000 * kLine});
    f.ctx.update(0);
    REQUIRE(f.topLeft() == TextPosition{50000, 0});
    f.te.document().replace({{10, 0}, {10, 0}}, "a\nb\nc\n");
    f.ctx.update(0);
    CHECK(f.topLeft() == TextPosition{50003, 0});
    CHECK(f.te.document().lineText(50003) == "line 50000");
    f.te.document().replace({{0, 0}, {5, 0}}, "");
    f.ctx.update(0);
    CHECK(f.topLeft() == TextPosition{49998, 0});
    CHECK(f.te.document().lineText(49998) == "line 50000");
    // Below the view nothing moves.
    f.te.document().replace({{55000, 0}, {55000, 0}}, "x\ny\n");
    f.ctx.update(0);
    CHECK(f.topLeft() == TextPosition{49998, 0});
}

TEST_CASE("appendText trimming to the line limit keeps a scrolled-up view still") {
    Fixture f(numberedLines(200), 600, wb::WrapMode::Off);
    f.te.setLineLimit(200);
    f.te.setScrollOffset({0, 50 * kLine});
    f.ctx.update(0);
    REQUIRE(f.topLeft() == TextPosition{50, 0});
    f.te.appendText("\nnew 1\nnew 2\nnew 3");
    f.ctx.update(0);
    CHECK(f.te.document().lineCount() == 200);
    CHECK(f.topLeft() == TextPosition{47, 0});
    CHECK(f.te.document().lineText(47) == "line 50");
    // Wrapped too.
    f.te.setWrapMode(wb::WrapMode::Viewport);
    f.ctx.update(0);
    const TextPosition top = f.topLeft();
    f.te.appendText("\nnew 4\nnew 5");
    f.ctx.update(0);
    CHECK(f.topLeft() == TextPosition{top.line - 2, 0});
    // At the bottom it still follows the tail.
    f.te.setScrollOffset({0, 1e9f});
    f.ctx.update(0);
    f.te.appendText("\nnew 6");
    f.ctx.update(0);
    CHECK(f.te.scrollOffset().y == doctest::Approx(f.te.contentSize().h - f.te.viewportSize().h));
}

TEST_CASE("the selection is painted per wrapped row") {
    Fixture f("abcdefghijklmnop\nx");
    f.focus();
    const wb::Color sel = selectionColor(f.te);
    f.te.setSelection({{0, 2}, {0, 13}});
    f.ctx.update(0);
    auto rects = solidRects(f.ctx.paintWindow(f.win), sel);
    REQUIRE(rects.size() == 2);
    CHECK(rects[0].y == doctest::Approx(kY));
    CHECK(rects[0].x == doctest::Approx(kX + 2 * kCell));
    CHECK(rects[0].w == doctest::Approx(8 * kCell));
    CHECK(rects[1].y == doctest::Approx(kY + kLine));
    CHECK(rects[1].x == doctest::Approx(kX));
    CHECK(rects[1].w == doctest::Approx(3 * kCell));
    // A selected line break shows one space past the end of the line's last row only.
    f.te.setSelection({{0, 12}, {1, 0}});
    f.ctx.update(0);
    rects = solidRects(f.ctx.paintWindow(f.win), sel);
    REQUIRE(rects.size() == 1);
    CHECK(rects[0].y == doctest::Approx(kY + kLine));
    CHECK(rects[0].x == doctest::Approx(kX + 2 * kCell));
    CHECK(rects[0].w == doctest::Approx(5 * kCell));
}

TEST_CASE("a composition wraps with its line and the view reveals its caret") {
    Fixture f("abcdefgh");
    f.focus();
    f.te.setSelection(caretAt(0, 8));
    f.ctx.update(0);
    f.compose("XYZW");
    // "abcdefghXYZW": two rows while composing, the caret after W on the second.
    CHECK(f.rows() == 2);
    auto q = caretQuad(f);
    REQUIRE(q.has_value());
    CHECK(q->y == doctest::Approx(kY + kLine).epsilon(0.02));
    CHECK(q->x == doctest::Approx(kX + 2 * kCell).epsilon(0.02));
    const auto area = f.te.textInputArea();
    REQUIRE(area.has_value());
    CHECK(area->rect.y == doctest::Approx(kY + kLine));
    f.compose("");
    CHECK(f.rows() == 1);

    // Unwrapped: a long preedit scrolls to its caret, not to the selection's start.
    Fixture g("", 600, wb::WrapMode::Off);
    g.focus();
    g.compose(repeat("x", 100));
    CHECK(g.te.scrollOffset().x > 0);
    const auto a = g.te.textInputArea();
    REQUIRE(a.has_value());
    CHECK(a->rect.x + a->cursorX <= 600 - kX + 0.01f);
    CHECK(a->rect.x + a->cursorX >= kX);
    g.compose(repeat("x", 100), 0);
    CHECK(g.te.scrollOffset().x == doctest::Approx(0));
}

TEST_CASE("the refinement timer stops when wrapping is turned off and with the widget") {
    Fixture f(wordLines(3000), 600);
    f.win.resize({100, 400});
    f.ctx.update(0);
    REQUIRE(f.ctx.timeUntilNextTimer().has_value());
    f.te.setWrapMode(wb::WrapMode::Off);
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
    f.te.setWrapMode(wb::WrapMode::Viewport);
    f.ctx.update(0);
    REQUIRE(f.ctx.timeUntilNextTimer().has_value());
    f.te.remove();
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
    f.ctx.update(0);
}

TEST_CASE("painting with wrapping lays out only the lines of the visible carets") {
    Fixture f(wordLines(3000));
    f.settle();
    f.focus();
    std::vector<TextSelection> carets;
    for (std::size_t l = 0; l < 3000; l += 2) carets.push_back(caretAt(l, 3));
    f.te.setSelections(carets, 0);
    f.ctx.update(0);
    f.te.resetStats();
    f.ctx.paintWindow(f.win);
    // 388 / 16.8 rows of ten-row lines: three lines in view.
    CHECK(f.te.stats().linesLaidOut <= 6);
    f.te.setScrollOffset({0, 1e9f});
    f.ctx.update(0);
    f.te.resetStats();
    f.ctx.paintWindow(f.win);
    f.ctx.paintWindow(f.win);
    CHECK(f.te.stats().linesLaidOut <= 6);
}

namespace {
// About a megabyte in one line: 59 a's and a space, repeated.
std::string megabyteLine() {
    std::string s;
    s.reserve(1 << 20);
    while (s.size() + 60 <= (1u << 20)) s += repeat("a", 59) + " ";
    return s;
}
}  // namespace

TEST_CASE("a keystroke at the end of a long wrapped line rebuilds a bounded number of segments") {
    for (const auto mode : {wb::WrapMode::Viewport, wb::WrapMode::Off}) {
        CAPTURE(static_cast<int>(mode));
        Fixture f(megabyteLine(), 600, mode);
        f.focus();
        const TextPosition end = f.te.document().endPosition();
        f.te.setSelection(caretAt(end.line, end.column));
        f.te.revealPosition(end);
        f.ctx.update(0);
        f.ctx.paintWindow(f.win);
        f.te.resetStats();
        f.type("x");
        f.ctx.paintWindow(f.win);
        CHECK(f.te.text().size() == end.column + 1);
        CHECK(f.te.stats().chunksMeasured <= 2);
        // Off: the chunks in view; wrapped: the visible rows of the changed last chunk.
        CHECK(f.te.stats().segmentsShaped <= (mode == wb::WrapMode::Off ? 4u : 26u));
        // One word per row when wrapped (about 17 000 rows): only the rows over the last two
        // chunks (4096 bytes, 60 per row) are built again.
        CHECK(f.te.stats().segmentsBuilt > 0);
        CHECK(f.te.stats().segmentsBuilt <= (mode == wb::WrapMode::Off ? 4u : 4096u / 60 + 8));
    }
}

namespace {
// A MonoTestFont whose fonts generation the test sets.
struct GenerationFont : wb::MonoTestFont {
    std::uint64_t generation = 0;
    std::uint64_t fontsGeneration() const override { return generation; }
};
}  // namespace

TEST_CASE("a font change first seen outside a layout is laid out and refined") {
    wb::Context ctx;
    auto font = std::make_unique<GenerationFont>();
    GenerationFont* gen = font.get();
    ctx.setFontProvider(std::move(font));
    auto& win = ctx.createWindow({.size{100, 400}});
    auto& te = win.root().add<wb::TextEdit>(wordLines(600));
    te.setWrapMode(wb::WrapMode::Viewport);
    te.setHeightInLines(1, 0);
    for (int i = 0; i < 10; ++i) ctx.update(0);
    auto rowCount = [&] { return std::lround((te.measure({1e6f, 1e9f}).h - kPadH) / kLine); };
    REQUIRE(rowCount() == 6000);
    // The editor sees the new generation first while painting (its rows become estimates); the
    // context has laid out under the old one, so only the editor can ask for the layout.
    gen->generation = 1;
    ctx.paintWindow(win);
    gen->generation = 0;
    for (int i = 0; i < 10; ++i) ctx.update(0);
    CHECK(rowCount() == 6000);
}

TEST_CASE("the anchor is the first partly visible row") {
    for (const float frac : {0.3f, 0.7f}) {
        CAPTURE(frac);
        Fixture f(wordLines(5000), 600);
        f.settle();
        f.te.setScrollOffset({0, (4000 + frac) * kLine});
        f.ctx.update(0);
        const auto before = f.te.rectAt({4000, 0});
        REQUIRE(before.has_value());
        CHECK(before->y == doctest::Approx(kY - frac * kLine).epsilon(0.01));
        f.win.resize({100, 400});
        f.ctx.update(0);
        const auto after = f.te.rectAt({4000, 0});
        REQUIRE(after.has_value());
        CHECK(std::abs(after->y - before->y) < 0.2f);
    }
}

TEST_CASE("an offset set through the ScrollArea base wins over the anchor") {
    Fixture f(numberedLines(60000), 600, wb::WrapMode::Off);
    f.te.setScrollOffset({0, 50000 * kLine});
    f.ctx.update(0);
    f.te.document().replace({{10, 0}, {10, 0}}, "a\nb\nc\n");  // the anchor is captured here
    static_cast<wb::ScrollArea&>(f.te).setScrollOffset({0, 100 * kLine});
    f.ctx.update(0);
    CHECK(f.topLeft() == TextPosition{100, 0});
}

TEST_CASE("an edit at the end of a wrapped all-tab line continues its last row") {
    // A fresh view of the same text is the reference: the row count and every column's box.
    auto same = [](Fixture& f, Fixture& fresh) {
        fresh.te.setText(f.te.text());
        fresh.ctx.update(0);
        CHECK(f.rows() == fresh.rows());
        const std::size_t n = f.te.document().lineLength(0);
        for (std::size_t c = 0; c <= n; ++c) {
            CAPTURE(c);
            const auto a = f.te.rectAt({0, c}), b = fresh.te.rectAt({0, c});
            REQUIRE(a.has_value());
            REQUIRE(b.has_value());
            CHECK(a->x == doctest::Approx(b->x));
            CHECK(a->y == doctest::Approx(b->y));
        }
    };
    Fixture fresh;
    // Typing at the end.
    Fixture f("\t\t");
    f.focus();
    f.te.setSelection(caretAt(0, 2));
    f.type("b");
    CHECK(f.te.text() == "\t\tb");
    CHECK(f.rows() == 1);
    same(f, fresh);
    // Joining the next line onto it.
    Fixture g("\t\nb");
    g.focus();
    g.te.setSelection(caretAt(1, 0));
    g.key(Key::Backspace);
    CHECK(g.te.text() == "\tb");
    CHECK(g.rows() == 1);
    same(g, fresh);
}

// ---- long lines and the word breaker --------------------------------------------------------------

namespace {

// Breaks after every third letter of three bytes.
void everyThird(std::string_view word, std::vector<std::uint32_t>& breaks) {
    for (std::uint32_t i = 9; i < word.size(); i += 9) breaks.push_back(i);
}

// Breaks that depend on the whole run.
void hashed(std::string_view word, std::vector<std::uint32_t>& breaks) {
    std::uint32_t h = 7;
    for (const char c : word) h = h * 31 + static_cast<unsigned char>(c);
    for (std::uint32_t i = 1; i < word.size(); ++i)
        if (((h >> i % 23) & 1) != 0) breaks.push_back(i);
}

}  // namespace

TEST_CASE("a long line edited in the middle breaks as a fresh one") {
    std::mt19937 rng(0x11b4);
    const std::vector<std::string> parts = {
        "a", "word", "x-", "/", "\u2014", " ", " ", "  ", "\t", "12", ".5", ",", "$", "(", ")", "\"", "\u201C",
        "\u201D",
        "\u00AB", "\u00BB", "\u4E2D\u6587", "\u3002", "\u300C", "\uAC00", "\u1100\u1161", "\u0301", "\u200D",
        "\U0001F1EF", "\U0001F1F5", "\U0001F469", "\U0001F3FD", "\u0E01", "\u0E40\u0E32", "\u0E48", "\u1780\u17D2",
        "\u0915\u094D", "\u05D0", "\u00A0"};
    const auto text = [&](std::size_t bytes) {
        std::string s;
        while (s.size() < bytes) {
            const std::string& part = parts[rng() % parts.size()];
            // Now and then one thing for longer than the rules look ahead, or than a chunk is.
            const std::size_t times = rng() % 400 == 0 ? 1 + rng() % 1200 : 1;
            for (std::size_t k = 0; k < times && s.size() < bytes; ++k) s += part;
        }
        return s;
    };
    const auto boundary = [](std::string_view s, std::size_t at) {
        while (at < s.size() && (static_cast<unsigned char>(s[at]) & 0xC0) == 0x80) ++at;
        return at;
    };
    struct Pane {
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{600, 60000}});
        wb::TextEdit& te = win.root().add<wb::TextEdit>();
        explicit Pane(bool words) {
            if (words) ctx.setWordBreaker(hashed);
            te.setWrapMode(wb::WrapMode::Viewport);
        }
    };
    for (const bool words : {false, true})
        for (const auto& [size, edits] : {std::pair<std::size_t, int>{100000, 8}, {9000, 60}}) {
            CAPTURE(words);
            CAPTURE(size);
            Pane edited(words), fresh(words);
            edited.te.setText(text(size));
            edited.ctx.update(0);
            for (int n = 0; n < edits; ++n) {
                CAPTURE(n);
                const std::string before = edited.te.text();
                const std::size_t a = boundary(before, rng() % (before.size() + 1));
                const std::size_t b = rng() % 2 == 0 ? a : boundary(before, std::min(before.size(), a + rng() % 40));
                edited.te.document().replace({{0, a}, {0, b}}, rng() % 4 == 0 ? std::string() : text(1 + rng() % 12));
                edited.ctx.update(0);
                const std::string now = edited.te.text();
                fresh.te.setText(now);
                fresh.ctx.update(0);
                REQUIRE(edited.te.measure({600, 1e9f}).h == fresh.te.measure({600, 1e9f}).h);
                bool same = true;
                for (std::size_t c = 0; c <= now.size() && same; c += 1 + rng() % 7) {
                    const auto x = edited.te.rectAt({0, c}), y = fresh.te.rectAt({0, c});
                    REQUIRE(x.has_value());
                    REQUIRE(y.has_value());
                    same = std::fabs(x->x - y->x) < 0.05f && std::fabs(x->y - y->y) < 0.05f;
                }
                REQUIRE(same);
            }
        }
}

namespace {

// Two editors: one that is edited, and one that gets the whole text anew each time.
struct Reuse {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 400}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextEdit& edited = col.add<wb::TextEdit>();
    wb::TextEdit& fresh = col.add<wb::TextEdit>();

    explicit Reuse(std::string_view text, bool words, bool korean = false, float width = 600) {
        win.resize({width, 400});
        if (words) ctx.setWordBreaker(hashed);
        ctx.setKeepKoreanWords(korean);
        for (wb::TextEdit* te : {&edited, &fresh}) {
            te->setWrapMode(wb::WrapMode::Viewport);
            te->layout().stretch = 1;
        }
        edited.setText(text);
        ctx.update(0);
    }
    const std::vector<wb::detail::Chunk>& chunks(const wb::TextEdit& te) const {
        return wb::TestAccess::textEdit(te).layouts[0]->chunks;
    }
    void edit(std::size_t from, std::size_t to, std::string_view text) {
        edited.document().replace({{0, from}, {0, to}}, text);
        fresh.setText(edited.text());
        ctx.update(0);
    }
    // Where the chunks' breaks differ from the new layout's: "" for nowhere.
    std::string difference() const {
        const auto &a = chunks(edited), &b = chunks(fresh);
        if (a.size() != b.size()) return "count";
        for (std::size_t i = 0; i < a.size(); ++i) {
            const std::string at = " of chunk " + std::to_string(i);
            if (a[i].begin != b[i].begin || a[i].end != b[i].end) return "bytes" + at;
            if (a[i].flags != b[i].flags) return "flags" + at;
            if (a[i].breakAfter != b[i].breakAfter) return "breakAfter" + at;
        }
        for (std::size_t i = 0; i < a.size(); ++i) {
            const std::string at = " of chunk " + std::to_string(i);
            if (!(a[i].entry == b[i].entry) || !(a[i].exit == b[i].exit)) return "state" + at;
        }
        return {};
    }
};

}  // namespace

TEST_CASE("an edit after a chunk changes the breaks in front of it") {
    const std::string words(2047, 'w'), rest(3000, 'w');
    // " .5" may break before the full stop and " .a" may not (LB15c), and the chunk ends between them.
    for (const std::size_t marks : {0, 3, 10, 100}) {
        CAPTURE(marks);
        const std::string stop = " ." + repeat("\u0301", marks);
        Reuse r(words + stop + "a" + rest, false);
        REQUIRE(r.chunks(r.edited)[0].end == 2048);
        CHECK_FALSE(r.chunks(r.edited)[0].breakAfter);
        const std::size_t at = words.size() + stop.size();
        r.edit(at, at + 1, "5");
        CHECK(r.chunks(r.edited)[0].breakAfter);
        CHECK(r.difference() == "");
        r.edit(at, at + 1, "a");
        CHECK_FALSE(r.chunks(r.edited)[0].breakAfter);
        CHECK(r.difference() == "");
    }
    // A run that the word breaker sees whole, changed far behind the cut in it.
    std::mt19937 rng(3);
    std::string thai;
    for (int i = 0; i < 400; ++i) thai += std::string("\xE0\xB8") + static_cast<char>(0x81 + rng() % 40);
    Reuse r(std::string(1500, 'w') + " " + thai + " " + rest, true);
    const std::size_t cut = r.chunks(r.edited)[0].end;
    REQUIRE(cut > 1501);
    for (const std::size_t after : {300, 450, 600}) {
        CAPTURE(after);
        const auto before = r.chunks(r.edited)[0].flags;
        const std::size_t at = 1501 + (cut + after - 1501) / 3 * 3;
        REQUIRE(at < 1501 + thai.size());
        r.edit(at, at + 3, "\u0E2E");
        CHECK(r.chunks(r.edited)[0].end == cut);
        CHECK(r.chunks(r.edited)[0].flags != before);
        CHECK(r.difference() == "");
    }
}

TEST_CASE("random edits around the cuts of a long line leave the breaks of a new layout") {
    std::mt19937 rng(0x11b5);
    const std::vector<std::string> parts = {
        "a", "word", "-", "/", "\u2014", " ", " ", " ", "\t", "1", "2", ".", ",", " .", " ,", "$", "%", "(", ")", "\"",
        "\u201C", "\u201D", "\u00AB", "\u00BB", "\u4E2D", "\u6587", "\u3002", "\u300C", "\uAC00", "\u1100", "\u1161",
        "\u0301", "\u0301\u0301\u0301\u0301\u0301\u0301", "\u200D", "\U0001F1EF", "\U0001F469", "\U0001F3FD",
        "\u0E01", "\u0E40\u0E32", "\u0E48", "\u1780\u17D2", "\u0915\u094D", "\u05D0", "\u00A0"};
    const auto text = [&](std::size_t bytes) {
        std::string s;
        while (s.size() < bytes) {
            const std::string& part = parts[rng() % parts.size()];
            const std::size_t times = rng() % 60 == 0 ? 1 + rng() % 200 : 1;
            for (std::size_t k = 0; k < times && s.size() < bytes; ++k) s += part;
        }
        return s;
    };
    const auto thai = [&](std::size_t letters) {
        std::string s;
        for (; letters > 0; --letters) s += std::string("\xE0\xB8") + static_cast<char>(0x81 + rng() % 46);
        return s;
    };
    for (int round = 0; round < 30; ++round) {
        // Every third text is mostly runs for the word breaker, longer than the rules look ahead.
        const bool words = round % 3 != 0, runs = round % 3 == 2;
        CAPTURE(round);
        std::string start = text(runs ? 500 : 3000 + rng() % 5000);
        while (runs && start.size() < 6000) start += thai(100 + rng() % 700) + text(1 + rng() % 40);
        Reuse r(start, words);
        for (int n = 0; n < 50; ++n) {
            CAPTURE(n);
            const std::string now = r.edited.text();
            const auto& chunks = r.chunks(r.edited);
            const auto cut = static_cast<std::ptrdiff_t>(chunks[rng() % chunks.size()].end);
            if (const auto c = static_cast<std::size_t>(cut); rng() % 3 == 0 && now[c - 1] == ' ') {
                // A break at the cut that something up to the whole reach behind it decides.
                const std::string stop = "." + repeat("\u0301", rng() % 130);
                r.edit(c, c, stop + "a");
                REQUIRE(r.difference() == "");
                r.edit(c + stop.size(), c + stop.size() + 1, "5");
                REQUIRE(r.difference() == "");
                continue;
            }
            const std::ptrdiff_t far = rng() % 4 == 0 ? 300 : runs && rng() % 2 == 0 ? 1500 : 6;
            const auto place = [&](std::ptrdiff_t at) {
                auto i = static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(at, 0, std::ssize(now)));
                while (i < now.size() && (static_cast<unsigned char>(now[i]) & 0xC0) == 0x80) ++i;
                return i;
            };
            const auto offset = static_cast<std::ptrdiff_t>(rng() % static_cast<unsigned>(2 * far + 1)) - far;
            const std::size_t from = place(cut + offset);
            const std::size_t to = rng() % 3 == 0 ? from : place(static_cast<std::ptrdiff_t>(from) + 1 + rng() % 3);
            r.edit(from, to, rng() % 4 == 0 ? std::string() : runs ? thai(1) : parts[rng() % parts.size()]);
            REQUIRE(r.difference() == "");
        }
    }
}

TEST_CASE("an edit in a long line breaks only the chunks around it again") {
    std::mt19937 rng(7);
    std::string line;
    while (line.size() < 100000) line += std::string(1 + rng() % 9, 'w') + (rng() % 5 == 0 ? "-1,234.50 " : " ");
    Fixture f(line, 600);
    f.focus();
    // The rules read the measured chunks and the one before them, which may look into them.
    constexpr std::uint64_t kPerChunk = 3 * (wb::TextEdit::kChunkBytes + wb::detail::kLineBreakReach);
    for (const std::size_t at : {std::size_t{40}, std::size_t{50000}, line.size()}) {
        CAPTURE(at);
        f.te.setSelection(caretAt(0, at));
        f.ctx.update(0);
        const std::uint64_t before = wb::detail::unicodeSteps(), chunks = f.te.stats().chunksMeasured;
        f.type("x");
        const std::uint64_t measured = f.te.stats().chunksMeasured - chunks;
        CHECK(measured <= 4);
        CHECK(wb::detail::unicodeSteps() - before <= (measured + 1) * kPerChunk);
    }
}

namespace {

// Two breaks near the ends of twelve Thai letters: in five cells these take four lines, not three.
void nearEnds(std::string_view, std::vector<std::uint32_t>& breaks) { breaks.insert(breaks.end(), {3, 33}); }
// Three lines of four letters.
void inFours(std::string_view, std::vector<std::uint32_t>& breaks) { breaks.insert(breaks.end(), {12, 24}); }

// Twelve Thai letters in five cells, in an editor, a plain label and a rich one.
struct ThaiTexts : Fixture {
    static constexpr std::string_view kThai =
        "\u0E01\u0E02\u0E04\u0E07\u0E08\u0E09\u0E0A\u0E0B\u0E01\u0E02\u0E04\u0E07";
    wb::Label& plain = col.add<wb::Label>(std::string(kThai));
    wb::Label& rich = col.add<wb::Label>("");
    float line = 0;

    ThaiTexts() : Fixture(kThai, 5 * kCell + 1 + 2 * kX) {
        rich.setRichText({{wb::RichSpan{.text = std::string(kThai.substr(0, 6))},
                           wb::RichSpan{.text = std::string(kThai.substr(6))}}});
        for (wb::Label* l : {&plain, &rich}) {
            l->setWrap(true);
            l->setStylePatch(wb::StylePatch{.padding = wb::Insets{kX, 0, kX, 0}});
        }
        ctx.update(0);
        line = ctx.fonts().metricsFor({}, plain.style().fontSize, 1).lineHeight;
    }
    void check(long count, std::size_t second) {
        CHECK(rows() == count);
        CHECK(rowStart(1) == TextPosition{0, second});
        CHECK(std::lround(plain.bounds().h / line) == count);
        CHECK(std::lround(rich.bounds().h / line) == count);
    }
};

}  // namespace

TEST_CASE("the word breaker reaches every text") {
    ThaiTexts f;
    const std::string thai(ThaiTexts::kThai);
    const auto check = [&](const char* when, long rows, std::size_t second) {
        CAPTURE(when);
        f.check(rows, second);
    };
    check("without", 3, 15);
    f.ctx.setWordBreaker(nearEnds);
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(0);
    check("set", 4, 3);
    // It stays with the Context when the fonts change.
    f.ctx.setFontProvider(std::make_unique<wb::MonoTestFont>());
    f.ctx.update(0);
    check("new fonts", 4, 3);
    f.ctx.setWordBreaker(inFours);
    f.ctx.update(0);
    check("another", 3, 12);
    // Set on the provider, behind the Context's back.
    f.ctx.fonts().setWordBreaker(nearEnds);
    f.ctx.update(0);
    check("on the provider", 4, 3);
    f.ctx.setWordBreaker({});
    f.ctx.update(0);
    check("removed", 3, 15);
    f.ctx.setWordBreaker(nearEnds);
    f.ctx.update(0);
    check("set again", 4, 3);

    // One that throws counts as none, and update() throws what it threw, once.
    int calls = 0;
    f.ctx.setWordBreaker([&](std::string_view, std::vector<std::uint32_t>& breaks) {
        ++calls;
        breaks.push_back(3);
        throw std::runtime_error("no dictionary");
    });
    CHECK_THROWS_WITH_AS(f.ctx.update(0), "no dictionary", std::runtime_error);
    CHECK(calls > 0);
    check("throwing", 3, 15);
    CHECK_NOTHROW(f.ctx.update(0));
    // Also when the layout that asked was no update's, and the provider is gone by then.
    f.ctx.fonts().shapeFor(thai, {}, 14, 1, {.maxWidth = 20, .wrap = true});
    f.ctx.setFontProvider(nullptr);
    f.ctx.setWordBreaker({});
    CHECK_THROWS_WITH_AS(f.ctx.update(0), "no dictionary", std::runtime_error);
    CHECK_NOTHROW(f.ctx.update(0));
    check("removed again", 3, 15);
}

TEST_CASE("a word breaker may replace or remove itself while it runs") {
    for (const bool onProvider : {false, true})
        for (const bool remove : {false, true}) {
            CAPTURE(onProvider);
            CAPTURE(remove);
            ThaiTexts f;
            const auto set = [&](wb::WordBreaker w) {
                if (onProvider) f.ctx.fonts().setWordBreaker(std::move(w));
                else f.ctx.setWordBreaker(std::move(w));
            };
            int calls = 0;
            // Its own state, read after the change: gone if the function were.
            const std::vector<std::uint32_t> own(100, 12);
            set([&, own](std::string_view, std::vector<std::uint32_t>& breaks) {
                ++calls;
                if (remove) set({});
                else set(nearEnds);
                breaks.push_back(own[99]);
            });
            f.ctx.update(0);
            CHECK(calls == 1);
            f.ctx.update(0);
            if (remove) f.check(3, 15);
            else f.check(4, 3);
            CHECK(calls == 1);
        }
}

TEST_CASE("one endless character or a flood of flags in a long line costs linear work") {
    for (const char* unit : {"\u0301", "\U0001F1EF", "\u200D", "\u0E48", "\u1100"}) {
        CAPTURE(unit);
        for (const bool words : {false, true}) {
            std::string line = "a";
            while (line.size() < 60000) line += unit;
            Fixture f("", 600);
            if (words) f.ctx.setWordBreaker(everyThird);
            const std::uint64_t before = wb::detail::unicodeSteps();
            f.te.setText(line);
            f.ctx.update(0);
            CHECK(wb::detail::unicodeSteps() - before <= 12 * line.size());
            // However long, a character stays in one row.
            if (std::string_view(unit) == "\u1100") CHECK(f.rows() == 2);
        }
    }
}

TEST_CASE("a provider that wraps another one passes the word breaker on") {
    // As FontProvider::wordBreaker says.
    struct Wrapper : wb::MonoTestFont {
        wb::MonoTestFont inner;
        std::uint64_t passed = 0;
        void pass() {
            if (passed == wordBreakerGeneration()) return;
            inner.setWordBreaker(wordBreaker() ? *wordBreaker() : wb::WordBreaker{});
            passed = wordBreakerGeneration();
        }
        wb::GlyphRun shape(std::string_view s, std::string_view family, float size, float scale,
                           const wb::TextOptions& o) override {
            pass();
            return inner.shape(s, family, size, scale, o);
        }
    } f;
    const auto lines = [](wb::FontProvider& p) {
        return p.shape(ThaiTexts::kThai, {}, 10, 1, {.maxWidth = 30, .wrap = true}).lineCount;
    };
    CHECK(lines(f) == 3);
    f.setWordBreaker(nearEnds);
    CHECK(lines(f) == 4);
    // What the inner one was given stays good after the outer one's is gone.
    f.setWordBreaker({});
    CHECK(lines(f.inner) == 4);
    CHECK(lines(f) == 3);
}

// ---- whole Korean words ------------------------------------------------------------------------------

namespace {

// Five cells wide: two lines with breaks between the letters ("x xxxx" and "x x"), three with whole words.
constexpr std::string_view kKorean = "\uAC00 \uB098\uB2E4\uB77C\uB9C8 \uBC14";

// Counts the calls that wrap, with TextOptions::keepKoreanWords and without.
struct OptionsFont : wb::MonoTestFont {
    int whole = 0, cut = 0;
    WB_TEST_NOINLINE wb::GlyphRun shape(std::string_view s, std::string_view family, float size, float scale,
                                        const wb::TextOptions& o) override {
        if (o.wrap) ++(o.keepKoreanWords ? whole : cut);
        return MonoTestFont::shape(s, family, size, scale, o);
    }
    WB_TEST_NOINLINE wb::GlyphRun shapeRunsFor(std::span<const wb::TextRun> runs, float scale,
                                               const wb::TextOptions& o) override {
        if (o.wrap) ++(o.keepKoreanWords ? whole : cut);
        return MonoTestFont::shapeRunsFor(runs, scale, o);
    }
};

// Draws wrapped text with the public calls.
struct DrawnText : wb::Widget {
    wb::TextSpec spec(float width) const {
        wb::TextSpec s;
        s.options.maxWidth = width;
        s.options.wrap = true;
        return s;
    }
    wb::Size measure(wb::Size available) override { return measureText(kKorean, spec(available.w)); }
    void paint(wb::Painter& p) override {
        drawText(p, kKorean, bounds(), spec(bounds().w));
        drawTextAt(p, kKorean, {bounds().x, bounds().y}, spec(bounds().w));
    }
};

}  // namespace

TEST_CASE("a word longer than the line") {
    // Eight letters in three cells are cut between two characters, never inside one.
    const std::string word = "\uB300\uD55C\uBBFC\uAD6D\uC11C\uC6B8\uC2DC\uCCAD";
    const std::string jamo = "\u1112\u1161\u11AB\u1100\u116E\u11A8\u1100\u1161\u11A8";
    wb::MonoTestFont font;
    const float width = 3 * kCell + 1;
    const wb::TextOptions o{.maxWidth = width, .wrap = true, .keepKoreanWords = true};
    CHECK(lineStarts(font.shapeFor(word, {}, 14, 1, o)) == std::vector<std::size_t>{0, 9, 18});
    // A short word before it stays on its own line.
    CHECK(lineStarts(font.shapeFor("\uAC00 " + word, {}, 14, 1, o)) == std::vector<std::size_t>{0, 4, 13, 22});
    CHECK(lineStarts(font.shapeFor(jamo, {}, 14, 1, o)) == std::vector<std::size_t>{0, 9, 18});
    for (const std::string& text : {word, "\uAC00 " + word, jamo}) {
        CAPTURE(text);
        const std::vector<std::size_t> starts = lineStarts(font.shapeFor(text, {}, 14, 1, o));
        Fixture f("", width + 2 * kX);
        f.ctx.setKeepKoreanWords(true);
        f.te.setText(text);
        f.ctx.update(0);
        REQUIRE(f.rows() == static_cast<long>(starts.size()));
        for (std::size_t r = 0; r < starts.size(); ++r) CHECK(f.rowStart(r).column == starts[r]);
    }
    // No room at all never cuts one: the min-content width is that of the widest word.
    const auto cells = [&](bool on) {
        return std::lround(font.measureFor("\uAC00 " + word, {}, 14, 1,
                                           {.maxWidth = 0, .wrap = true, .keepKoreanWords = on}).w / kCell);
    };
    CHECK(cells(true) == 8);
    CHECK(cells(false) == 1);
}

TEST_CASE("switching it lays labels, rich text, toggles and editors out again") {
    Fixture f(kKorean, 5 * kCell + 1 + 2 * kX);
    CHECK_FALSE(f.ctx.keepKoreanWords());
    auto& plain = f.col.add<wb::Label>(std::string(kKorean));
    auto& rich = f.col.add<wb::Label>("");
    rich.setRichText({{wb::RichSpan{.text = std::string(kKorean.substr(0, 7))},
                       wb::RichSpan{.text = std::string(kKorean.substr(7))}}});
    auto& drawn = f.col.add<DrawnText>();
    for (wb::Label* l : {&plain, &rich}) {
        l->setWrap(true);
        l->setStylePatch(wb::StylePatch{.padding = wb::Insets{kX, 0, kX, 0}});
    }
    drawn.layout().margin = {kX, 0, kX, 0};
    auto& box = f.col.add<wb::Checkbox>(std::string(kKorean));
    box.setWrap(true);
    box.layout().crossAlign = wb::Align::Start;
    f.ctx.update(0);
    // Room for five cells beside the box, whose line is no taller than the text's.
    box.layout().preferred.w = box.measure({HUGE_VALF, HUGE_VALF}).w - 3 * kCell + 1;
    box.invalidateLayout();
    f.win.resize({400, 400});
    f.te.layout().preferred.w = plain.layout().preferred.w = rich.layout().preferred.w = 5 * kCell + 1 + 2 * kX;
    drawn.layout().preferred.w = 5 * kCell + 1;
    for (wb::Widget* w : {static_cast<wb::Widget*>(&f.te), static_cast<wb::Widget*>(&plain),
                          static_cast<wb::Widget*>(&rich), static_cast<wb::Widget*>(&drawn)})
        w->layout().crossAlign = wb::Align::Start;
    f.ctx.update(0);
    const float line = f.ctx.fonts().metricsFor({}, plain.style().fontSize, 1).lineHeight;
    const auto check = [&](const char* when, long rows, std::size_t second) {
        CAPTURE(when);
        CHECK(f.rows() == rows);
        CHECK(f.rowStart(1) == TextPosition{0, second});
        for (const wb::Widget* w : std::initializer_list<const wb::Widget*>{&plain, &rich, &drawn, &box})
            CHECK(std::lround((w->bounds().h - (w == &box ? box.style().padding.top + box.style().padding.bottom : 0.f)) /
                              line) == rows);
    };
    const auto narrowest = [&](wb::Label& l) { return std::lround((l.measure({0, 0}).w - 2 * kX) / kCell); };
    check("off", 2, 13);
    CHECK(narrowest(plain) == 1);
    CHECK(narrowest(rich) == 1);
    f.ctx.paintWindow(f.win);
    f.ctx.setKeepKoreanWords(true);
    CHECK(f.ctx.keepKoreanWords());
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(0);
    check("on", 3, 4);
    CHECK(narrowest(plain) == 4);
    CHECK(narrowest(rich) == 4);
    // The same value again does nothing.
    f.ctx.paintWindow(f.win);
    f.ctx.update(0);
    const std::uint64_t epoch = f.win.layoutEpoch();
    f.ctx.setKeepKoreanWords(true);
    CHECK(f.win.layoutEpoch() == epoch);
    // It stays with the Context when the fonts change.
    f.ctx.setFontProvider(std::make_unique<wb::MonoTestFont>());
    f.ctx.update(0);
    check("new fonts", 3, 4);
    f.ctx.setKeepKoreanWords(false);
    CHECK(f.win.layoutEpoch() != epoch);
    f.ctx.update(0);
    check("off again", 2, 13);
}

TEST_CASE("every widget that wraps passes whole Korean words on") {
    const std::string text(kKorean);
    for (const bool on : {false, true}) {
        CAPTURE(on);
        // Each in a Context of its own, so that one that wraps nothing is seen.
        const auto shows = [&](const char* what, auto&& make) {
            CAPTURE(what);
            wb::Context ctx;
            auto owned = std::make_unique<OptionsFont>();
            const OptionsFont& font = *owned;
            ctx.setFontProvider(std::move(owned));
            ctx.setKeepKoreanWords(on);
            auto& win = ctx.createWindow({.size{400, 300}});
            auto& col = win.root().add<wb::Column>();
            ctx.update(0);
            make(win, col);
            ctx.update(0);
            ctx.update(1);
            ctx.paintWindow(win);
            CHECK((on ? font.whole : font.cut) > 0);
            CHECK((on ? font.cut : font.whole) == 0);
        };
        shows("label", [&](wb::Window&, wb::Column& c) { c.add<wb::Label>(text).setWrap(true); });
        shows("rich label", [&](wb::Window&, wb::Column& c) {
            c.add<wb::Label>("").setRichText({{wb::RichSpan{.text = text}}}).setWrap(true);
        });
        shows("reserved text", [&](wb::Window&, wb::Column& c) {
            c.add<wb::Label>("").setReserveText(text).setWrap(true);
        });
        shows("checkbox", [&](wb::Window&, wb::Column& c) { c.add<wb::Checkbox>(text).setWrap(true); });
        shows("drawn text", [&](wb::Window&, wb::Column& c) { c.add<DrawnText>(); });
        shows("toast", [&](wb::Window& w, wb::Column&) { wb::notify(w, text); });
        shows("tooltip", [&](wb::Window& w, wb::Column& c) { w.showTooltip(c.add<wb::Button>("a"), text); });
    }
}

TEST_CASE("an edit inside a Korean word equals a fresh editor") {
    std::mt19937 rng(0x14b0);
    const std::vector<std::string> parts = {
        "\uD55C", "\uAD6D\uC5B4", "\uAC00\uB098\uB2E4\uB77C", "\u1112\u1161\u11AB", "\u1100", "\u1161", "\u11A8",
        "\u314B\u314B", "\uFFA1", " ", " ", " ", "a", "word", "3", "12", "%", ".", ",", "-", "/", "(", ")", "\u201C",
        "\u201D", "\"", "\t", "\u302E", "\u0301", "\u4E2D", "\u3002", "\u3072", "\u05D0"};
    const auto text = [&](std::size_t bytes) {
        std::string s;
        while (s.size() < bytes) {
            const std::string& part = parts[rng() % parts.size()];
            // Now and then a word longer than the line, than the rules look ahead or than a chunk.
            const std::size_t times = rng() % 60 == 0 ? 1 + rng() % 900 : 1;
            for (std::size_t k = 0; k < times && s.size() < bytes; ++k) s += part;
        }
        return s;
    };
    for (int round = 0; round < 24; ++round) {
        CAPTURE(round);
        const bool small = round % 3 == 0;
        Reuse r(text(small ? 60 + rng() % 300 : 3000 + rng() % 5000), round % 2 == 0, round % 6 != 5,
                small ? 100.f : 600.f);
        bool on = round % 6 != 5;
        for (int n = 0; n < 40; ++n) {
            CAPTURE(n);
            const std::string now = r.edited.text();
            const auto& chunks = r.chunks(r.edited);
            const auto place = [&](std::size_t i) {
                i = std::min(i, now.size());
                while (i < now.size() && (static_cast<unsigned char>(now[i]) & 0xC0) == 0x80) ++i;
                return i;
            };
            // Anywhere, or around a cut between two chunks.
            const std::size_t cut = chunks.empty() ? 0 : chunks[rng() % chunks.size()].end;
            const std::size_t from =
                place(rng() % 2 == 0 ? rng() % (now.size() + 1) : cut - std::min<std::size_t>(cut, rng() % 12) + rng() % 6);
            const std::size_t to = rng() % 2 == 0 ? from : place(from + 1 + rng() % 12);
            // Now and then the setting changes between two edits.
            if (rng() % 12 == 0) r.ctx.setKeepKoreanWords(on = !on);
            r.edit(from, to, rng() % 4 == 0 ? std::string() : parts[rng() % parts.size()]);
            REQUIRE(r.difference() == "");
            const auto& a = *wb::TestAccess::textEdit(r.edited).layouts[0];
            const auto& b = *wb::TestAccess::textEdit(r.fresh).layouts[0];
            REQUIRE(a.rows == b.rows);
            REQUIRE(a.segments.size() == b.segments.size());
            bool same = true;
            for (std::size_t i = 0; i < a.segments.size(); ++i)
                same = same && a.segments[i].begin == b.segments[i].begin && a.segments[i].end == b.segments[i].end &&
                       a.segments[i].row == b.segments[i].row && std::fabs(a.segments[i].x - b.segments[i].x) < 0.05f;
            REQUIRE(same);
            // The breaks of the whole line in one call, by the setting as it is now.
            const std::string line = r.edited.text();
            std::vector<std::uint32_t> breaks;
            wb::detail::LineBreakState state;
            const wb::WordBreaker* words = wb::detail::wordBreakerOf(r.ctx.fonts());
            wb::detail::lineBreaks(line, 0, line.size(), state, words, breaks, on);
            for (const wb::detail::Chunk& c : a.chunks)
                if (c.end < line.size())
                    REQUIRE(c.breakAfter == std::ranges::binary_search(breaks, static_cast<std::uint32_t>(c.end)));
        }
    }
}

TEST_CASE("Korean text that is composed and undone wraps as a fresh editor's") {
    // Rows of five cells: whole words make two of them, and three with the letter x in the second word, where
    // breaks between the letters make two.
    const std::string head = "\uAC00\uB098\uB2E4 \uB77C", tail = "\uB9C8\uBC14 \uC0AC", x = "\uC544";
    Reuse r(head + tail, false, true, 5 * kCell + 1 + 2 * kX);
    for (wb::TextEdit* te : {&r.edited, &r.fresh}) te->setHeightInLines(1, 0);  // measure() counts every row
    const auto rows = [](wb::TextEdit& te) { return std::lround((te.measure({1e6f, 1e9f}).h - kPadH) / kLine); };
    const auto compose = [&](const std::string& s) {
        r.ctx.queueEvent(r.win.id(), wb::TextEditingEvent{s, -1, -1});
        r.ctx.update(0);
    };
    // The editor as it is, and another that has the text it shows.
    const auto check = [&](const std::string& when, const std::string& shown, long want) {
        CAPTURE(when);
        r.fresh.setText(shown);
        r.ctx.update(0);
        CHECK(rows(r.edited) == want);
        CHECK(rows(r.fresh) == want);
    };
    r.edited.focus();
    r.edited.setSelection(caretAt(0, head.size()));
    r.ctx.update(0);
    check("before", head + tail, 2);
    compose(x);
    check("composing", head + x + tail, 3);
    r.ctx.setKeepKoreanWords(false);
    r.ctx.update(0);
    check("composing, off", head + x + tail, 2);
    r.ctx.setKeepKoreanWords(true);
    r.ctx.update(0);
    check("composing, on again", head + x + tail, 3);
    compose("");
    check("cancelled", head + tail, 2);
    compose(x);
    r.ctx.queueEvent(r.win.id(), wb::TextInputEvent{x});
    r.ctx.update(0);
    REQUIRE(r.edited.text() == head + x + tail);
    check("committed", head + x + tail, 3);
    CHECK(r.difference() == "");
    r.edited.undo();
    r.ctx.update(0);
    REQUIRE(r.edited.text() == head + tail);
    check("undone", head + tail, 2);
    CHECK(r.difference() == "");
}

TEST_CASE("a provider that wraps another passes it on") {
    // Options go through whole, so there is nothing to tell the inner one.
    struct Wrapper : wb::FontProvider {
        wb::MonoTestFont inner;
        wb::FontMetrics metrics(std::string_view family, float size, float scale) override {
            return inner.metrics(family, size, scale);
        }
        wb::Size measure(std::string_view s, std::string_view family, float size, float scale,
                         const wb::TextOptions& o) override {
            return inner.measure(s, family, size, scale, o);
        }
        wb::GlyphRun shape(std::string_view s, std::string_view family, float size, float scale,
                           const wb::TextOptions& o) override {
            return inner.shape(s, family, size, scale, o);
        }
        std::vector<wb::CaretStop> caretStops(std::string_view s, std::string_view family, float size,
                                              float scale) override {
            return inner.caretStops(s, family, size, scale);
        }
    };
    wb::Context ctx;
    ctx.setFontProvider(std::make_unique<Wrapper>());
    wb::TextOptions o{.maxWidth = 5 * kCell + 1, .wrap = true};
    wb::TextRun run;
    run.utf8 = kKorean;
    run.size = 14;
    const auto lines = [&] {
        const int n = ctx.fonts().shapeFor(kKorean, {}, 14, 1, o).lineCount;
        CHECK(ctx.fonts().shapeRunsFor({&run, 1}, 1, o).lineCount == n);
        CHECK(std::lround(ctx.fonts().measureFor(kKorean, {}, 14, 1, o).h / kLine) == n);
        // The cache keeps the two apart.
        CHECK(ctx.textCache().shape(ctx.fonts(), kKorean, "", 14, 1, o)->lineCount == n);
        CHECK(ctx.textCache().shapeRuns(ctx.fonts(), {&run, 1}, 1, o)->lineCount == n);
        CHECK(std::lround(ctx.textCache().measure(ctx.fonts(), kKorean, "", 14, 1, o).h / kLine) == n);
        return n;
    };
    CHECK(lines() == 2);
    o.keepKoreanWords = true;
    CHECK(lines() == 3);
    // With a line limit, which the default calls add on top.
    o.maxLines = 2;
    const wb::GlyphRun cut = ctx.fonts().shapeFor(kKorean, {}, 14, 1, o);
    CHECK(cut.lineCount == 2);
    CHECK(cut.elided);
    CHECK(lineStarts(cut) == std::vector<std::size_t>{0, 4});
}
