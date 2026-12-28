// TextEdit with right-to-left and mixed text: where each row's text stands, edits that keep part of a line's
// layout, the caret on screen, and what is painted on a range.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "bidi_support.hpp"
#include "caret_moves.hpp"
#include "test_support.hpp"
#include "text_edit_detail.hpp"
#include "touch_selection.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/detail/unicode_text.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/theme.hpp"

// MonoTestFont at the theme's size 14: a character is 8.4 wide and a line 16.8 high. The text box starts at
// {8, 6}. In these tests a capital letter stands for a Hebrew one, and columns are in bytes: two for each.

namespace {

using wb::CaretStop;
using wb::DecorationKind;
using wb::Key;
using wb::PointerAction;
using wb::PointerType;
using wb::TextDirection;
using wb::TextPosition;
using wb::TextRange;
using wb::TextSelection;
using wb::test::bidiText;

constexpr float kCell = 8.4f;
constexpr float kLine = 16.8f;
constexpr float kX = 8;
constexpr float kY = 6;
// A cell of a size whose sums are exact, for tabs: on a tab stop a rounding error is worth a whole tab.
constexpr float kEvenSize = 10;
constexpr float kEven = 6;
constexpr wb::Color kSel{10, 200, 30, 255};
constexpr wb::Color kMark{200, 10, 30, 255};

using Impl = std::remove_cvref_t<decltype(wb::TestAccess::textEdit(std::declval<const wb::TextEdit&>()))>;

wb::Modifiers ctrl() { return {.ctrl = true}; }
wb::Modifiers shift() { return {.shift = true}; }

struct Fix {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextEdit& te = col.add<wb::TextEdit>();

    // `cells` 0: not wrapped, 60 cells wide. `fontSize` 0: the theme's.
    explicit Fix(std::string_view text = {}, int cells = 0, TextDirection d = TextDirection::Auto, float fontSize = 0)
        : win(ctx.createWindow({.size{16 + kCell * static_cast<float>(cells > 0 ? cells : 60) + 0.5f, 400}})) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
        th->rule({"TextEdit", "", {}, "selection"}, {.background = kSel});
        th->rule({"TextDecoration", "mark", {}, ""}, {.background = kMark, .foreground = kMark, .border = kMark});
        if (fontSize > 0) th->rule({"TextEdit"}, {.fontSize = fontSize});
        ctx.setTheme(th);
        te.setTextDirection(d);
        te.setText(bidiText(text));
        if (cells > 0) te.setWrapMode(wb::WrapMode::Viewport);
        te.layout().stretch = 1;
        ctx.update(0);
        te.focus();
        ctx.update(0);
    }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
    }
    void type(std::string_view s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{bidiText(s)});
        ctx.update(0);
    }
    static wb::Vec2 at(float cells, int row = 0) {
        return {kX + kCell * cells, kY + kLine * (static_cast<float>(row) + 0.5f)};
    }
    void ptr(PointerAction a, wb::Vec2 p, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::PointerEvent{.action = a, .pos = p, .mods = m});
        ctx.update(0);
    }
    void click(float cells, int row = 0, wb::Modifiers m = {}) {
        ctx.update(1);  // no double click
        ptr(PointerAction::Down, at(cells, row), m);
        ptr(PointerAction::Up, at(cells, row), m);
    }
    float caretX() const {
        const auto a = te.textInputArea();
        REQUIRE(a);
        return a->cursorX;
    }
    int cell() const { return static_cast<int>(std::lround(caretX() / kCell)); }
    int row() const {
        const auto a = te.textInputArea();
        REQUIRE(a);
        return static_cast<int>(std::lround((a->rect.y - kY) / kLine));
    }
    std::pair<int, int> place() const { return {row(), cell()}; }
    const wb::detail::LineLayout& line(std::size_t l) const {
        const auto& d = wb::TestAccess::textEdit(te);
        REQUIRE(l < d.layouts.size());
        REQUIRE(d.layouts[l]);
        return *d.layouts[l];
    }
};
using Place = std::pair<int, int>;

// Whether the primary caret is drawn inside the text box. A wrapped row does not scroll across: beside blanks that
// hang past its edge the caret is out there with them.
bool caretInView(const Fix& f) {
    const auto r = f.te.caretRect();
    if (!r) return false;
    const auto& d = wb::TestAccess::textEdit(f.te);
    const wb::detail::LineLayout& L = f.line(d.sels[d.primary].caret.line);
    const std::size_t col = d.sels[d.primary].caret.column;
    const float x = d.origin().x + Impl::xOf(L, col, d.trailing[d.primary]);
    const wb::Rect box = d.textBox();
    const bool across = std::isfinite(L.wrapWidth) || (x > box.x - 0.5f && x < box.x + box.w + 0.5f);
    return across && r->y > box.y - 0.5f && r->y + r->h < box.y + box.h + 0.5f;
}

// Solid rects of a colour as {row, from, to}, in cells.
std::vector<std::array<int, 3>> boxesOf(Fix& f, wb::Color col) {
    std::vector<std::array<int, 3>> out;
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    const std::uint32_t packed = col.packABGR();
    for (const auto& cmd : dl.commands) {
        if (cmd.effect != wb::Effect::Solid) continue;
        for (std::uint32_t i = cmd.indexOffset; i + 5 < cmd.indexOffset + cmd.indexCount; i += 3) {
            const auto& a = dl.vertices[dl.indices[i]];
            const auto& b = dl.vertices[dl.indices[i + 1]];
            const auto& c = dl.vertices[dl.indices[i + 2]];
            if (a.color != packed || b.color != packed || c.color != packed) continue;
            if (a.pos.y != b.pos.y || b.pos.x != c.pos.x || !(b.pos.x - a.pos.x > 2) || !(c.pos.y > b.pos.y)) continue;
            out.push_back({static_cast<int>(std::lround((a.pos.y - kY) / kLine)),
                           static_cast<int>(std::lround((a.pos.x - kX) / kCell)),
                           static_cast<int>(std::lround((b.pos.x - kX) / kCell))});
        }
    }
    return out;
}
using Boxes = std::vector<std::array<int, 3>>;

// What a row's stops are, made without the editor: the cells of `s` between two bytes in the order UAX #9 gives
// them, tabs measured in text order, and the blanks that hang past the edge of a right-to-left row (Ruling 28).
std::vector<CaretStop> plainRow(std::string_view s, const wb::detail::BidiParagraph& p, std::size_t a, std::size_t b,
                                float wrap, float cell) {
    std::vector<CaretStop> out;
    std::vector<float> w;
    float pen = 0;
    for (std::size_t i = a; i < b;) {
        out.push_back({static_cast<std::uint32_t>(i), 0, 0, false});
        const char32_t cp = wb::detail::decodeUtf8(s, i);
        w.push_back(cp == U'\t' ? wb::detail::tabAdvance(pen, 4 * cell)
                    : wb::detail::isControl(cp) || wb::detail::isBidiControl(cp) ? 0.f
                                                                                : cell);
        pen += w.back();
    }
    out.push_back({static_cast<std::uint32_t>(b), 0, 0, false});
    float x = 0;
    const auto place = [&](std::size_t k, bool rtl) {
        out[k].x = rtl ? x + w[k] : x;
        out[k].rtl = rtl;
        out[k + 1].before = rtl ? x : x + w[k];
        x += w[k];
    };
    if (p.runs.empty()) {
        for (std::size_t k = 0; k < w.size(); ++k) place(k, false);
    } else {
        for (const wb::detail::BidiRun& r : wb::detail::visualRuns(p, s, static_cast<std::uint32_t>(a),
                                                                   static_cast<std::uint32_t>(b))) {
            const auto idx = [&](std::uint32_t byte) {
                return static_cast<std::size_t>(std::ranges::lower_bound(out, byte, {}, &CaretStop::byte) - out.begin());
            };
            const std::size_t lo = idx(r.begin), hi = idx(r.end);
            if (r.level & 1)
                for (std::size_t k = hi; k > lo; --k) place(k - 1, true);
            else
                for (std::size_t k = lo; k < hi; ++k) place(k, false);
        }
    }
    out.front().before = out.front().x;
    out.back().x = out.back().before;
    if (p.base == 1 && x > wrap) {
        // All after the last cluster that shows: a mark without width among the blanks holds nothing.
        float room = 0;
        for (std::size_t k = w.size(); k > 0 && (w[k - 1] == 0 || s[out[k - 1].byte] == ' ' || s[out[k - 1].byte] == '\t'); --k)
            room += w[k - 1];
        const float shift = std::min(x - wrap, room);
        for (CaretStop& st : out) {
            st.x -= shift;
            st.before -= shift;
        }
    }
    return out;
}

wb::detail::BidiParagraph levelsOf(std::string_view s, TextDirection d) {
    if (d != TextDirection::RightToLeft && !wb::detail::needsBidi(s)) return {};
    return wb::detail::resolveBidi(s, d);
}

// Every stop of a line of the editor beside the reference's. Returns whether all are right.
bool placedAsPlain(const wb::detail::LineLayout& L, std::string_view s, TextDirection d, float cell,
                   const wb::WordBreaker* words = nullptr) {
    const wb::detail::BidiParagraph p = levelsOf(s, d);
    if (L.mixed() != !p.runs.empty() || L.rtl() != (p.base == 1)) return false;
    if (s.empty()) return L.rows == 1;
    // The rows, as breakLines cuts them.
    std::vector<wb::detail::Cluster> cs;
    for (std::size_t i = 0; i < s.size();) {
        const std::size_t at = i;
        const char32_t cp = wb::detail::decodeUtf8(s, i);
        const bool none = wb::detail::isControl(cp) || wb::detail::isBidiControl(cp);
        cs.push_back({static_cast<std::uint32_t>(at), none ? 0.f : cell, cp == U' ' || cp == U'\t', cp == U'\t'});
    }
    const auto rows = wb::detail::breakLines(cs, s, 0, words, L.wrapWidth, true, 4 * cell);
    CHECK(rows.size() == L.rows);
    if (rows.size() != L.rows) return false;
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.5f; };
    for (std::uint32_t r = 0; r < L.rows; ++r) {
        const std::size_t a = cs[rows[r].first].byte, b = rows[r].last < cs.size() ? cs[rows[r].last].byte : s.size();
        const std::vector<CaretStop> want = plainRow(s, p, a, b, L.wrapWidth, cell);
        for (std::size_t k = 0; k < want.size(); ++k) {
            const std::size_t col = want[k].byte;
            CAPTURE(r);
            CAPTURE(col);
            CAPTURE(a);
            CAPTURE(b);
            if (k + 1 < want.size() && (Impl::rowIn(L, col) != r || !near(Impl::xOf(L, col), want[k].x))) {
                CHECK(Impl::rowIn(L, col) == r);
                CHECK(Impl::xOf(L, col) == want[k].x);
                return false;
            }
            const std::uint8_t side = L.mixed() ? wb::detail::kAfter : wb::detail::kRowEnd;
            if (k > 0 && (Impl::rowIn(L, col, side) != r || !near(Impl::xOf(L, col, side), want[k].before))) {
                CHECK(Impl::rowIn(L, col, side) == r);
                CHECK(Impl::xOf(L, col, side) == want[k].before);
                return false;
            }
        }
    }
    return true;
}

