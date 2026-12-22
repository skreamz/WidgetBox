#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "text_edit_detail.hpp"
#include "text_segment.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high.
// The editor's padding is {8, 6, 8, 6}: in a 100 x 400 window the text box is {8, 6, 84, 388},
// ten cells wide, and row r's top is at 6 + 16.8 r (unscrolled).

namespace {

using wb::Key;
using wb::PointerAction;
using wb::TextPosition;
using wb::TextSelection;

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

TEST_CASE("canBreakBetween follows the tailored line-break rules") {
    using wb::detail::canBreakBetween;
    CHECK(canBreakBetween(U' ', U'a'));
    CHECK_FALSE(canBreakBetween(U'a', U'b'));
    CHECK(canBreakBetween(U'-', U'b'));
    CHECK_FALSE(canBreakBetween(U'a', U')'));
    CHECK_FALSE(canBreakBetween(U'(', U'a'));
    CHECK(canBreakBetween(0x4E00, 0x4E01));
    CHECK_FALSE(canBreakBetween(0x4E00, 0x3002));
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

TEST_CASE("a one-unit viewport gives one caret stop per row") {
    // a, b with a combining acute, c, U+4E00, d: six code points, six stops past the start.
    const std::string text = "ab\xCC\x81" "c\xE4\xB8\x80" "d";
    Fixture f(text, 17);
    REQUIRE(f.te.bounds().w - 16 == doctest::Approx(1));
    const std::vector<std::size_t> starts{0, 1, 2, 4, 5, 8};
    CHECK(f.rows() == 6);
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
