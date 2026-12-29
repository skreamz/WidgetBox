#pragma once
// A TextEdit over MonoTestFont for tests of right-to-left and mixed lines: its window, a layout of each line made
// without the editor to compare with, and random edits against a fresh editor.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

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

namespace wb::test::edit {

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

inline constexpr float kCell = 8.4f;
inline constexpr float kLine = 16.8f;
inline constexpr float kX = 8;
inline constexpr float kY = 6;
// A cell of a size whose sums are exact, for tabs: on a tab stop a rounding error is worth a whole tab.
inline constexpr float kEvenSize = 10;
inline constexpr float kEven = 6;
// A shown direction mark at size 14 and at kEvenSize.
inline constexpr float kMarkCell = 31;
inline constexpr float kMarkEven = 22;
inline constexpr wb::Color kSel{10, 200, 30, 255};
inline constexpr wb::Color kMark{200, 10, 30, 255};

using Impl = std::remove_cvref_t<decltype(wb::TestAccess::textEdit(std::declval<const wb::TextEdit&>()))>;

inline wb::Modifiers ctrl() { return {.ctrl = true}; }
inline wb::Modifiers shift() { return {.shift = true}; }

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
inline bool caretInView(const Fix& f) {
    const auto r = f.te.caretRect();
    if (!r) return false;
    const auto& d = wb::TestAccess::textEdit(f.te);
    const wb::detail::LineLayout& L = f.line(d.sels[d.primary].caret.line);
    const std::size_t col = d.sels[d.primary].caret.column;
    const float x = d.caretAt(L, Impl::rowIn(L, col, d.trailing[d.primary]), Impl::xOf(L, col, d.trailing[d.primary]));
    const wb::Rect box = d.textBox();
    const bool across = std::isfinite(L.wrapWidth) || (x > box.x - 0.5f && x < box.x + box.w + 0.5f);
    return across && r->y > box.y - 0.5f && r->y + r->h < box.y + box.h + 0.5f;
}

// Solid rects of a colour as {row, from, to}, in cells.
inline std::vector<std::array<int, 3>> boxesOf(Fix& f, wb::Color col) {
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
// them, tabs measured in text order, and the blanks that hang past the edge of a right-to-left row. `mark`: the
// width of a shown direction mark, 0 when they are not shown.
inline std::vector<CaretStop> plainRow(std::string_view s, const wb::detail::BidiParagraph& p, std::size_t a, std::size_t b,
                                float wrap, float cell, float mark = 0) {
    std::vector<CaretStop> out;
    std::vector<float> w;
    float pen = 0;
    for (std::size_t i = a; i < b;) {
        out.push_back({static_cast<std::uint32_t>(i), 0, 0, false});
        const char32_t cp = wb::detail::decodeUtf8(s, i);
        w.push_back(cp == U'\t' ? wb::detail::tabAdvance(pen, 4 * cell)
                    : wb::detail::isBidiControl(cp) ? mark
                    : wb::detail::isControl(cp)     ? 0.f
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

inline wb::detail::BidiParagraph levelsOf(std::string_view s, TextDirection d, bool obey = true) {
    if (d != TextDirection::RightToLeft && !wb::detail::needsBidi(s)) return {};
    return wb::detail::resolveBidi(s, d, obey);
}

// Every stop of a line of the editor beside the reference's. Returns whether all are right.
inline bool placedAsPlain(const wb::detail::LineLayout& L, std::string_view s, TextDirection d, float cell,
                   const wb::WordBreaker* words = nullptr, float mark = 0) {
    const wb::detail::BidiParagraph p = levelsOf(s, d, mark == 0);
    if (L.mixed() != !p.runs.empty() || L.rtl() != (p.base == 1)) return false;
    if (s.empty()) return L.rows == 1;
    // The rows, as breakLines cuts them.
    std::vector<wb::detail::Cluster> cs;
    for (std::size_t i = 0; i < s.size();) {
        const std::size_t at = i;
        const char32_t cp = wb::detail::decodeUtf8(s, i);
        const float w = wb::detail::isBidiControl(cp) ? mark : wb::detail::isControl(cp) ? 0.f : cell;
        cs.push_back({static_cast<std::uint32_t>(at), w, cp == U' ' || cp == U'\t', cp == U'\t'});
    }
    const auto rows = wb::detail::breakLines(cs, s, 0, words, L.wrapWidth, true, 4 * cell);
    CHECK(rows.size() == L.rows);
    if (rows.size() != L.rows) return false;
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.5f; };
    for (std::uint32_t r = 0; r < L.rows; ++r) {
        const std::size_t a = cs[rows[r].first].byte, b = rows[r].last < cs.size() ? cs[rows[r].last].byte : s.size();
        const std::vector<CaretStop> want = plainRow(s, p, a, b, L.wrapWidth, cell, mark);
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
inline bool sameLayout(const wb::detail::LineLayout& a, const wb::detail::LineLayout& b) {
    if (a.rows != b.rows || a.mixed() != b.mixed() || a.rtl() != b.rtl() || a.visual.size() != b.visual.size() ||
        std::fabs(a.width - b.width) > 0.01f || a.segments.empty() != b.segments.empty())
        return false;
    if (a.mixed() && a.visual.size() != a.segments.size()) return false;
    if (a.visual != b.visual) return false;
    if (!std::ranges::equal(a.chunks, b.chunks, [](const wb::detail::Chunk& x, const wb::detail::Chunk& y) {
            return x.begin == y.begin && x.end == y.end && x.flags == y.flags && x.entry == y.entry && x.exit == y.exit &&
                   x.breakAfter == y.breakAfter && x.midCharacter == y.midCharacter && x.tab == y.tab && x.rtl == y.rtl &&
                   x.family == y.family && x.mark == y.mark;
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
inline bool samePicture(Fix& a, Fix& b, TextSelection sel, wb::Vec2 offset) {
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

inline constexpr std::array<std::string_view, 34> kPieces{
    "a", "b", "word", "A", "B", "C", "WORD", "SHALOM", " ", "  ", " ", "1", "23", "4.5", "(", ")", "[", "]", ",", "-",
    "\t", "\xD8\xA7", "\xD8\xA8\xD9\x84", "\xD9\xA1\xD9\xA2", "\xD6\xB0", "\xCC\x81", "\xF0\x9F\x98\x80",
    "\xE2\x80\x8F", "\xE2\x80\x8E", "\xE2\x81\xA7", "\xE2\x81\xA9", "\xE2\x80\xAE", "\xE2\x80\xAC", "+"};

inline std::string randomLine(std::mt19937& rng, std::size_t pieces) {
    std::string s;
    for (std::size_t i = 0; i < pieces; ++i) s += kPieces[rng() % kPieces.size()];
    return bidiText(s);
}

// `marks`: with direction marks shown, and now and then not.
inline void editRandomly(unsigned seed, int cells, std::size_t pieces, int edits, bool marks = false,
                         wb::LayoutDirection layout = wb::LayoutDirection::LeftToRight) {
    std::mt19937 rng(seed);
    Fix f("", cells), fresh("", cells);
    for (Fix* x : {&f, &fresh}) {
        x->ctx.setLayoutDirection(layout);
        x->te.setSpanStyle("fam", wb::TextSpanStyle{.foreground = kMark, .fontFamily = "Other"});
        x->te.setSpanStyle("bg", wb::TextSpanStyle{.background = kSel});
        x->te.setDirectionMarksShown(marks);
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
        if (marks && rng() % 12 == 0) {
            const bool on = !f.te.directionMarksShown();
            for (Fix* x : {&f, &fresh}) x->te.setDirectionMarksShown(on);
        }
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
}  // namespace wb::test::edit