// The same line laid out by an editor that has seen nothing else.
bool sameLayout(const wb::detail::LineLayout& a, const wb::detail::LineLayout& b) {
    if (a.rows != b.rows || a.mixed() != b.mixed() || a.rtl() != b.rtl() || a.visual.size() != b.visual.size() ||
        std::fabs(a.width - b.width) > 0.01f || a.segments.empty() != b.segments.empty())
        return false;
    if (a.mixed() && a.visual.size() != a.segments.size()) return false;
    if (a.visual != b.visual) return false;
    if (!std::ranges::equal(a.chunks, b.chunks, [](const wb::detail::Chunk& x, const wb::detail::Chunk& y) {
            return x.begin == y.begin && x.end == y.end && x.flags == y.flags && x.entry == y.entry && x.exit == y.exit &&
                   x.breakAfter == y.breakAfter && x.midCharacter == y.midCharacter && x.tab == y.tab && x.rtl == y.rtl &&
                   x.family == y.family;
        }))
        return false;
    for (const wb::detail::LineLayout* L : {&a, &b})
        for (const wb::detail::Segment& g : L->segments)
            for (const std::size_t col : {g.begin, g.end})
                for (const std::uint8_t side : {wb::detail::kBefore, wb::detail::kRowEnd, wb::detail::kAfter})
                    if (Impl::rowIn(a, col, side) != Impl::rowIn(b, col, side) ||
                        std::fabs(Impl::xOf(a, col, side) - Impl::xOf(b, col, side)) > 0.05f)
                        return false;
    return true;
}

// What both paint with the same selection, scrolled to the same place. Not the horizontal scrollbar at the
// bottom: it keeps the width of the widest line there was.
bool samePicture(Fix& a, Fix& b, TextSelection sel, wb::Vec2 offset) {
    for (Fix* f : {&a, &b}) {
        f->te.setSelection(sel);
        f->te.setScrollOffset(offset);
        f->ctx.update(0);
    }
    const auto& va = a.ctx.paintWindow(a.win).vertices;
    const auto& vb = b.ctx.paintWindow(b.win).vertices;
    return std::ranges::equal(va, vb, [](const wb::Vertex& x, const wb::Vertex& y) {
        return std::fabs(x.pos.y - y.pos.y) < 0.05f &&
               (x.pos.y > 385 || (x.color == y.color && std::fabs(x.pos.x - y.pos.x) < 0.05f));
    });
}

constexpr std::array<std::string_view, 34> kPieces{
    "a", "b", "word", "A", "B", "C", "WORD", "SHALOM", " ", "  ", " ", "1", "23", "4.5", "(", ")", "[", "]", ",", "-",
    "\t", "\xD8\xA7", "\xD8\xA8\xD9\x84", "\xD9\xA1\xD9\xA2", "\xD6\xB0", "\xCC\x81", "\xF0\x9F\x98\x80",
    "\xE2\x80\x8F", "\xE2\x80\x8E", "\xE2\x81\xA7", "\xE2\x81\xA9", "\xE2\x80\xAE", "\xE2\x80\xAC", "+"};

std::string randomLine(std::mt19937& rng, std::size_t pieces) {
    std::string s;
    for (std::size_t i = 0; i < pieces; ++i) s += kPieces[rng() % kPieces.size()];
    return bidiText(s);
}

void compareLines(unsigned seed, int count) {
    std::mt19937 rng(seed);
    Fix wrapped("", 14, TextDirection::Auto, kEvenSize), wide("", 0, TextDirection::Auto, kEvenSize);
    const auto layer = wrapped.te.spanLayer("s", 1);
    const std::uint16_t family = wrapped.te.spanClass("fam");
    wrapped.te.setSpanStyle("fam", wb::TextSpanStyle{.fontFamily = "Other"});
    int mixed = 0;
    for (int i = 0; i < count; ++i) {
        const std::string s = randomLine(rng, 1 + rng() % 40);
        CAPTURE(s);
        const std::array<TextDirection, 3> ds{TextDirection::Auto, TextDirection::LeftToRight, TextDirection::RightToLeft};
        const TextDirection d = ds[rng() % 3];
        Fix& f = rng() % 3 == 0 ? wide : wrapped;
        f.te.setTextDirection(d);
        f.te.setText(s);
        if (&f == &wrapped && rng() % 2 == 0 && s.size() > 4) {
            const auto a = static_cast<std::uint32_t>(rng() % s.size()), b = static_cast<std::uint32_t>(rng() % s.size());
            const wb::TextSpan span{std::min(a, b), std::max(a, b), family};
            f.te.setLineSpans(layer, 0, std::span<const wb::TextSpan>(&span, 1));
        }
        f.ctx.update(0);
        const std::string text = f.te.text();
        REQUIRE(placedAsPlain(f.line(0), text, d, kEven));
        mixed += f.line(0).mixed();
    }
    CHECK(mixed > count / 2);
}

}  // namespace

TEST_CASE("TextEdit bidi: the editor places a line as one plain layout does") { compareLines(1, 1000); }
TEST_CASE("TextEdit bidi: the editor places a line as one plain layout does, more lines") { compareLines(2, 1000); }

TEST_CASE("TextEdit bidi: a long line is placed as one plain layout does") {
    std::mt19937 rng(3);
    for (const int cells : {0, 37}) {
        for (int i = 0; i < 4; ++i) {
            CAPTURE(i);
            Fix f("", cells, TextDirection::Auto, kEvenSize);
            f.te.setText(randomLine(rng, 4000));
            f.ctx.update(0);
            CHECK(placedAsPlain(f.line(0), f.te.text(), TextDirection::Auto, kEven));
        }
    }
}

namespace {
void editRandomly(unsigned seed, int cells, std::size_t pieces, int edits) {
    std::mt19937 rng(seed);
    Fix f("", cells), fresh("", cells);
    for (Fix* x : {&f, &fresh}) {
        x->te.setSpanStyle("fam", wb::TextSpanStyle{.foreground = kMark, .fontFamily = "Other"});
        x->te.setSpanStyle("bg", wb::TextSpanStyle{.background = kSel});
    }
    const auto layer = f.te.spanLayer("s", 1), freshLayer = fresh.te.spanLayer("s", 1);
    const std::array<std::uint16_t, 2> classes{f.te.spanClass("fam"), f.te.spanClass("bg")};
    REQUIRE(fresh.te.spanClass("fam") == classes[0]);
    REQUIRE(fresh.te.spanClass("bg") == classes[1]);
    f.te.setText(randomLine(rng, pieces));
    f.ctx.update(0);
    for (int i = 0; i < edits; ++i) {
        CAPTURE(i);
        const std::string s = f.te.text();
        const int what = static_cast<int>(rng() % 14);
        if (what == 0) f.key(Key::Z, ctrl());
        else if (what == 1) f.key(Key::Y, ctrl());
        else if (what == 2) {
            const std::array<TextDirection, 3> ds{TextDirection::Auto, TextDirection::LeftToRight,
                                                  TextDirection::RightToLeft};
            const TextDirection d = ds[rng() % 3];
            for (Fix* x : {&f, &fresh}) x->te.setTextDirection(d);
        } else if (what == 3) {
            const float right = static_cast<float>(rng() % 60);
            for (Fix* x : {&f, &fresh}) {
                x->te.layout().margin = {0, 0, right, 0};
                x->te.invalidateLayout();
            }
        } else if (what == 4) {
            // Between two letters of the run, where nothing else breaks it.
            const std::uint32_t step = 2 + rng() % 3;
            for (Fix* x : {&f, &fresh})
                x->ctx.setWordBreaker([step](std::string_view word, std::vector<std::uint32_t>& out) {
                    for (std::uint32_t at = 3 * step; at < word.size(); at += 3 * step) out.push_back(at);
                });
        } else if (what == 5 && !s.empty()) {
            const auto a = static_cast<std::uint32_t>(rng() % s.size()), b = static_cast<std::uint32_t>(rng() % s.size());
            const wb::TextSpan span{std::min(a, b), std::max(a, b), classes[rng() % 2]};
            f.te.setLineSpans(layer, 0, std::span<const wb::TextSpan>(&span, 1));
        } else {
            const std::size_t a = rng() % (s.size() + 1), n = rng() % 3 == 0 ? rng() % 9 : 0;
            const TextPosition from = f.te.document().clamp({0, a});
            const TextPosition to = f.te.document().clamp({0, std::min(s.size(), a + n)});
            std::string text = randomLine(rng, rng() % 3);
            if (rng() % 4 == 0) text += "\xE0\xB8\x81\xE0\xB8\x82\xE0\xB8\x83\xE0\xB8\x84";  // Thai
            f.te.document().replace({std::min(from, to), std::max(from, to)}, text);
        }
        f.ctx.update(0);
        fresh.te.setText(f.te.text());
        fresh.te.setLineSpans(freshLayer, 0, f.te.lineSpans(layer, 0));
        fresh.ctx.update(0);
        REQUIRE(sameLayout(f.line(0), fresh.line(0)));
        if (i % 3 == 0) {
            const std::size_t end = f.te.text().size() + 1;
            const TextSelection sel{f.te.document().clamp({0, rng() % end}), f.te.document().clamp({0, rng() % end})};
            const wb::Vec2 most{std::max(0.f, f.line(0).width - 62 * kCell), kLine * static_cast<float>(f.line(0).rows)};
            const float part = static_cast<float>(rng() % 5) / 4;
            REQUIRE(samePicture(f, fresh, sel, {most.x * part, most.y * part}));
        }
    }
}
}  // namespace

TEST_CASE("TextEdit bidi: random edits keep it so") { editRandomly(4, 14, 60, 500); }
TEST_CASE("TextEdit bidi: random edits keep it so without wrapping") { editRandomly(5, 0, 60, 500); }
TEST_CASE("TextEdit bidi: random edits keep it so over several chunks") { editRandomly(6, 30, 3000, 150); }

TEST_CASE("TextEdit bidi: edits of a 300 KB line keep it so") {
    std::mt19937 rng(7);
    std::string s;
    while (s.size() < 300 * 1024) s += "some english words, " + bidiText("SHALOM OLAM ") + "12 (34) ";
    for (const int cells : {0, 60}) {
        Fix f("", cells), fresh("", cells);
        f.te.setText(s);
        f.ctx.update(0);
        for (int i = 0; i < 6; ++i) {
            CAPTURE(i);
            const TextPosition p = f.te.document().clamp({0, rng() % s.size()});
            f.te.document().replace({p, p}, randomLine(rng, 2));
            f.ctx.update(0);
            fresh.te.setText(f.te.text());
            fresh.ctx.update(0);
            REQUIRE(sameLayout(f.line(0), fresh.line(0)));
        }
    }
}

TEST_CASE("TextEdit bidi: a letter far on in a line of digits turns all of it") {
    // Chunks before the edit whose bytes are the same: their directions are not.
    std::string digits;
    for (int i = 0; i < 1500; ++i) digits += "12 (34) ";
    for (const int cells : {0, 25}) {
        CAPTURE(cells);
        Fix f("", cells, TextDirection::Auto, kEvenSize);
        f.te.setText(digits);
        f.ctx.update(0);
        const TextPosition end{0, digits.size()};
        for (const std::string_view letter : {"A", "b", "A"}) {
            f.te.document().replace({end, {0, f.te.text().size()}}, bidiText(letter));
            f.ctx.update(0);
            CHECK(f.line(0).rtl() == (letter == "A"));
            CHECK(placedAsPlain(f.line(0), f.te.text(), TextDirection::Auto, kEven));
        }
    }
}

TEST_CASE("TextEdit bidi: one letter turns the line") {
    Fix f("(one) two three four", 10);
    const std::string before = f.te.text();
    f.te.setSelection({{0, 0}, {0, 0}});
    CHECK_FALSE(f.line(0).mixed());
    f.type("A");
    REQUIRE(f.line(0).rtl());
    CHECK(placedAsPlain(f.line(0), f.te.text(), TextDirection::Auto, kCell));
    CHECK(f.te.caret() == TextPosition{0, 2});
    CHECK(f.row() == 0);
    CHECK(f.te.scrollOffset().y == 0);
    f.key(Key::Backspace);
    CHECK(f.te.text() == before);
    CHECK_FALSE(f.line(0).mixed());
    CHECK(f.line(0).visual.empty());
    CHECK(placedAsPlain(f.line(0), before, TextDirection::Auto, kCell));
    CHECK(f.place() == Place{0, 0});
}

TEST_CASE("TextEdit bidi: a line that another one is joined to turns with it") {
    Fix f("ab cd\nEF gh");
    CHECK_FALSE(f.line(0).mixed());
    f.te.setSelection({{0, 5}, {0, 5}});
    f.key(Key::Delete);
    CHECK(f.te.text() == bidiText("ab cdEF gh"));
    CHECK(f.line(0).mixed());
    f.te.document().replace({{0, 5}, {0, 5}}, "\n");
    f.ctx.update(0);
    CHECK_FALSE(f.line(0).mixed());
    CHECK(f.line(1).rtl());
}

TEST_CASE("TextEdit bidi: the direction can be set") {
    Fix f("ab (CD)");
    CHECK(f.te.textDirection() == TextDirection::Auto);
    CHECK_FALSE(f.line(0).rtl());
    f.te.setTextDirection(TextDirection::RightToLeft);
    CHECK(f.te.textDirection() == TextDirection::RightToLeft);
    f.ctx.update(0);
    CHECK(f.line(0).rtl());
    CHECK(placedAsPlain(f.line(0), f.te.text(), TextDirection::RightToLeft, kCell));
    f.te.setTextDirection(TextDirection::LeftToRight);
    f.te.setText(bidiText("AB cd"));
    f.ctx.update(0);
    CHECK_FALSE(f.line(0).rtl());
}

TEST_CASE("TextEdit bidi: blanks that hang do not push a right-to-left row") {
    Fix f("ABCD EFGHI      JK", 10);  // "ABCD EFGHI" fills the row, six blanks hang
    const auto& L = f.line(0);
    REQUIRE(L.rows == 2);
    CHECK(Impl::xOf(L, 0) == doctest::Approx(L.wrapWidth));
    f.key(Key::Home);
    CHECK(f.place() == Place{0, 10});
}

TEST_CASE("TextEdit bidi: blanks that hang around an invisible mark do not push a right-to-left row") {
    for (const std::string_view text : {"ABCD EFGHI\t\xE2\x80\x8FJK", "ABCD EFGHI  \xE2\x80\x8F    JK",
                                        "ABCD EFGHI     \xE2\x80\x8F JK", "ABCD EFGHI     \xE2\x80\x8FJK"}) {
        CAPTURE(text);
        Fix f(text, 8, TextDirection::Auto, kEvenSize);
        f.te.layout().margin = {0, 0, f.line(0).wrapWidth - 60.5f, 0};
        f.te.invalidateLayout();
        f.ctx.update(0);
        const auto& L = f.line(0);
        REQUIRE(L.wrapWidth == doctest::Approx(60.5f));
        REQUIRE(L.rows == 2);
        CHECK(Impl::xOf(L, 0) == doctest::Approx(60.5f));
        CHECK(placedAsPlain(L, f.te.text(), TextDirection::Auto, kEven));
    }
}

TEST_CASE("TextEdit bidi: arrows cross each character of a row and go on in the next") {
    const std::array<std::pair<std::string_view, int>, 6> texts{{{"ab CD ef GH ij KL", 8},
                                                                 {"AB cd EF gh IJ kl", 8},
                                                                 {"ab (CD) 12 ef", 8},
                                                                 {"ABCDEFGHIJKLMNOP", 5},
                                                                 {"abcdefghABCDEFGHijkl", 6},
                                                                 {"AB 123456 CDEFG 78", 7}}};
    for (const auto& [text, cells] : texts) {
        CAPTURE(text);
        Fix f(text, cells);
        const auto& L = f.line(0);
        REQUIRE(L.rows > 1);
        const bool rtl = L.rtl();
        // How many cells each row shows, from its left edge or, for one with blanks that hang, the right one.
        std::vector<std::pair<int, int>> edges(L.rows, {1000, -1000});
        for (const auto& g : L.segments) {
            auto& [lo, hi] = edges[g.row];
            lo = std::min(lo, static_cast<int>(std::lround(g.x / kCell)));
            hi = std::max(hi, static_cast<int>(std::lround((g.x + g.width) / kCell)));
        }
        const int last = static_cast<int>(L.rows) - 1;
        // `on`: the way the paragraph reads. From one edge of the text to the other each press crosses one
        // cell, the first of the next row when the row is done.
        const auto walk = [&](bool on) {
            const bool right = on != rtl;
            const int step = right ? 1 : -1;
            const auto start = [&](int row) {
                return right ? edges[static_cast<std::size_t>(row)].first : edges[static_cast<std::size_t>(row)].second;
            };
            const auto stop = [&](int row) {
                return right ? edges[static_cast<std::size_t>(row)].second : edges[static_cast<std::size_t>(row)].first;
            };
            Place at{on ? 0 : last, start(on ? 0 : last)};
            CHECK(f.place() == at);
            while (at != Place{on ? last : 0, stop(on ? last : 0)}) {
                if (at.second == stop(at.first)) {
                    at.first += on ? 1 : -1;
                    at.second = start(at.first);
                }
                at.second += step;
                f.key(right ? Key::Right : Key::Left);
                CAPTURE(at.first);
                CAPTURE(at.second);
                CAPTURE(f.row());
                CAPTURE(f.cell());
                REQUIRE(f.place() == at);
            }
            f.key(right ? Key::Right : Key::Left);  // the end of the document
            CHECK(f.place() == at);
        };
        // Its first place on screen is an edge, whatever the first byte is.
        f.te.setSelection({{0, 0}, {0, 0}});
        for (int i = 0; i < 40; ++i) f.key(rtl ? Key::Right : Key::Left);
        walk(true);
        walk(false);
    }
}

TEST_CASE("TextEdit bidi: an arrow past a line's edge goes to the next line's in the paragraph's direction") {
    Fix f("AB\nCD ef\ngh IJ\nkl");
    f.te.setSelection({{0, 0}, {0, 0}});
    f.key(Key::Left);
    f.key(Key::Left);
    CHECK(f.place() == Place{0, 0});
    f.key(Key::Left);  // the paragraph reads to the left: on, to the next one's right edge
    CHECK(f.place() == Place{1, 5});
    f.key(Key::Right);
    CHECK(f.place() == Place{0, 0});
    // In a line that reads right the right edge leads on.
    f.te.setSelection({{2, 0}, {2, 0}});
    for (int i = 0; i < 5; ++i) f.key(Key::Right);
    CHECK(f.place() == Place{2, 5});
    f.key(Key::Right);
    CHECK(f.place() == Place{3, 0});
    f.key(Key::Left);
    CHECK(f.place() == Place{2, 5});
}

TEST_CASE("TextEdit bidi: a click on either half of a character goes to that side") {
    Fix f("ab (CD) 12 EF gh AB cd EF", 12);
    const auto& L = f.line(0);
    REQUIRE(L.rows > 1);
    for (std::uint32_t r = 0; r < L.rows; ++r) {
        float right = 0;
        for (const auto& g : L.segments)
            if (g.row == r) right = std::max(right, g.x + g.width);
        for (int i = 0; i < std::min(12, static_cast<int>(std::lround(right / kCell))); ++i) {
            CAPTURE(r);
            CAPTURE(i);
            f.click(static_cast<float>(i) + 0.2f, static_cast<int>(r));
            CHECK(f.place() == Place{static_cast<int>(r), i});
            f.click(static_cast<float>(i) + 0.8f, static_cast<int>(r));
            CHECK(f.place() == Place{static_cast<int>(r), i + 1});
        }
    }
}

TEST_CASE("TextEdit bidi: several carets move and type each by its own row") {
    Fix f("ab CD\nAB cd");  // "ab DC" and "cd BA"
    f.te.setSelections(std::vector<TextSelection>{{{0, 3}, {0, 3}}, {{1, 0}, {1, 0}}}, 0);
    f.key(Key::Left);
    const auto s = f.te.selections();
    REQUIRE(s.size() == 2);
    // From before C (its right edge, cell 5) over C; from before A over A.
    CHECK(s[0].caret == TextPosition{0, 5});
    CHECK(s[1].caret == TextPosition{1, 2});
    f.type("X");
    CHECK(f.te.text() == bidiText("ab CXD\nAXB cd"));
}

TEST_CASE("TextEdit bidi: Up and Down keep the caret's x") {
    Fix f("abcdefgh\nab CDE fg\nabcdefgh");  // "ab EDC fg"
    for (int c = 0; c <= 8; ++c) {
        CAPTURE(c);
        f.click(static_cast<float>(c), 0);
        f.key(Key::Down);
        CHECK(f.place() == Place{1, c});
        f.key(Key::Down);
        CHECK(f.place() == Place{2, c});
        f.key(Key::Up);
        f.key(Key::Up);
        CHECK(f.place() == Place{0, c});
    }
}

TEST_CASE("TextEdit bidi: a column selection takes what stands between its sides") {
    Fix f("abcdefgh\nab CDE fg");  // "ab EDC fg"
    const wb::Modifiers m{.shift = true, .alt = true};
    f.ctx.update(1);
    f.ptr(PointerAction::Down, Fix::at(3.1f, 0), m);
    f.ptr(PointerAction::Move, Fix::at(5.1f, 1), m);
    f.ptr(PointerAction::Up, Fix::at(5.1f, 1), m);
    const auto s = f.te.selections();
    REQUIRE(s.size() == 2);
    CHECK(s[0].range() == TextRange{{0, 3}, {0, 5}});
    CHECK(s[1].range().start.line == 1);
    CHECK(s[1].range() != TextRange{{1, 3}, {1, 3}});
}

TEST_CASE("TextEdit bidi: a double click takes the word under the pointer") {
    Fix f("ab CDE fg");
    for (const float x : {3.2f, 4.5f, 5.8f}) {
        CAPTURE(x);
        f.click(x);
        f.ptr(PointerAction::Down, Fix::at(x));
        f.ptr(PointerAction::Up, Fix::at(x));
        CHECK(f.te.selectedText() == bidiText("CDE"));
    }
}

TEST_CASE("TextEdit bidi: a selection collapses to the side the arrow points to") {
    Fix f("ab CDE fg");
    const TextSelection cde{{0, 3}, {0, 9}};
    f.te.setSelection(cde);
    f.key(Key::Left);
    CHECK(f.cell() == 3);
    CHECK(f.te.caret().column == 9);
    f.te.setSelection(cde);
    f.key(Key::Right);
    CHECK(f.cell() == 6);
    CHECK(f.te.caret().column == 3);
}

TEST_CASE("TextEdit bidi: Left and Right leave a selection over lines of both directions by its two ends") {
    // By the direction of the caret's line: there each key goes to the end it points to.
    struct Case {
        std::string_view text;
        TextPosition first, last;
        bool rtlFirst;
    };
    for (const Case& c : {Case{"abcd\nEFGH", {0, 2}, {1, 4}, false}, Case{"EFGH\nabcd", {0, 2}, {1, 2}, true}}) {
        for (const bool atLast : {true, false}) {
            CAPTURE(c.text);
            CAPTURE(atLast);
            Fix f(c.text);
            const TextSelection s = atLast ? TextSelection{c.first, c.last} : TextSelection{c.last, c.first};
            const bool rtl = c.rtlFirst != atLast;  // the caret's line
            f.te.setSelection(s);
            f.key(Key::Left);
            CHECK(f.te.caret() == (rtl ? c.last : c.first));
            f.te.setSelection(s);
            f.key(Key::Right);
            CHECK(f.te.caret() == (rtl ? c.first : c.last));
        }
    }
    // Two rows of one line that reads left: "DCBA" over "HGFE".
    Fix f("ABCDEFGH", 4);
    REQUIRE(f.line(0).rows == 2);
    for (const TextSelection& s : {TextSelection{{0, 2}, {0, 12}}, TextSelection{{0, 12}, {0, 2}}}) {
        f.te.setSelection(s);
        f.key(Key::Left);
        CHECK(f.te.caret() == TextPosition{0, 12});
        CHECK(f.place() == Place{1, 2});
        f.te.setSelection(s);
        f.key(Key::Right);
        CHECK(f.te.caret() == TextPosition{0, 2});
        CHECK(f.place() == Place{0, 3});
    }
}

TEST_CASE("TextEdit bidi: a word selected by any way has its caret at the word's own edge") {
    Fix f("abc DEF ghi");  // "abc FED ghi": the word at 4 to 7, its end at 4
    const TextSelection word{{0, 4}, {0, 10}};
    const auto check = [&] {
        REQUIRE(f.te.selections() == std::vector<TextSelection>{word});
        CHECK(f.cell() == 4);
        f.key(Key::Left, shift());  // on to the left from there, over the blank
        CHECK(f.te.caret() == TextPosition{0, 3});
        f.te.setSelection({{0, 0}, {0, 0}});
    };
    SUBCASE("setSelection") {
        f.te.setSelection(word);
        check();
    }
    SUBCASE("the other end keeps its side") {
        f.te.setSelection({{0, 10}, {0, 4}});
        CHECK(f.cell() == 7);
    }
    SUBCASE("Ctrl+D") {
        f.te.setSelection({{0, 6}, {0, 6}});
        f.key(Key::D, ctrl());
        check();
    }
    SUBCASE("Ctrl+D again") {
        f.te.setText(bidiText("abc DEF ghi DEF"));
        f.ctx.update(0);
        f.te.setSelection(word);
        f.key(Key::D, ctrl());
        CHECK(f.te.selections().size() == 2);
        CHECK(f.cell() == 12);
        CHECK(wb::TestAccess::textEdit(f.te).trailing == std::vector<std::uint8_t>(2, wb::detail::kAfter));
    }
    SUBCASE("a double click") {
        f.click(5.5f);
        f.ptr(PointerAction::Down, Fix::at(5.5f));
        f.ptr(PointerAction::Up, Fix::at(5.5f));
        check();
    }
}

TEST_CASE("TextEdit bidi: a word key stops where a row ends in an invisible mark") {
    Fix f("abcd)\xE2\x80\x8Eword", 5);
    REQUIRE(f.line(0).rows == 2);
    f.key(Key::End, ctrl());
    f.key(Key::Left, ctrl());
    CHECK(f.te.caret().column == 8);
    CHECK(f.place() == Place{1, 0});
    f.key(Key::Left, ctrl());
    CHECK(f.te.caret().column == 4);  // over the bracket
    // A word cut in two at a mark is still one.
    f.te.setText("abcde\xE2\x80\x8E" "fgh ij");
    f.ctx.update(0);
    REQUIRE(f.line(0).rows == 3);
    f.te.setSelection({{0, 11}, {0, 11}});
    f.key(Key::Left, ctrl());
    CHECK(f.te.caret().column == 0);
    f.key(Key::Right, ctrl());
    CHECK(f.te.caret().column == 11);
}

TEST_CASE("TextEdit bidi: word moves cross what is shown") {
    Fix f("ab CD EF gh");  // "ab FE DC gh"
    f.key(Key::Home);
    std::vector<int> cells;
    for (int i = 0; i < 4; ++i) {
        f.key(Key::Right, ctrl());
        cells.push_back(f.cell());
    }
    CHECK(cells == std::vector<int>{2, 5, 8, 11});
    cells.clear();
    for (int i = 0; i < 4; ++i) {
        f.key(Key::Left, ctrl());
        cells.push_back(f.cell());
    }
    CHECK(cells == std::vector<int>{9, 6, 3, 0});
}

TEST_CASE("TextEdit bidi: Home and End go to the row's first and last byte") {
    Fix f("AB cd EF gh IJ", 9);
    REQUIRE(f.line(0).rows == 2);
    f.key(Key::End);
    CHECK(f.row() == 0);
    f.key(Key::Home);
    CHECK(f.te.caret() == TextPosition{0, 0});
    f.key(Key::End, ctrl());
    CHECK(f.te.caret().column == f.te.text().size());
    CHECK(f.row() == 1);
}

TEST_CASE("TextEdit bidi: typing puts the caret after what was typed") {
    Fix f;
    f.type("ab ");
    f.type("C");
    CHECK(f.cell() == 3);  // on the left of C, where the next one goes
    f.type("D");
    CHECK(f.cell() == 3);
    f.type(" e");
    CHECK(f.cell() == 7);
    f.key(Key::Z, ctrl());
    f.key(Key::Y, ctrl());
    CHECK(f.te.text() == bidiText("ab CD e"));
    CHECK(f.cell() == 7);
    // Between two directions: "ab" and "ED".
    f.te.setText(bidiText("abDE"));
    f.ctx.update(0);
    f.click(1.9f);
    f.type("c");
    CHECK(f.te.text() == bidiText("abcDE"));
    CHECK(f.cell() == 3);
    f.te.document().replace({{0, 0}, {0, 1}}, "");  // code before the caret leaves it where it shows
    f.ctx.update(0);
    CHECK(f.cell() == 2);
}

TEST_CASE("TextEdit bidi: rows are placed again when the width changes") {
    Fix f("ab CD ef (GH) 12 IJ kl MN op QR st", 20);
    for (const float right : {60.f, 100.f, 0.f, 33.f}) {
        CAPTURE(right);
        f.te.layout().margin = {0, 0, right, 0};
        f.te.invalidateLayout();
        f.ctx.update(0);
        const auto& L = f.line(0);
        CHECK(L.visual.size() == L.segments.size());
        CHECK(placedAsPlain(L, f.te.text(), TextDirection::Auto, kCell));
    }
}

TEST_CASE("TextEdit bidi: End stays on a row that is cut inside a word") {
    Fix f("ABCDEFGHIJKL", 5);
    REQUIRE(f.line(0).rows == 3);
    f.te.setSelection({{0, 2}, {0, 2}});
    f.key(Key::End);
    CHECK(f.te.caret() == TextPosition{0, 10});
    CHECK(f.place() == Place{0, 0});
    f.key(Key::Down);
    CHECK(f.place() == Place{1, 0});
    f.key(Key::Home);
    CHECK(f.place() == Place{1, 5});
}

namespace {
// Removes at random carets on one line, types there again, and counts the carets that stood on the wrong one of
// their two sides in between. `carets`: how many at most.
struct Retyped {
    int judged = 0, digits = 0, wrong = 0;
};
Retyped removeAndType(unsigned seed, int rounds, int cells, int carets) {
    std::mt19937 rng(seed);
    constexpr std::string_view kLetters = "abcdABCD12  -)";
    Retyped out;
    Fix f("", cells);
    const auto& d = wb::TestAccess::textEdit(f.te);
    struct Spot {
        std::uint32_t row;
        float x;
    };
    const auto spot = [&](std::size_t byte, std::uint8_t side) {
        return Spot{Impl::rowIn(f.line(0), byte, side), Impl::xOf(f.line(0), byte, side)};
    };
    const auto same = [](const Spot& a, const Spot& b) { return a.row == b.row && std::fabs(a.x - b.x) < 0.01f; };
    for (int round = 0; round < rounds; ++round) {
        std::string s;
        for (std::size_t i = 3 + rng() % (cells > 0 ? 18 : 9); i > 0; --i) s += kLetters[rng() % kLetters.size()];
        CAPTURE(s);
        f.te.setTextDirection(rng() % 2 == 0 ? TextDirection::LeftToRight : TextDirection::RightToLeft);
        f.te.setText(bidiText(s));
        f.ctx.update(0);
        if (!f.line(0).mixed()) continue;
        if (carets == 1) {
            f.click(static_cast<float>(rng() % 50) / 4, static_cast<int>(rng() % f.line(0).rows));
            if (rng() % 2 == 0)
                for (std::size_t n = 1 + rng() % 3; n > 0; --n) f.key(rng() % 4 == 0 ? Key::Right : Key::Left, shift());
        } else {
            std::vector<TextSelection> at;
            for (std::size_t n = 2 + rng() % (static_cast<std::size_t>(carets) - 1); n > 0; --n) {
                const TextPosition p = f.te.document().clamp({0, rng() % (f.te.text().size() + 1)});
                at.push_back({p, p});
            }
            f.te.setSelections(at, 0);
        }
        const std::string before = f.te.text();
        const std::vector<TextSelection> old = f.te.selections();
        const bool back = rng() % 2 == 0;
        // What goes at each caret; a round where two of them meet says nothing.
        std::vector<std::string> gone;
        std::vector<std::size_t> left;  // where each caret is then
        std::size_t less = 0;
        for (const TextSelection& sel : old) {
            std::size_t from = sel.range().start.column, to = sel.range().end.column;
            if (sel.empty()) {
                if (back)
                    while (from > 0 && (static_cast<unsigned char>(before[--from]) & 0xC0) == 0x80) {}
                else if (to < before.size())
                    do ++to;
                    while (to < before.size() && (static_cast<unsigned char>(before[to]) & 0xC0) == 0x80);
            }
            gone.push_back(before.substr(from, to - from));
            left.push_back(from - less);
            less += to - from;
        }
        f.key(back ? Key::Backspace : Key::Delete);
        if (d.sels.size() != old.size() || !f.line(0).mixed()) continue;
        std::vector<Spot> stood, starts, ends;
        for (std::size_t i = 0; i < d.sels.size(); ++i) {
            REQUIRE(d.sels[i].caret.column == left[i]);
            stood.push_back(spot(left[i], d.trailing[i]));
            starts.push_back(spot(left[i], wb::detail::kBefore));
            ends.push_back(spot(left[i], wb::detail::kAfter));
        }
        // One letter that reads like what went, at each.
        std::vector<std::string> again;
        for (const std::string& g : gone) {
            const bool latin = g.find_first_of("abcd") != std::string::npos, hebrew = g.find('\xD7') != std::string::npos;
            const bool digit = g.size() == 1 && g.find_first_of("12") != std::string::npos;
            again.push_back(latin == hebrew && !digit ? std::string() : digit ? g : bidiText(latin ? "y" : "Y"));
        }
        if (std::ranges::all_of(again, &std::string::empty)) continue;
        std::vector<wb::TextReplace> typed;
        for (std::size_t i = 0; i < again.size(); ++i) typed.push_back({{{0, left[i]}, {0, left[i]}}, again[i]});
        f.te.document().applyEdits(typed);
        f.ctx.update(0);
        std::vector<Spot> letters;
        std::size_t more = 0;
        for (std::size_t i = 0; i < again.size(); ++i) {
            const Spot a = spot(left[i] + more, wb::detail::kBefore);
            const Spot b = spot(left[i] + more + again[i].size(), wb::detail::kAfter);
            letters.push_back({a.row, std::min(a.x, b.x)});
            more += again[i].size();
        }
        for (std::size_t i = 0; i < again.size(); ++i) {
            if (again[i].empty()) continue;
            Spot want = letters[i];
            for (std::size_t k = 0; k < again.size(); ++k)
                if (k != i && !again[k].empty() && letters[k].row == want.row && letters[k].x < letters[i].x) want.x -= kCell;
            // Beside a blank its own place can move with the letter typed: then neither side is right.
            if (same(starts[i], ends[i]) || same(starts[i], want) == same(ends[i], want)) continue;
            ++out.judged;
            out.digits += again[i] == "1" || again[i] == "2";
            if (!same(stood[i], want)) {
                ++out.wrong;
                if (carets == 1 && cells == 0) {
                    CAPTURE(left[i]);
                    CHECK(same(stood[i], want));
                }
            }
        }
    }
    return out;
}
}  // namespace

TEST_CASE("TextEdit bidi: typing after a removal shows where the caret stood") {
    const Retyped r = removeAndType(26, 2500, 0, 1);
    CHECK(r.wrong == 0);
    CHECK(r.judged > 150);
    CHECK(r.digits > 15);
}
// Where the edit changes more of the row than the one place, a caret may be wrong (caret_moves.hpp).
TEST_CASE("TextEdit bidi: typing after a removal in a wrapped line mostly shows where the caret stood") {
    const Retyped r = removeAndType(27, 4000, 6, 1);
    CHECK(r.judged > 300);
    CHECK(r.wrong * 100 <= r.judged * 5);
}
TEST_CASE("TextEdit bidi: typing after a removal at several carets mostly shows where they stood") {
    const Retyped r = removeAndType(28, 4000, 0, 4);
    CHECK(r.judged > 600);
    CHECK(r.wrong * 100 <= r.judged);
}

TEST_CASE("TextEdit bidi: after a removal each caret takes its own side") {
    // "abcHGFED": without the c the caret stays right of b, though D stands at the far end. In the second line
    // the blank was right of the word.
    Fix f("abcDEFGH\nABCDE fg\nabcDEFGH", 0, TextDirection::LeftToRight);
    f.te.setSelections(std::vector<TextSelection>{{{0, 3}, {0, 3}}, {{1, 11}, {1, 11}}, {{2, 3}, {2, 3}}}, 0);
    f.key(Key::Backspace);
    CHECK(f.te.text() == bidiText("abDEFGH\nABCDEfg\nabDEFGH"));
    const auto& d = wb::TestAccess::textEdit(f.te);
    const auto cells = [&] {
        std::vector<int> out;
        for (std::size_t i = 0; i < d.sels.size(); ++i) {
            const TextPosition c = d.sels[i].caret;
            out.push_back(static_cast<int>(std::lround(Impl::xOf(f.line(c.line), c.column, d.trailing[i]) / kCell)));
        }
        return out;
    };
    CHECK(cells() == std::vector<int>{2, 5, 2});
    f.key(Key::Z, ctrl());
    CHECK(cells() == std::vector<int>{3, 6, 3});
}

TEST_CASE("TextEdit bidi: everything drawn on a range follows the glyphs") {
    Fix f("ab CDE 12 fg");  // "ab 12 EDC fg"
    // C, D and the last letter before them.
    f.te.setSelection({{0, 1}, {0, 7}});
    CHECK(boxesOf(f, kSel) == Boxes{{0, 1, 3}, {0, 7, 9}});
    f.te.setSelection({{0, 0}, {0, 0}});
    const auto layer = f.te.decorationLayer("d");
    for (const DecorationKind kind : {DecorationKind::Highlight, DecorationKind::Underline, DecorationKind::Squiggle,
                                      DecorationKind::Box}) {
        CAPTURE(static_cast<int>(kind));
        f.te.setDecorations(layer, {{{{0, 1}, {0, 7}}, "mark", kind, {}}});
        f.ctx.update(0);
        if (kind == DecorationKind::Highlight) CHECK(boxesOf(f, kMark) == Boxes{{0, 1, 3}, {0, 7, 9}});
        else {
            // Lines: every point of them under, or around, those cells, and each of the four ends reached.
            const wb::DrawList& dl = f.ctx.paintWindow(f.win);
            std::array<bool, 4> reached{};
            for (const auto& v : dl.vertices) {
                if (v.color != kMark.packABGR()) continue;
                const float c = (v.pos.x - kX) / kCell;
                CHECK(((c > 0.8f && c < 3.2f) || (c > 6.8f && c < 9.2f)));
                const std::array<float, 4> ends{1, 3, 7, 9};
                for (std::size_t k = 0; k < 4; ++k) reached[k] = reached[k] || std::fabs(c - ends[k]) < 0.2f;
            }
            CHECK(reached == std::array<bool, 4>{true, true, true, true});
        }
    }
    f.te.setDecorations(layer, {{{{0, 5}, {0, 7}}, "mark", DecorationKind::Highlight, "tip"}});  // D, at 7
    f.ctx.update(0);
    for (const auto& [x, over] : {std::pair{6.5f, false}, {7.1f, true}, {7.9f, true}, {8.5f, false}}) {
        CAPTURE(x);
        CHECK(f.te.tooltipAt(Fix::at(x)).has_value() == over);
    }
    f.te.setDecorations(layer, {});
    // rectAt gives a cluster's own box, and positionAt finds it there.
    const std::string s = f.te.text();
    const std::vector<CaretStop> stops = wb::MonoTestFont{}.caretStops(s, "F", 14, 1);
    for (std::size_t i = 0; i + 1 < stops.size(); ++i) {
        CAPTURE(i);
        const auto r = f.te.rectAt({0, stops[i].byte});
        REQUIRE(r);
        CHECK(r->x - kX == doctest::Approx(std::min(stops[i].x, stops[i + 1].before)));
        CHECK(r->w == doctest::Approx(kCell));
        const auto after = f.te.rectAt({0, stops[i + 1].byte}, true);
        REQUIRE(after);
        if (stops[i + 1].before != stops[i + 1].x) CHECK(after->x - kX == doctest::Approx(stops[i + 1].before));
        const float near = stops[i].rtl ? r->x + r->w - 1 : r->x + 1, far = stops[i].rtl ? r->x + 1 : r->x + r->w - 1;
        CHECK(f.te.positionAt({near, r->y + 1}).column == stops[i].byte);
        CHECK(f.te.positionAt({far, r->y + 1}).column == stops[i + 1].byte);
    }
}

TEST_CASE("TextEdit bidi: random selections cover their characters on every row") {
    std::mt19937 rng(8);
    for (int round = 0; round < 150; ++round) {
        std::string s;
        for (int i = 0; i < 30; ++i) s += "abABCD12 ()"[rng() % 11];
        CAPTURE(s);
        Fix f(s, 11);
        const std::string t = f.te.text();
        const auto& L = f.line(0);
        const TextPosition a = f.te.document().clamp({0, rng() % t.size()});
        const TextPosition b = f.te.document().clamp({0, rng() % t.size()});
        const std::size_t lo = std::min(a, b).column, hi = std::max(a, b).column;
        f.te.setSelection({a, b});
        f.ctx.update(0);
        std::vector<std::pair<int, int>> want, got;
        for (std::size_t i = lo; i < hi;) {
            const std::size_t at = i;
            wb::detail::decodeUtf8(t, i);
            const float x = std::min(Impl::xOf(L, at), Impl::xOf(L, i, wb::detail::kAfter));
            const int c = static_cast<int>(std::lround(x / kCell));
            if (c >= 0 && c < 11) want.emplace_back(static_cast<int>(Impl::rowIn(L, at)), c);
        }
        for (const auto& [r, x0, x1] : boxesOf(f, kSel))
            for (int c = std::max(x0, 0); c < std::min(x1, 11); ++c) got.emplace_back(r, c);
        std::ranges::sort(want);
        std::ranges::sort(got);
        CHECK(got == want);
    }
}

TEST_CASE("TextEdit bidi: search hits and span backgrounds follow the glyphs") {
    Fix f("ab CDE 12 fg");
    f.te.setSpanStyle("bg", wb::TextSpanStyle{.background = kMark});
    const auto layer = f.te.spanLayer("s", 1);
    const wb::TextSpan span{1, 7, f.te.spanClass("bg")};
    f.te.setLineSpans(layer, 0, std::span<const wb::TextSpan>(&span, 1));
    f.ctx.update(0);
    CHECK(boxesOf(f, kMark) == Boxes{{0, 1, 3}, {0, 7, 9}});
}

TEST_CASE("TextEdit bidi: the caret of a composition stands where the text goes on") {
    Fix f("ab ");
    f.te.setSelection({{0, 3}, {0, 3}});
    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{bidiText("CD"), 2, 0});
    f.ctx.update(0);
    CHECK(f.cell() == 3);
    // Underlined where it shows, at the bottom of the row: "ab DC".
    CHECK(boxesOf(f, f.te.style().foreground) == Boxes{{1, 3, 5}});
    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{bidiText("CD e"), 6, 0});
    f.ctx.update(0);
    CHECK(f.cell() == 7);
    CHECK(boxesOf(f, f.te.style().foreground) == Boxes{{1, 3, 7}});
    f.type("CD");
    CHECK(f.te.text() == bidiText("ab CD"));
    CHECK(f.cell() == 3);
}

TEST_CASE("TextEdit bidi: a plain document does no direction work") {
    std::string s;
    for (int i = 0; i < 200; ++i) s += "line number with words\n";
    Fix f(s);
    for (std::size_t l = 0; l < 10; ++l) {
        CHECK(f.line(l).bidi.runs.empty());
        CHECK(f.line(l).visual.capacity() == 0);
        for (const auto& g : f.line(l).segments) CHECK_FALSE(g.mixed);
    }
    CHECK_FALSE(wb::TestAccess::textEdit(f.te).directionKnown.has_value());
    // A mark in one line leaves the others plain, and typing in them lays out one line.
    f.te.document().replace({{3, 0}, {3, 0}}, "\xE2\x80\x8F");
    f.ctx.update(0);
    CHECK(f.line(3).mixed());
    CHECK_FALSE(f.line(2).mixed());
    CHECK_FALSE(f.line(4).mixed());
    const auto built = wb::TestAccess::textEdit(f.te).stats.segmentsBuilt;
    f.te.setSelection({{5, 2}, {5, 2}});
    f.type("x");
    CHECK(wb::TestAccess::textEdit(f.te).stats.segmentsBuilt - built <= 2);
}

namespace {
// A provider from before directions were told.
class OldFont : public wb::MonoTestFont {
public:
    std::vector<CaretStop> caretStopsFor(std::string_view s, const wb::FontKey&, float size, float,
                                         const wb::TextOptions&) override {
        std::vector<CaretStop> out;
        float x = 0;
        for (std::size_t i = 0; i < s.size();) {
            out.push_back({static_cast<std::uint32_t>(i), x});
            wb::detail::decodeUtf8(s, i);
            x += 0.6f * size;
        }
        out.push_back({static_cast<std::uint32_t>(s.size()), x});
        return out;
    }
};
}  // namespace

TEST_CASE("TextEdit bidi: a provider that knows no direction shows a line as before") {
    Fix f;
    f.ctx.setFontProvider(std::make_unique<OldFont>());
    f.te.setText(bidiText("ab CD ef"));
    f.ctx.update(0);
    CHECK_FALSE(f.line(0).mixed());
    f.te.setSelection({{0, 0}, {0, 0}});
    for (int i = 1; i <= 8; ++i) {
        f.key(Key::Right);
        CHECK(f.cell() == i);
    }
}

TEST_CASE("TextEdit bidi: hostile text is laid out and stays editable") {
    const auto times = [](std::string_view s, int n) {
        std::string out;
        for (int i = 0; i < n; ++i) out += s;
        return out;
    };
    const std::array<std::string, 6> texts{times("\xE2\x81\xA7", 20000),                         // open isolates
                                           times("\xE2\x80\xAB", 20000) + "abc",                 // open embeddings
                                           times("\xE2\x81\xA7" "a\xE2\x81\xA6\xD7\x90", 5000),  // nested both ways
                                           times("\xE2\x81\xA9\xE2\x80\xAC", 10000),             // only closings
                                           "\xD7\x90\xFF\xD7" "a\xE2\x80" "b\xD7",               // invalid UTF-8
                                           times("a\xD7\x90", 20000)};                           // a cut at each letter
    for (std::size_t i = 0; i < texts.size(); ++i) {
        CAPTURE(i);
        for (const int cells : {0, 20}) {
            Fix f("", cells);
            f.te.setText(texts[i]);
            f.ctx.update(0);
            f.ctx.paintWindow(f.win);
            for (const Key k : {Key::Home, Key::Right, Key::Left, Key::End, Key::Backspace, Key::Left, Key::Delete, Key::Down})
                f.key(k);
            const std::size_t n = f.te.text().size();
            f.type("xA");
            CHECK(f.te.text().size() == n + 3);
            f.key(Key::Z, ctrl());
            f.ctx.paintWindow(f.win);
        }
    }
}

TEST_CASE("TextEdit bidi: undo and redo put each caret after what came back") {
    Fix f("ab CDE fg");
    f.te.setSelection({{0, 5}, {0, 7}});  // D
    f.key(Key::Backspace);
    CHECK(f.te.text() == bidiText("ab CE fg"));
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == bidiText("ab CDE fg"));
    CHECK(f.te.selectedText() == bidiText("D"));
    f.key(Key::Y, ctrl());
    CHECK(f.te.text() == bidiText("ab CE fg"));
    CHECK(f.cell() == 4);
}

TEST_CASE("TextEdit bidi: a word move goes on where a row ends in blanks") {
    Fix f("ABC DEF GHI", 5);
    REQUIRE(f.line(0).rows == 3);
    f.te.setSelection({{0, 0}, {0, 0}});
    std::vector<std::size_t> way;
    for (int i = 0; i < 4; ++i) {
        f.key(Key::Left, ctrl());
        way.push_back(f.te.caret().column);
    }
    CHECK(way == std::vector<std::size_t>{6, 13, 20, 20});
    way.clear();
    for (int i = 0; i < 4; ++i) {
        f.key(Key::Right, ctrl());
        way.push_back(f.te.caret().column);
    }
    CHECK(way == std::vector<std::size_t>{14, 7, 0, 0});
}

TEST_CASE("TextEdit bidi: random edits with several carets keep the layout and the carets whole") {
    std::mt19937 rng(9);
    Fix f("", 12), fresh("", 12);
    for (int i = 0; i < 12; ++i) f.te.appendText(randomLine(rng, 12) + "\n");
    f.ctx.update(0);
    constexpr std::array<Key, 10> kKeys{Key::Left, Key::Right, Key::Up,        Key::Down,   Key::Home,
                                        Key::End,  Key::Left,  Key::Backspace, Key::Delete, Key::Right};
    for (int i = 0; i < 600; ++i) {
        CAPTURE(i);
        const std::size_t lines = f.te.document().lineCount();
        if (rng() % 5 == 0) {
            std::vector<TextSelection> s;
            for (std::size_t k = 1 + rng() % 4; k > 0; --k) {
                const TextPosition a = f.te.document().clamp({rng() % lines, rng() % 40});
                const TextPosition b = rng() % 2 == 0 ? a : f.te.document().clamp({a.line + rng() % 2, rng() % 40});
                s.push_back({a, b});
            }
            f.te.setSelections(s, 0);
        }
        const std::string was = f.te.text();
        const auto selsBefore = f.te.selections();
        if (const auto what = rng() % 8; what < 4) f.key(kKeys[rng() % kKeys.size()], rng() % 3 == 0 ? shift() : wb::Modifiers{});
        else if (what == 4) f.key(kKeys[rng() % kKeys.size()], ctrl());
        else if (what == 5) f.key(rng() % 2 == 0 ? Key::Z : Key::Y, ctrl());
        else f.type(kPieces[rng() % kPieces.size()]);
        // A key that did something shows the caret.
        const bool shows = f.te.text() != was || f.te.selections() != selsBefore;
        const auto& d = wb::TestAccess::textEdit(f.te);
        REQUIRE(d.trailing.size() == d.sels.size());
        REQUIRE(d.sticky.size() == d.sels.size());
        // Each caret's side says something: another place on its line, or none.
        for (std::size_t k = 0; k < d.sels.size(); ++k) {
            const TextPosition c = d.sels[k].caret;
            CAPTURE(k);
            REQUIRE(c == f.te.document().clamp(c));
            REQUIRE(d.trailing[k] <= wb::detail::kAfter);
            if (d.trailing[k] == wb::detail::kRowEnd) {
                REQUIRE(d.layouts[c.line]);
                REQUIRE(Impl::rowIn(f.line(c.line), c.column, wb::detail::kRowEnd) != Impl::rowIn(f.line(c.line), c.column));
            }
        }
        if (shows) REQUIRE(caretInView(f));
        for (std::size_t k = 0; k + 1 < d.sels.size(); ++k) REQUIRE(d.sels[k].range().end <= d.sels[k + 1].range().start);
        if (i % 10 == 0) {
            fresh.te.setText(f.te.text());
            fresh.ctx.update(0);
            for (std::size_t l = 0; l < f.te.document().lineCount(); ++l) {
                if (!d.layouts[l] || !wb::TestAccess::textEdit(fresh.te).layouts[l]) continue;
                if (d.layouts[l]->dirtyFrom != wb::detail::LineLayout::kClean) continue;
                CAPTURE(l);
                REQUIRE(sameLayout(f.line(l), fresh.line(l)));
            }
        }
    }
}

TEST_CASE("TextEdit bidi: a caret steps over every row of random text") {
    std::mt19937 rng(10);
    for (int round = 0; round < 300; ++round) {
        std::string s;
        for (int i = 0; i < 24; ++i) s += "abcABCDE12 ("[rng() % 12];
        CAPTURE(s);
        Fix f(s, 7);
        const auto& L = f.line(0);
        const Key on = L.rtl() ? Key::Left : Key::Right, back = L.rtl() ? Key::Right : Key::Left;
        f.te.setSelection({{0, 0}, {0, 0}});
        for (int i = 0; i < 40; ++i) f.key(back);
        // As many presses as there are characters, and the same back.
        for (const Key k : {on, back}) {
            int n = 0;
            for (Place was{-1, -100}; n < 60 && f.place() != was; ++n) {
                was = f.place();
                f.key(k);
            }
            CHECK(n == 24 + 1);
        }
    }
}

TEST_CASE("TextEdit bidi: an edit where the direction changes keeps the caret in view") {
    // The Hebrew word stands at 100 to 200, and its end at 100: b...b, which starts at the same byte, is at 200.
    const std::string text = std::string(100, 'a') + std::string(100, 'A') + std::string(100, 'b');
    const auto start = [&](Fix& f) {
        f.te.setSelection({{0, 298}, {0, 300}});
        f.key(Key::Left);  // to the end of the word, in view
        REQUIRE(f.te.caret() == TextPosition{0, 300});
        REQUIRE(caretInView(f));
    };
    Fix f(text, 0, TextDirection::LeftToRight);
    start(f);
    SUBCASE("typing") {
        for (int i = 0; i < 3; ++i) {
            f.type("Z");
            CHECK(caretInView(f));
        }
        CHECK(f.te.caret().column == 306);
    }
    SUBCASE("Backspace") {
        for (int i = 0; i < 3; ++i) {
            f.key(Key::Backspace);
            CHECK(caretInView(f));
        }
    }
    SUBCASE("undo and redo") {
        f.type("Z");
        f.te.setScrollOffset({0, 0});
        f.key(Key::Backspace);
        CHECK(caretInView(f));
        f.key(Key::Z, ctrl());
        CHECK(caretInView(f));
        f.key(Key::Z, ctrl());
        CHECK(caretInView(f));
        f.key(Key::Y, ctrl());
        CHECK(caretInView(f));
    }
    SUBCASE("applyEdits in an input event") {
        f.te.runAsInputEvent([&] {
            f.te.applyEdits(std::vector<wb::TextReplace>{{{{0, 300}, {0, 300}}, bidiText("Z")}},
                            std::vector<TextSelection>{{{0, 302}, {0, 302}}});
        });
        f.ctx.update(0);
        CHECK(f.te.caret().column == 302);
        CHECK(caretInView(f));
    }
}

TEST_CASE("TextEdit bidi: an edit at the end of a wrapped row keeps that row in view") {
    // Each row a word of ten letters: a caret at a row's end after an edit shows that row, not the one below.
    std::string text;
    for (int i = 0; i < 60; ++i) text += "ABCDEFGHIJ";
    Fix f(text, 10);
    REQUIRE(f.line(0).rows == 60);
    f.te.setSelection({{0, 20 * 40 - 4}, {0, 20 * 40 - 4}});
    f.te.setScrollOffset({0, kLine * 40 - (400 - 2 * kY)});  // row 39 is the last in view
    f.ctx.update(0);
    const float at = f.te.scrollOffset().y;
    f.key(Key::Delete);
    f.type("I");  // after I, before J
    CHECK(f.te.scrollOffset().y == doctest::Approx(at));
    f.key(Key::Delete);
    f.type("J");  // at the row's end
    CHECK(f.te.caret().column == 20 * 40);
    CHECK(f.row() == static_cast<int>(std::lround(39 - at / kLine)));
    CHECK(f.te.scrollOffset().y == doctest::Approx(at));
    CHECK(caretInView(f));
}

TEST_CASE("TextEdit bidi: a move by dragging keeps the caret in view") {
    // Dropped behind the Hebrew word, whose left edge is in view and its right edge is not.
    Fix f("xy " + std::string(20, 'a') + std::string(100, 'A') + "bb", 0, TextDirection::LeftToRight);
    f.te.setSelection({{0, 0}, {0, 2}});
    f.ctx.update(1);
    f.ptr(PointerAction::Down, Fix::at(1));
    f.ptr(PointerAction::Move, Fix::at(10));
    f.ptr(PointerAction::Move, Fix::at(23.2f));  // on the last letter of the word: its far edge
    f.ptr(PointerAction::Up, Fix::at(23.2f));
    REQUIRE(f.te.text().starts_with(" aa"));
    REQUIRE(f.te.caret().column == 1 + 20 + 200 + 2);
    CHECK(caretInView(f));
}

TEST_CASE("TextEdit bidi: a caret steps over every row of random text with marks, tabs and emoji") {
    // One press for each cluster that shows, whatever stands between them; a word key never needs more, and
    // both ways end where the text does.
    std::mt19937 rng(16);
    constexpr std::array<std::string_view, 16> kSteps{"a", "bc", "A", "BC", "1", "2", " ", "(", "\t", "\xF0\x9F\x98\x80",
                                                      "\xE2\x80\x8E", "\xE2\x80\x8F", "\xE2\x81\xA7", "\xE2\x81\xA9",
                                                      "\xE2\x80\xAE", "\xE2\x80\xAC"};
    for (int round = 0; round < 300; ++round) {
        std::string s;
        for (int i = 0; i < 24; ++i) s += kSteps[rng() % kSteps.size()];
        CAPTURE(s);
        Fix f(s, 7, TextDirection::Auto, kEvenSize);
        const std::string t = f.te.text();
        const auto& L = f.line(0);
        int shown = 0;
        for (std::size_t i = 0; i < t.size();) {
            const std::size_t at = i;
            wb::detail::decodeUtf8(t, i);
            shown += std::fabs(Impl::xOf(L, i, wb::detail::kAfter) - Impl::xOf(L, at)) > 1;
        }
        const auto spot = [&] {
            const auto& d = wb::TestAccess::textEdit(f.te);
            const TextPosition c = d.sels[0].caret;
            return std::pair{Impl::rowIn(L, c.column, d.trailing[0]), Impl::xOf(L, c.column, d.trailing[0])};
        };
        const Key on = L.rtl() ? Key::Left : Key::Right, back = L.rtl() ? Key::Right : Key::Left;
        f.te.setSelection({{0, 0}, {0, 0}});
        for (int i = 0; i < 80; ++i) f.key(back);
        const auto first = spot();
        const auto walk = [&](Key k, wb::Modifiers m) {
            int n = 0;
            for (auto was = std::pair{std::uint32_t{99}, 0.f}; n < 200 && spot() != was; ++n) {
                was = spot();
                f.key(k, m);
            }
            return n - 1;
        };
        CHECK(walk(on, {}) == shown);
        const auto last = spot();
        CHECK(walk(back, {}) == shown);
        CHECK(spot() == first);
        CHECK(walk(on, ctrl()) <= shown);
        CHECK(spot() == last);
        CHECK(walk(back, ctrl()) <= shown);
        CHECK(spot() == first);
    }
}

TEST_CASE("TextEdit bidi: random edits of a long line keep the caret in view") {
    std::mt19937 rng(15);
    for (const int cells : {0, 20}) {
        Fix f("", cells);
        f.te.setText(randomLine(rng, 1200));
        f.ctx.update(0);
        for (int i = 0; i < 400; ++i) {
            CAPTURE(cells);
            CAPTURE(i);
            if (rng() % 8 == 0) f.click(static_cast<float>(rng() % 60), static_cast<int>(rng() % 20));
            if (rng() % 8 == 0) f.key(rng() % 2 == 0 ? Key::End : Key::Home);
            const std::string was = f.te.text();
            switch (rng() % 8) {
                case 0: f.key(Key::Backspace); break;
                case 1: f.key(Key::Delete); break;
                case 2: f.key(Key::Z, ctrl()); break;
                case 3: f.key(Key::Y, ctrl()); break;
                case 4: f.key(rng() % 2 == 0 ? Key::Backspace : Key::Delete, ctrl()); break;
                default: f.type(kPieces[rng() % kPieces.size()]); break;
            }
            if (f.te.text() != was) REQUIRE(caretInView(f));
        }
    }
}

TEST_CASE("TextEdit bidi: typing at the end of a long line keeps the caret in view and paints little") {
    std::string s;
    for (int i = 0; i < 3000; ++i) s += "some words " + bidiText("SHALOM OLAM ") + "12 ";
    Fix f;
    f.te.setText(s);
    f.ctx.update(0);
    const auto& stats = wb::TestAccess::textEdit(f.te).stats;
    for (const Key k : {Key::End, Key::Home}) {
        f.key(k);
        for (int i = 0; i < 3; ++i) f.type(k == Key::End ? "A" : "b");
        CHECK(f.caretX() >= 0);
        CHECK(f.caretX() <= 60 * kCell + 1);
        const auto shaped = stats.segmentsShaped;
        const wb::DrawList& dl = f.ctx.paintWindow(f.win);
        CHECK(stats.segmentsShaped - shaped < 40);
        CHECK(dl.vertices.size() < 4000);
    }
}

TEST_CASE("TextEdit bidi: touch handles stand at the selection's start and end") {
    Fix f("ab CDE fg");  // "ab EDC fg"
    const auto touch = [&](PointerAction a, wb::Vec2 p) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, 1});
        f.ctx.update(0);
    };
    f.ctx.update(1);
    touch(PointerAction::Down, Fix::at(4.5f));
    f.ctx.update(0.6);
    touch(PointerAction::Up, Fix::at(4.5f));
    REQUIRE(f.te.selectedText() == bidiText("CDE"));
    const auto knob = [&](bool caretEnd) {
        for (const auto& c : f.win.overlay().children())
            if (auto* h = dynamic_cast<wb::detail::SelectionHandle*>(c.get());
                h && h->isOpen() && h->caretEnd() == caretEnd)
                return h->knobRect().center();
        FAIL("no handle");
        return wb::Vec2{};
    };
    CHECK((knob(false).x - kX) / kCell > 5.9f);
    CHECK((knob(true).x - kX) / kCell < 3.1f);
    const wb::Vec2 from = knob(true);
    touch(PointerAction::Down, from);
    touch(PointerAction::Move, {from.x + 1.1f * kCell, from.y});
    touch(PointerAction::Up, {from.x + 1.1f * kCell, from.y});
    CHECK(f.te.selectedText() == bidiText("CD"));
    // Back to the word's end: the caret stands at the word's left edge again, not before the blank on its right.
    const wb::Vec2 back = knob(true);
    touch(PointerAction::Down, back);
    touch(PointerAction::Move, {back.x - 0.8f * kCell, back.y});
    touch(PointerAction::Up, {back.x - 0.8f * kCell, back.y});
    CHECK(f.te.selectedText() == bidiText("CDE"));
    CHECK(f.cell() == 3);
}

TEST_CASE("TextEdit bidi: the edit bar stands over all of the selection's boxes") {
    // The Hebrew word shows as "JI" at 40 to 42: the selection ends at its left edge.
    Fix f("\n\n\n\n\n\n1234567890 1234567890 1234 abcdefghijkl IJ kl");
    const auto touch = [&](PointerAction a, wb::Vec2 p) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, 1});
        f.ctx.update(0);
    };
    f.ctx.update(1);
    touch(PointerAction::Down, Fix::at(30, 6));
    f.ctx.update(0.6);
    touch(PointerAction::Move, Fix::at(40.8f, 6));
    touch(PointerAction::Up, Fix::at(40.8f, 6));
    REQUIRE(f.te.selectedText() == bidiText("abcdefghijkl IJ"));
    const wb::detail::EditBar* bar = nullptr;
    for (const auto& c : f.win.overlay().children())
        if (auto* b = dynamic_cast<wb::detail::EditBar*>(c.get()); b && b->isOpen()) bar = b;
    REQUIRE(bar);
    REQUIRE(bar->bounds().x > 1);  // not held by the window's edge
    CHECK(std::fabs(bar->bounds().center().x - Fix::at(34.5f).x) < 1);
}

TEST_CASE("TextEdit bidi: dropped text goes where the pointer is") {
    Fix f("ab CDE fg");
    f.te.setSelection({{0, 7}, {0, 9}});  // E, shown at 3
    f.ctx.update(1);
    f.ptr(PointerAction::Down, Fix::at(3.5f));
    f.ptr(PointerAction::Move, Fix::at(4.6f));
    f.ptr(PointerAction::Move, Fix::at(5.8f));  // right of C
    f.ctx.paintWindow(f.win);
    f.ptr(PointerAction::Up, Fix::at(5.8f));
    CHECK(f.te.text() == bidiText("ab ECD fg"));
    // A press beside the selection's text is a caret, not a drag.
    f.te.setSelection({{0, 3}, {0, 5}});  // E, now shown at 5
    f.ctx.update(1);
    f.click(3.4f);
    CHECK(f.te.selectedText().empty());
}

TEST_CASE("TextEdit bidi: search hits are painted on their glyphs") {
    Fix f("ab CDE 12 fg CD");
    auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
    th->rule({"TextEdit", "", {}, "find-match"}, {.background = kMark});
    th->rule({"TextEdit", "", {}, "find-current"}, {.background = kMark});
    f.ctx.setTheme(th);
    f.te.setSearch(bidiText("CD"), {});
    f.ctx.update(0);
    f.ctx.update(0);
    // "ab 12 EDC fg DC": each hit once.
    CHECK(boxesOf(f, kMark) == Boxes{{0, 7, 9}, {0, 13, 15}});
}

TEST_CASE("TextEdit bidi: a match in view in two parts is painted once") {
    Fix f;
    const std::string line = bidiText("ab ") + bidiText(std::string(150, 'C')) + " ef";
    f.te.setText(line);
    f.te.setSearch(line, {});
    f.ctx.update(0);
    f.ctx.update(0);
    const auto& stats = wb::TestAccess::textEdit(f.te).stats;
    const auto before = stats.matchesPainted;
    f.ctx.paintWindow(f.win);  // "ab " and the end of the Hebrew word
    CHECK(stats.matchesPainted - before == 1);
}

TEST_CASE("TextEdit bidi: the drop caret stands where the pointer is") {
    Fix f("X\nab CDE fg");
    f.te.setSelection({{0, 0}, {0, 2}});
    f.ctx.update(1);
    f.ptr(PointerAction::Down, Fix::at(0.5f));
    f.ptr(PointerAction::Move, Fix::at(3.f));
    const auto thin = [&] {  // the thin solid rects on the second row, in cells
        std::vector<int> out;
        const wb::DrawList& dl = f.ctx.paintWindow(f.win);
        for (const auto& cmd : dl.commands) {
            if (cmd.effect != wb::Effect::Solid) continue;
            for (std::uint32_t i = cmd.indexOffset; i + 5 < cmd.indexOffset + cmd.indexCount; i += 6) {
                const auto& a = dl.vertices[dl.indices[i]];
                const auto& c = dl.vertices[dl.indices[i + 2]];
                if (a.pos.y > kY + kLine - 2 && a.pos.y < kY + 2 * kLine && std::fabs(c.pos.x - a.pos.x) <= 1.51f)
                    out.push_back(static_cast<int>(std::lround((a.pos.x - kX) / kCell)));
            }
        }
        return out;
    };
    for (const auto& [x, cell] : {std::pair{3.2f, 3}, {5.8f, 6}, {2.9f, 3}, {6.1f, 6}}) {
        CAPTURE(x);
        f.ptr(PointerAction::Move, Fix::at(x, 1));
        CHECK(thin() == std::vector<int>{cell});
    }
    f.ptr(PointerAction::Up, Fix::at(6.1f, 1));
}

TEST_CASE("TextEdit bidi: a word breaker's places hold across level cuts") {
    // Thai letters, which only the function can break, with overrides that turn a part of a word around.
    constexpr std::array<std::string_view, 9> kThai{"\xE0\xB8\x81", "\xE0\xB8\x82", "\xE0\xB8\x81\xE0\xB8\x82\xE0\xB8\x83",
                                                   "\xE0\xB8\x81\xE0\xB8\x82", "\xE2\x80\xAE", "\xE2\x80\xAC", " ", "A", "b"};
    const wb::WordBreaker words = [](std::string_view word, std::vector<std::uint32_t>& out) {
        for (std::uint32_t i = 6; i < word.size(); i += 6) out.push_back(i);
    };
    std::mt19937 rng(13);
    Fix f("", 9, TextDirection::Auto, kEvenSize), fresh("", 9, TextDirection::Auto, kEvenSize);
    f.ctx.setWordBreaker(words);
    fresh.ctx.setWordBreaker(words);
    for (int round = 0; round < 400; ++round) {
        std::string s;
        for (std::size_t n = 5 + rng() % 40; n > 0; --n) s += bidiText(kThai[rng() % kThai.size()]);
        CAPTURE(s);
        f.te.setText(s);
        f.ctx.update(0);
        REQUIRE(placedAsPlain(f.line(0), s, TextDirection::Auto, kEven, &words));
        // An edit can move the breaks of the chunk before it.
        const TextPosition p = f.te.document().clamp({0, rng() % s.size()});
        f.te.document().replace({p, p}, bidiText(kThai[rng() % kThai.size()]));
        f.ctx.update(0);
        fresh.te.setText(f.te.text());
        fresh.ctx.update(0);
        REQUIRE(sameLayout(f.line(0), fresh.line(0)));
    }
}

TEST_CASE("TextEdit bidi: a wavy line far along a very long row is short and stays a wave") {
    // Past 2^24 a float no longer counts in ones: 4.2 million letters are 35 million units wide.
    const std::string s = "x" + bidiText("A") + std::string(4'200'000, 'y');
    Fix f;
    f.te.setText(s);
    const TextPosition at{0, s.size() - 20};
    f.te.setDecorations(f.te.decorationLayer("d"),
                        {{{at, {0, at.column + 6}}, "mark", DecorationKind::Squiggle, {}}});
    f.ctx.update(0);
    f.key(Key::End);
    REQUIRE(f.te.scrollOffset().x > 33'554'432.f);
    std::size_t vertices = 0;
    float lo = 1e9f, hi = -1e9f, top = 1e9f, bottom = -1e9f;
    for (const auto& v : f.ctx.paintWindow(f.win).vertices) {
        if (v.color != kMark.packABGR()) continue;
        ++vertices;
        lo = std::min(lo, v.pos.x);
        hi = std::max(hi, v.pos.x);
        top = std::min(top, v.pos.y);
        bottom = std::max(bottom, v.pos.y);
    }
    CHECK(vertices > 0);
    CHECK(vertices < 1000);
    CHECK(hi - lo == doctest::Approx(6 * kCell).epsilon(0.2));  // positions out there are 4 apart
    CHECK(bottom - top > 2);                                    // up and down
}
