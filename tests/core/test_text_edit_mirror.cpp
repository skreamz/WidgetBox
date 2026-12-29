// TextEdit in a right-to-left layout: every row ends at the text box's right edge, and all that is drawn on a
// row, clicked or scrolled goes with it.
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
#include <utility>
#include <vector>

#include "bidi_support.hpp"
#include "caret_moves.hpp"
#include "test_support.hpp"
#include "text_edit_bidi_support.hpp"
#include "text_edit_detail.hpp"
#include "touch_selection.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

using namespace wb::test::edit;
using doctest::Approx;
using wb::LayoutDirection;
using wb::Rect;
using wb::Vec2;
constexpr LayoutDirection kLtr = LayoutDirection::LeftToRight, kRtl = LayoutDirection::RightToLeft;

void turn(Fix& f, LayoutDirection d) {
    f.ctx.setLayoutDirection(d);
    f.ctx.update(0);
}

const Impl& in(const Fix& f) { return wb::TestAccess::textEdit(f.te); }

// The right edge of the text box.
float edge(const Fix& f) {
    const Rect box = in(f).textBox();
    return box.x + box.w;
}

Rect rectOf(const Fix& f, std::size_t line, std::size_t col, bool trailing = false) {
    const auto r = f.te.rectAt({line, col}, trailing);
    REQUIRE(r);
    return *r;
}

// The solid boxes drawn in a colour, in window units, from the top and the left.
std::vector<Rect> solids(Fix& f, wb::Color color) {
    std::vector<Rect> out;
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    for (const auto& cmd : dl.commands) {
        if (cmd.effect != wb::Effect::Solid) continue;
        for (std::uint32_t i = 0; i + 5 < cmd.indexCount; i += 6) {
            float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
            bool same = true;
            for (std::uint32_t k = 0; k < 6; ++k) {
                const wb::Vertex& v = dl.vertices[dl.indices[cmd.indexOffset + i + k]];
                same = same && v.color == color.packABGR();
                x0 = std::min(x0, v.pos.x), x1 = std::max(x1, v.pos.x);
                y0 = std::min(y0, v.pos.y), y1 = std::max(y1, v.pos.y);
            }
            if (same) out.push_back({x0, y0, x1 - x0, y1 - y0});
        }
    }
    std::ranges::sort(out, [](const Rect& a, const Rect& b) { return std::pair(a.y, a.x) < std::pair(b.y, b.x); });
    return out;
}

// The box around everything drawn in a colour.
std::optional<Rect> hull(Fix& f, wb::Color color) {
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (const wb::Vertex& v : dl.vertices) {
        if (v.color != color.packABGR()) continue;
        x0 = std::min(x0, v.pos.x), x1 = std::max(x1, v.pos.x);
        y0 = std::min(y0, v.pos.y), y1 = std::max(y1, v.pos.y);
    }
    if (x1 < x0) return std::nullopt;
    return Rect{x0, y0, x1 - x0, y1 - y0};
}

// --- the slow reference: each row laid out alone and put at the right edge ---

struct Row {
    std::vector<CaretStop> stops;  // x from the edge of the text box where the rows start
};

std::vector<Row> referenceRows(std::string_view s, float wrap, float cell, bool fromRight) {
    const wb::detail::BidiParagraph p = levelsOf(s, TextDirection::Auto);
    std::vector<wb::detail::Cluster> cs;
    for (std::size_t i = 0; i < s.size();) {
        const std::size_t at = i;
        const char32_t cp = wb::detail::decodeUtf8(s, i);
        const float w = wb::detail::isControl(cp) || wb::detail::isBidiControl(cp) ? 0.f : cell;
        cs.push_back({static_cast<std::uint32_t>(at), w, cp == U' ' || cp == U'\t', cp == U'\t'});
    }
    std::vector<Row> out;
    if (s.empty()) return {Row{{CaretStop{0, 0, 0, false}}}};
    for (const auto& r : wb::detail::breakLines(cs, s, 0, nullptr, wrap, true, 4 * cell)) {
        const std::size_t a = cs[r.first].byte, b = r.last < cs.size() ? cs[r.last].byte : s.size();
        Row row{plainRow(s, p, a, b, wrap, cell)};
        float left = 1e9f, right = 0, edge = 0;
        for (const CaretStop& st : row.stops) left = std::min({left, st.x, st.before}), right = std::max({right, st.x, st.before});
        const bool last = r.last >= cs.size(), against = (p.base == 1) != fromRight;
        edge = fromRight ? right : 0.f;  // (plainRow has a Hebrew row's blanks that do not fit left of 0)
        if (against && !(last && right - left <= wrap)) {
            // The blanks at its end hang past the edge: all of them, on a line's last row those that do not fit.
            float blanks = 0;
            std::size_t k = row.stops.size() - 1;
            for (; k > 0; --k) {
                std::size_t at = row.stops[k - 1].byte;
                const float w = std::abs(row.stops[k].before - row.stops[k - 1].x);
                const char32_t cp = wb::detail::decodeUtf8(s, at);
                if (w > 0 && cp != U' ' && cp != U'\t') break;
                blanks += w;
            }
            if (last) blanks = std::min(blanks, right - left - wrap);
            edge = fromRight ? right - blanks : left + blanks;
        }
        for (CaretStop& st : row.stops) st.x -= edge, st.before -= edge;
        out.push_back(std::move(row));
    }
    return out;
}

void compareWithReference(unsigned seed, int cells, int count, LayoutDirection layout) {
    std::mt19937 rng(seed);
    Fix f("", cells, TextDirection::Auto, kEvenSize);
    turn(f, layout);
    const bool fromRight = layout == kRtl;
    const float wrap = cells > 0 ? in(f).textBox().w : std::numeric_limits<float>::infinity();
    int hung = 0, clicks = 0;
    for (int i = 0; i < count; ++i) {
        std::string text;
        for (std::size_t l = 0, n = 1 + rng() % 3; l < n; ++l) text += (l ? "\n" : "") + randomLine(rng, rng() % 24);
        CAPTURE(text);
        f.te.setText(text);
        f.ctx.update(0);
        const Rect box = in(f).textBox();
        const float from = fromRight ? edge(f) : box.x;
        for (std::size_t l = 0; l < f.te.document().lineCount(); ++l) {
            const std::vector<Row> rows = referenceRows(f.te.document().lineText(l), wrap, kEven, fromRight);
            REQUIRE(rows.size() == f.line(l).rows);
            for (std::size_t r = 0; r < rows.size(); ++r) {
                const std::vector<CaretStop>& s = rows[r].stops;
                CAPTURE(l);
                CAPTURE(r);
                for (std::size_t k = 0; k < s.size(); ++k) {
                    CAPTURE(k);
                    const float x = from + s[k].x;
                    if (k + 1 == s.size()) {
                        if (r + 1 < rows.size()) continue;
                        // The line's end, drawn inside the box.
                        const Rect at = rectOf(f, l, s[k].byte);
                        const float inside = fromRight ? std::min(x, edge(f) - 1) : levelsOf(f.te.document().lineText(l), TextDirection::Auto).base == 1 ? std::max(x, box.x) : x;
                        REQUIRE(at.x == Approx(inside).epsilon(0.001));
                        continue;
                    }
                    const float next = from + s[k + 1].before, lo = std::min(x, next), hi = std::max(x, next);
                    const Rect at = rectOf(f, l, s[k].byte);
                    REQUIRE(std::abs(at.x - lo) < 0.5f);
                    REQUIRE(std::abs(at.w - (hi - lo)) < 0.5f);
                    if (fromRight ? hi > edge(f) + 0.5f : lo < box.x - 0.5f) ++hung;
                    if (hi - lo < 1) continue;
                    // Either half goes to the place at that side.
                    for (const bool right : {false, true}) {
                        const Vec2 p{lo + (hi - lo) * (right ? 0.8f : 0.2f), at.y + at.h * 0.5f};
                        if (p.x < box.x || p.x > edge(f)) continue;
                        ++clicks;
                        const TextPosition want{l, right == s[k].rtl ? s[k].byte : s[k + 1].byte};
                        REQUIRE(f.te.positionAt(p) == want);
                    }
                }
            }
        }
    }
    CHECK(clicks > count);
    CHECK((cells == 0) == (hung == 0));
}

}  // namespace

TEST_CASE("TextEdit mirror: a mirrored editor is the plain one, row by row at the right") {
    compareWithReference(1, 14, 500, kRtl);
    compareWithReference(2, 0, 500, kRtl);
}

TEST_CASE("TextEdit mirror: rows that read against the edge are flush with it in both layouts") {
    compareWithReference(3, 14, 500, kLtr);
    compareWithReference(4, 10, 500, kRtl);
}

TEST_CASE("TextEdit mirror: random edits keep it so") {
    editRandomly(4, 14, 60, 250, false, kRtl);
    editRandomly(5, 0, 60, 250, false, kRtl);
}

namespace {
// `edits` random ones of a line of `size` bytes, each of up to an 80th of it. The widest it gets is more than
// `apart` wider than the narrowest.
void editLongLine(std::size_t size, int edits, float apart) {
    CAPTURE(size);
    std::mt19937 rng(7);
    std::string s;
    while (s.size() < size) s += "some english words, " + bidiText("SHALOM OLAM ") + "12 (34) ";
    Fix f("short\nSHORT\n");
    f.te.document().replace({{2, 0}, {2, 0}}, s);
    turn(f, kRtl);
    float narrowest = 1e9f, widest = 0;
    for (int i = 0; i < edits; ++i) {
        CAPTURE(i);
        const std::size_t len = f.te.document().lineLength(2);
        const TextPosition a = f.te.document().clamp({2, rng() % (len + 1)});
        const TextPosition b = f.te.document().clamp({2, std::min(len, a.column + rng() % (size / 80))});
        const unsigned what = rng() % 5;
        if (what == 0) f.key(Key::Z, ctrl());
        else if (what == 1) f.key(Key::Y, ctrl());
        else if (what == 2) f.te.applyEdits({{{a, b}, {}}});
        else f.te.applyEdits({{{a, a}, randomLine(rng, what == 3 ? 3 : size / 800)}});
        f.te.setScrollOffset({0, 0});
        f.ctx.update(0);
        REQUIRE(f.te.scrollOffset().x == 0);
        REQUIRE(std::abs(rectOf(f, 0, 4).x + kCell - edge(f)) < 0.5f);
        REQUIRE(std::abs(rectOf(f, 1, 0).x + kCell - edge(f)) < 0.5f);
        const auto& L = f.line(2);
        if (L.segments.empty()) continue;  // undone to the empty line
        const float width = Impl::rowWidth(L, 0);
        narrowest = std::min(narrowest, width), widest = std::max(widest, width);
        // (Far along so long a row a float counts in 32nds.)
        const wb::detail::Segment& last = L.shown(L.segments.size() - 1);
        const Rect r = rectOf(f, 2, last.begin);
        const float x = last.rtl ? r.x + r.w : r.x + last.width;
        REQUIRE(std::abs(x - edge(f)) < 0.5f);
    }
    CHECK(widest - narrowest > apart);
}
}  // namespace

TEST_CASE("TextEdit mirror: random edits of a 300 KB line leave the rows at the right edge") {
    editLongLine(300 * 1024, 8, 1000);  // few of the long line, for the time they take
    editLongLine(6 * 1024, 300, 100);
}

// --- left to right in English beside right to left in Hebrew ---

namespace {

constexpr wb::Color kCurrentLine{31, 41, 51, 255}, kHit{61, 71, 81, 255}, kHitNow{91, 101, 111, 255};
constexpr wb::Color kFold{121, 131, 141, 255}, kGutter{15, 25, 35, 255}, kInk{251, 241, 231, 255};
constexpr wb::Color kWave{200, 100, 10, 255}, kBox{10, 100, 200, 255}, kMarker{100, 10, 200, 255};

// The same editor twice: one laid out left to right, and one right to left whose letters read the other way.
// Everything about the second is the reflection of the first.
struct Twins {
    Fix a, b;
    bool against;  // each text reads against its layout
    float offsetSlack = 1.05f;  // left to right there is a unit of room for the caret at the far end

    Twins(std::string_view text, int cells, bool againstLayout = false)
        : a(letters(text, againstLayout), cells,
            againstLayout ? TextDirection::RightToLeft : TextDirection::LeftToRight),
          b(letters(text, !againstLayout), cells,
            againstLayout ? TextDirection::LeftToRight : TextDirection::RightToLeft),
          against(againstLayout) {
        for (Fix* f : {&a, &b}) {
            auto th = std::make_shared<wb::Theme>(f->te.theme());
            th->rule({"TextEdit"}, {.foreground = kInk, .padding = wb::Insets{12, 6, 8, 6}});
            th->rule({"TextEdit", "", {}, "current-line"}, {.background = kCurrentLine});
            th->rule({"TextEdit", "", {}, "find-match"}, {.background = kHit});
            th->rule({"TextEdit", "", {}, "find-current"}, {.background = kHitNow});
            th->rule({"TextEdit", "", {}, "fold"}, {.background = kFold, .radius = 0.f, .padding = wb::Insets{4, 0, 4, 0}});
            th->rule({"TextEdit", "", {}, "gutter"}, {.background = kGutter, .padding = wb::Insets{6, 0, 10, 0}});
            th->rule({"TextDecoration", "wave", {}, ""}, {.foreground = kWave});
            th->rule({"TextDecoration", "box", {}, ""}, {.border = kBox});
            th->rule({"GutterMarker", "dot", {}, ""}, {.foreground = kMarker});
            f->ctx.setTheme(th);
        }
        turn(b, kRtl);
        a.ctx.update(0);
    }
    static std::string letters(std::string_view s, bool capitals) {
        std::string out(s);
        if (capitals)
            for (char& c : out)
                if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        return out;
    }
    std::string textFor(const Fix& f, std::string_view s) const { return letters(s, (&f == &a) == against); }
    float width() const { return a.win.size().w; }

    // The n-th character of a line as a position, and back.
    static TextPosition at(const Fix& f, std::size_t line, std::size_t n) {
        const std::string s = f.te.document().lineText(line);
        std::size_t i = 0;
        while (n-- > 0 && i < s.size()) wb::detail::decodeUtf8(s, i);
        return {line, i};
    }
    static std::pair<std::size_t, std::size_t> charAt(const Fix& f, TextPosition p) {
        const std::string s = f.te.document().lineText(p.line);
        std::size_t n = 0;
        for (std::size_t i = 0; i < p.column; ++n) wb::detail::decodeUtf8(s, i);
        return {p.line, n};
    }
    static std::string selections(const Fix& f) {
        std::string out;
        for (const TextSelection& s : f.te.selections())
            for (const TextPosition p : {s.anchor, s.caret}) {
                const auto [l, n] = charAt(f, p);
                out += std::to_string(l) + ":" + std::to_string(n) + " ";
            }
        return out;
    }

    void key(Key k, wb::Modifiers m = {}) {
        a.key(k, m);
        b.key(k == Key::Left ? Key::Right : k == Key::Right ? Key::Left : k, m);
    }
    void type(std::string_view s) {
        a.type(textFor(a, s));
        b.type(textFor(b, s));
    }
    void compose(std::string_view s) {
        for (Fix* f : {&a, &b}) {
            f->ctx.queueEvent(f->win.id(), wb::TextEditingEvent{bidiText(textFor(*f, s)), -1, 0});
            f->ctx.update(0);
        }
    }
    void ptr(PointerAction act, Vec2 p, wb::Modifiers m = {}) {
        a.ptr(act, p, m);
        b.ptr(act, {width() - p.x, p.y}, m);
    }
    void press(Vec2 p, wb::Modifiers m = {}) {
        a.ctx.update(1), b.ctx.update(1);  // no double click
        ptr(PointerAction::Down, p, m);
        ptr(PointerAction::Up, p, m);
    }
    template <class F>
    void both(F&& f) {
        for (Fix* x : {&a, &b}) {
            f(*x);
            x->ctx.update(0);
        }
    }

    // The state of the two is the same, and the places are reflected.
    bool same() {
        if (a.te.document().lineCount() != b.te.document().lineCount()) return false;
        CHECK(selections(a) == selections(b));
        CHECK(std::abs(a.te.scrollOffset().x - b.te.scrollOffset().x) <= offsetSlack);
        CHECK(a.te.scrollOffset().y == Approx(b.te.scrollOffset().y));
        const auto ca = a.te.textInputArea(), cb = b.te.textInputArea();
        const float xa = ca->rect.x + ca->cursorX, xb = cb->rect.x + cb->cursorX;
        CAPTURE(xa);
        CAPTURE(xb);
        CHECK(std::abs(width() - xa - 1 - xb) <= 1.05f + offsetSlack);
        CHECK(ca->rect.y == Approx(cb->rect.y));
        return selections(a) == selections(b) && std::abs(width() - xa - 1 - xb) <= 1.05f + offsetSlack;
    }
    // What both draw in a colour, reflected, where it is in view.
    void sameSolids(wb::Color color, std::size_t least) {
        CAPTURE(color.packABGR());
        // (What a row has under the gutter is clipped.)
        const Rect view = color == kGutter ? a.te.bounds() : in(a).textBox();
        const auto shown = [&](Fix& f, bool reflect) {
            std::vector<Rect> out;
            for (Rect r : solids(f, color)) {
                if (reflect) r.x = width() - r.x - r.w;
                const float x0 = std::max(r.x, view.x), x1 = std::min(r.x + r.w, view.x + view.w);
                if (x1 - x0 > 2.5f) out.push_back({x0, r.y, x1 - x0, r.h});
            }
            std::ranges::sort(out, [](const Rect& p, const Rect& q) {
                return std::pair(std::lround(p.y), p.x) < std::pair(std::lround(q.y), q.x);
            });
            return out;
        };
        const std::vector<Rect> x = shown(a, false), y = shown(b, true);
        CHECK(x.size() >= least);
        REQUIRE(x.size() == y.size());
        for (std::size_t i = 0; i < x.size(); ++i) {
            CAPTURE(i);
            CHECK(std::abs(x[i].x - y[i].x) <= 1.05f + offsetSlack);
            CHECK(std::abs(x[i].w - y[i].w) <= 1.05f + offsetSlack);
            CHECK(x[i].y == Approx(y[i].y));
            CHECK(x[i].h == Approx(y[i].h));
        }
    }
    void sameHull(wb::Color color) {
        CAPTURE(color.packABGR());
        const auto x = hull(a, color), y = hull(b, color);
        REQUIRE(x);
        REQUIRE(y);
        CHECK(std::abs(width() - y->x - y->w - x->x) <= 1.05f + offsetSlack);
        CHECK(std::abs(x->w - y->w) <= 1.05f);
        CHECK(x->y == Approx(y->y));
    }
};

const std::string kProse =
    "some words that are here\n\n  a line that starts with blanks and is a good deal longer than the others are\n"
    "abc\nmore of it - and more (and more)\nthe same words, again and again\n\nend";

std::string randomWords(std::mt19937& rng, std::size_t n) {
    static constexpr std::array<std::string_view, 9> words{"a", "of", "word", "longer", " ", "  ", "-", "thequickbrown", " it "};
    std::string out;
    for (std::size_t i = 0; i < n; ++i) out += words[rng() % words.size()];
    return out;
}

// Steps of all kinds at both.
void walk(unsigned seed, bool against, int steps) {
    std::mt19937 rng(seed);
    CAPTURE(seed);
    CAPTURE(against);
    Twins t(kProse, 0, against);
    t.both([](Fix& f) { f.te.setLineNumbers(true); });
    REQUIRE(t.same());
    for (int i = 0; i < steps; ++i) {
        const unsigned what = rng() % 16;
        CAPTURE(i);
        CAPTURE(what);
        const wb::Modifiers m{.shift = rng() % 3 == 0, .ctrl = rng() % 4 == 0};
        const float w = in(t.a).textBox().w;
        // Off the edges and the middles of the characters.
        const float col = std::floor(static_cast<float>(rng() % 1000) / 1000 * w / kCell);
        const float shift = std::fmod(t.a.te.scrollOffset().x, kCell);
        const Vec2 p{std::min(in(t.a).textBox().x + (col + (rng() % 2 ? 0.25f : 0.75f)) * kCell - shift, edge(t.a) - 3),
                     kY + kLine * (static_cast<float>(rng() % 12) + 0.5f)};
        switch (what) {
        case 0: case 1: t.key(rng() % 2 ? Key::Left : Key::Right, m); break;
        case 2: case 3: t.key(rng() % 2 ? Key::Up : Key::Down, {.shift = m.shift}); break;
        case 4: t.key(rng() % 2 ? Key::Home : Key::End, m); break;
        case 5: t.key(rng() % 2 ? Key::Backspace : Key::Delete); break;
        case 6: case 7: case 8:
            // (Typing where the caret is out of view shows all that was typed, but for English in a left-to-right
            // layout, where only the caret comes into view.)
            if (!std::ranges::all_of(t.a.te.selections(), &wb::TextSelection::empty)) t.key(Key::Backspace);
            else if (!caretInView(t.a)) t.key(Key::Left), t.key(Key::Right);
            t.type(randomWords(rng, 1 + rng() % 4));
            break;
        case 9: t.press(p, {.shift = m.shift}); break;
        case 10:  // a column selection
            t.ptr(PointerAction::Down, p, {.shift = true, .alt = true});
            t.ptr(PointerAction::Move, {std::min(p.x + 5 * kCell, edge(t.a) - 3), p.y + 2 * kLine}, {.shift = true, .alt = true});
            t.ptr(PointerAction::Up, {std::min(p.x + 5 * kCell, edge(t.a) - 3), p.y + 2 * kLine}, {.shift = true, .alt = true});
            break;
        case 11: t.key(rng() % 2 ? Key::Z : Key::Y, ctrl()); break;
        case 12: t.key(Key::Enter); break;
        case 13: {
            const float room = static_cast<float>(rng() % 5) * 0.1f * t.width();
            t.both([&](Fix& f) {
                f.te.layout().margin = {0, 0, room, 0};
                f.te.invalidateLayout();
            });
            // (The margin is at the layout's end in both.)
            break;
        }
        case 14: {
            const float x = static_cast<float>(rng() % 200);
            t.both([&](Fix& f) { f.te.setScrollOffset({x, f.te.scrollOffset().y}); });
            break;
        }
        default: t.key(rng() % 2 ? Key::Up : Key::Down, {.shift = true, .alt = true}); break;
        }
        REQUIRE(t.same());
        if (i % 5 == 0) {
            t.sameSolids(kSel, 0);
            t.sameSolids(kCurrentLine, 0);
        }
    }
}

// The same wrapped text in both layouts and the same steps: rows and carets are the same but for each row's place.
void walkSame(unsigned seed, int cells, int steps) {
    std::mt19937 rng(seed);
    CAPTURE(seed);
    std::string text;
    for (int l = 0; l < 8; ++l) text += randomLine(rng, rng() % 40) + "\n";
    Fix a(text, cells), b(text, cells);
    turn(b, kRtl);
    const auto each = [&](auto&& f) {
        for (Fix* x : {&a, &b}) {
            f(*x);
            x->ctx.update(0);
        }
    };
    // How far right of its place in `a` a row stands in `b`.
    const auto moved = [&](std::size_t line, std::uint32_t sub) {
        const auto& L = b.line(line);
        return in(b).textBox().w - Impl::rowWidth(L, sub) + Impl::rowHang(L, sub, true) + Impl::rowHang(L, sub, false);
    };
    int clicks = 0;
    for (int i = 0; i < steps; ++i) {
        const unsigned what = rng() % 10;
        CAPTURE(i);
        CAPTURE(what);
        const wb::Modifiers m{.shift = rng() % 3 == 0, .ctrl = rng() % 4 == 0};
        const Key arrow = rng() % 2 ? Key::Left : Key::Right, edgeKey = rng() % 2 ? Key::Home : Key::End;
        const std::string put = randomLine(rng, 1 + rng() % 5);
        if (what < 2) {
            // (An empty line is gone through the way its layout runs.)
            if (a.te.document().lineLength(a.te.caret().line) > 0) each([&](Fix& f) { f.key(arrow, m); });
        } else if (what == 2) {
            each([&](Fix& f) { f.key(edgeKey, m); });
        } else if (what == 3) {
            each([&](Fix& f) { f.key(edgeKey == Key::Home ? Key::Backspace : Key::Delete); });
        } else if (what < 6) {
            each([&](Fix& f) { f.type(put); });
        } else if (what == 6) {
            each([&](Fix& f) { f.key(edgeKey == Key::Home ? Key::Z : Key::Y, ctrl()); });
        } else if (what == 7) {
            const float room = static_cast<float>(rng() % 4) * 2 * kCell;
            each([&](Fix& f) {
                f.te.layout().margin = {0, 0, room, 0};
                f.te.invalidateLayout();
            });
        } else {
            // A press on the same cluster of both.
            const float x = in(a).textBox().x + static_cast<float>(rng() % 1000) / 1000 * in(a).textBox().w;
            const float y = kY + kLine * (static_cast<float>(rng() % 12) + 0.5f);
            const TextPosition p = a.te.positionAt({x, y});
            const auto& L = a.line(p.line);
            const auto top = static_cast<std::size_t>(std::floor((y - in(a).origin().y) / kLine));
            const std::size_t first = in(a).rows.firstRow(p.line);
            if (top < first || top - first >= L.rows) continue;
            const auto sub = static_cast<std::uint32_t>(top - first);
            const float to = x - in(a).textBox().x + in(b).textBox().x + moved(p.line, sub);
            if (to >= edge(b)) continue;  // past the row, where the other has no room
            ++clicks;
            each([&](Fix& f) {
                f.ctx.update(1);
                f.ptr(PointerAction::Down, {&f == &a ? x : to, y}, {.shift = m.shift});
                f.ptr(PointerAction::Up, {&f == &a ? x : to, y}, {.shift = m.shift});
            });
        }
        REQUIRE(a.te.text() == b.te.text());
        REQUIRE(a.te.selections() == b.te.selections());
        REQUIRE(in(a).trailing == in(b).trailing);
        REQUIRE(a.te.scrollOffset().y == Approx(b.te.scrollOffset().y));
        const TextPosition c = a.te.caret();
        const auto ca = a.te.textInputArea(), cb = b.te.textInputArea();
        REQUIRE(ca->rect.y == Approx(cb->rect.y));
        const std::uint32_t sub = Impl::rowIn(a.line(c.line), c.column, in(a).trailing[0]);
        // From where the caret stands on the row, for either can be at the edge after blanks that hang.
        const auto& L = a.line(c.line);
        const float x = Impl::xOf(L, c.column, in(a).trailing[0]) - Impl::rowHang(L, sub, false);
        REQUIRE(std::abs(ca->cursorX - (L.rtl() ? std::max(x, 0.f) : x)) < 0.5f);
        REQUIRE(std::abs(cb->cursorX - std::min(x + moved(c.line, sub), cb->rect.w - 1)) < 0.5f);
    }
    CHECK(clicks > 0);
}

}  // namespace

TEST_CASE("TextEdit mirror: a wrapped text goes through the same steps in both layouts") {
    for (unsigned seed = 41; seed <= 70; ++seed) walkSame(seed, seed % 2 ? 14 : 24, 80);
}

TEST_CASE("TextEdit mirror: Hebrew from the right is English from the left, step by step") {
    for (unsigned seed = 1; seed <= 30; ++seed) {
        walk(seed, false, 80);
    }
}

TEST_CASE("TextEdit mirror: English from the right is Hebrew from the left, step by step") {
    for (unsigned seed = 101; seed <= 130; ++seed) {
        walk(seed, true, 80);
    }
}

TEST_CASE("TextEdit mirror: everything drawn on a row follows it") {
    for (const bool against : {false, true})
        for (const int cells : {0, 20}) {
            CAPTURE(against);
            CAPTURE(cells);
            Twins t(kProse, cells, against);
            t.both([](Fix& f) {
                f.te.setLineNumbers(true).addGutter("marks", 20);
                f.te.setGutterMarker("marks", 3, wb::GutterMarker{"dot", {}, {}, "a dot"});
                f.te.setFoldRegions({{4, 5}});
                const auto layer = f.te.decorationLayer("d");
                f.te.setDecorations(layer, {{{Twins::at(f, 0, 5), Twins::at(f, 0, 10)}, "wave", DecorationKind::Squiggle, "a wave"},
                                            {{Twins::at(f, 3, 3), Twins::at(f, 3, 3)}, "mark", DecorationKind::Highlight, "the end"},
                                            {{Twins::at(f, 4, 9), Twins::at(f, 4, 12)}, "box", DecorationKind::Box, {}},
                                            {{Twins::at(f, 0, 12), Twins::at(f, 2, 2)}, "mark", DecorationKind::Underline, {}}});
                f.te.setSelection({Twins::at(f, 3, 1), Twins::at(f, 4, 6)});
            });
            t.sameSolids(kSel, 2);  // a line's end, with its line break
            t.sameSolids(kMark, 4);
            t.sameSolids(kGutter, 1);
            t.sameHull(kWave);
            t.sameHull(kBox);
            t.sameHull(kMarker);
            t.sameHull(kInk);
            // The current line and the search hits.
            t.both([&](Fix& f) {
                f.te.setSelection({Twins::at(f, 4, 6), Twins::at(f, 4, 6)});
                f.te.setSearch(bidiText(t.textFor(f, "and")), {});
                f.ctx.update(1);
            });
            t.sameSolids(kCurrentLine, 1);
            t.sameSolids(kHit, 3);
            // A fold's box, and a press on it.
            t.both([](Fix& f) { f.te.fold(4); });
            t.sameSolids(kFold, 1);
            const auto box = solids(t.a, kFold);
            REQUIRE(box.size() == 1);
            t.press({box[0].x + 3, box[0].y + 8});
            CHECK_FALSE(t.a.te.isFolded(4));
            CHECK_FALSE(t.b.te.isFolded(4));
            // The gutter's columns.
            for (Fix* f : {&t.a, &t.b}) {
                std::vector<std::string> pressed;
                wb::Connection c = f->te.gutterPressed.connect(
                    [&](std::string_view id, std::size_t line, const wb::PointerEvent&) {
                        pressed.push_back(std::string(id) + std::to_string(line));
                    });
                const float w = f->te.gutterWidth();
                const Rect tb = in(*f).textBox();
                const auto from = [&](float x) { return f == &t.a ? tb.x - w + x : tb.x + tb.w + w - x; };
                CHECK(in(*f).gutterBox().w == w);
                const float y = rectOf(*f, 3, 0).center().y;
                for (const float x : {10.f, 25.f, w - 3}) {
                    f->ptr(PointerAction::Down, {from(x), y});
                    f->ptr(PointerAction::Up, {from(x), y});
                }
                CHECK(pressed == std::vector<std::string>{"marks3", "line-numbers3", "folding3"});
                const auto tip = f->te.tooltipAt({from(10), y});
                REQUIRE(tip);
                CHECK(tip->text == "a dot");
                // The tooltips of a word and of a line's end.
                const auto word = f->te.tooltipAt(rectOf(*f, 0, Twins::at(*f, 0, 7).column).center());
                REQUIRE(word);
                CHECK(word->text == "a wave");
                const Rect whole = rectOf(*f, 3, 0);
                const float end = f == &t.a ? tb.x + 3 * kCell + 2 : tb.x + tb.w - 3 * kCell - 2;
                const auto past = f->te.tooltipAt({end, whole.center().y});
                REQUIRE(past);
                CHECK(past->text == "the end");
                c.disconnect();
            }
        }
}

TEST_CASE("TextEdit mirror: a folded line's arrow points to the text") {
    // The mark is a triangle: the two layouts' are reflected.
    Twins t(kProse, 0);
    constexpr wb::Color arrow{77, 177, 77, 255};
    t.both([&](Fix& f) {
        auto th = std::make_shared<wb::Theme>(f.te.theme());
        th->rule({"TextEdit", "", {}, "fold-marker"}, {.foreground = arrow});
        f.ctx.setTheme(th);
        f.te.setFoldRegions({{0, 2}});
        f.te.fold(0);
    });
    const auto points = [&](Fix& f, bool reflect) {
        std::vector<std::pair<long, long>> out;
        for (const wb::Vertex& v : f.ctx.paintWindow(f.win).vertices)
            if (v.color == arrow.packABGR())
                out.emplace_back(std::lround((reflect ? t.width() - v.pos.x : v.pos.x) * 4), std::lround(v.pos.y * 4));
        std::ranges::sort(out);
        return out;
    };
    const auto x = points(t.a, false), y = points(t.b, true);
    CHECK(x.size() > 4);
    REQUIRE(x.size() == y.size());
    for (std::size_t i = 0; i < x.size(); ++i) {
        CHECK(std::abs(x[i].first - y[i].first) <= 1);
        CHECK(std::abs(x[i].second - y[i].second) <= 1);
    }
}

namespace {

// How far a row's text, from the character `from` to the character before `to`, is from the edge where the rows
// start.
float gapAtEdge(const Fix& f, std::size_t line, std::size_t from, std::size_t to) {
    const Rect a = rectOf(f, line, Twins::at(f, line, from).column), b = rectOf(f, line, Twins::at(f, line, to - 1).column);
    const Rect box = in(f).textBox();
    return f.ctx.layoutDirection() == kRtl ? box.x + box.w - std::max(a.x + a.w, b.x + b.w) : std::min(a.x, b.x) - box.x;
}

// The input method's place of the caret, from the edge where the rows start to its near side.
float caretFromEdge(const Fix& f) {
    const auto a = f.te.textInputArea();
    REQUIRE(a);
    return f.ctx.layoutDirection() == kRtl ? a->rect.w - a->cursorX - 1 : a->cursorX;
}

}  // namespace

TEST_CASE("TextEdit mirror: the blanks at a wrapped row's end hang, whether they fit or not") {
    for (const LayoutDirection d : {kLtr, kRtl})
        for (const int cells : {9, 10, 12}) {
            CAPTURE(d == kRtl);
            CAPTURE(cells);
            const auto text = [&](std::string_view t) { return Twins::letters(t, d == kLtr); };  // against the layout
            Fix f(text("aaaa bbbb cccc dddd"), cells);
            turn(f, d);
            REQUIRE(f.line(0).rows == 2);
            CHECK(std::abs(gapAtEdge(f, 0, 0, 9)) < 0.1f);
            CHECK(std::abs(gapAtEdge(f, 0, 10, 19)) < 0.1f);
            // The caret after the blank, at the end of the earlier row, is inside.
            f.te.setSelection({Twins::at(f, 0, 5), Twins::at(f, 0, 5)});
            f.key(Key::End);
            f.key(d == kLtr ? Key::Left : Key::Right);
            CHECK(caretFromEdge(f) > -0.1f);
            // A click past the edge goes to the end of the text on that row, and one on the letter beside it goes to that letter.
            const Rect letter = rectOf(f, 0, Twins::at(f, 0, 8).column);
            CHECK(f.te.positionAt({letter.center().x + (d == kLtr ? 2.f : -2.f), letter.center().y}) == Twins::at(f, 0, 8));
            const float out = d == kLtr ? in(f).textBox().x - 7 : edge(f) + 7;
            CHECK(f.te.positionAt({out, letter.center().y}) == Twins::at(f, 0, 9));
            // The selection over the words and the blank fills the row up to the edge.
            f.te.setSelection({Twins::at(f, 0, 5), Twins::at(f, 0, 12)});
            f.ctx.update(0);
            Rect all{};
            for (const Rect& r : solids(f, kSel))
                if (r.y < letter.y + 1) all = all.w > 0 ? Rect{std::min(all.x, r.x), r.y, std::max(all.x + all.w, r.x + r.w) - std::min(all.x, r.x), r.h} : r;
            if (d == kLtr) CHECK(all.x <= in(f).textBox().x + 0.1f);
            else CHECK(all.x + all.w >= edge(f) - 0.1f);

            // On the line's last row a typed blank moves the caret, and the row with it.
            f.te.setText(bidiText(text("aaaa")));
            f.ctx.update(0);
            f.te.setSelection({Twins::at(f, 0, 4), Twins::at(f, 0, 4)});
            f.type(" ");
            CHECK(std::abs(gapAtEdge(f, 0, 0, 4) - kCell) < 0.1f);
            // It is not the last one any more, and then it is again.
            f.type(text("bbbbbbbbb"));
            REQUIRE(f.line(0).rows == 2);
            CHECK(std::abs(gapAtEdge(f, 0, 0, 4)) < 0.1f);
            for (int i = 0; i < 9; ++i) f.key(Key::Backspace);
            REQUIRE(f.line(0).rows == 1);
            CHECK(std::abs(gapAtEdge(f, 0, 0, 4) - kCell) < 0.1f);

            // Another width.
            f.te.setText(bidiText(text("aaaa bbbb cccc dddd")));
            f.te.layout().margin = {0, 0, static_cast<float>(cells - 5) * kCell - 2, 0};
            f.te.invalidateLayout();
            f.ctx.update(0);
            REQUIRE(f.line(0).rows == 4);
            for (std::size_t w = 0; w < 4; ++w) CHECK(std::abs(gapAtEdge(f, 0, 5 * w, 5 * w + 4)) < 0.1f);

            // Several blanks, and a tab.
            f.te.layout().margin = {};
            f.te.invalidateLayout();
            for (const char* blanks : {"  ", "\t", " \t "}) {
                CAPTURE(blanks);
                f.te.setText(bidiText(text("aaaa") + blanks + text("bbbbbbbb")));
                f.ctx.update(0);
                REQUIRE(f.line(0).rows == 2);
                CHECK(std::abs(gapAtEdge(f, 0, 0, 4)) < 0.1f);
            }
        }
}

namespace {

// Puts the letter spacing between the characters of a text of one direction.
class SpacedFont : public wb::MonoTestFont {
public:
    std::vector<CaretStop> caretStopsFor(std::string_view s, const wb::FontKey& font, float size, float scale,
                                         const wb::TextOptions& o) override {
        std::vector<CaretStop> out = MonoTestFont::caretStopsFor(s, font, size, scale, o);
        if (out.size() < 3) return out;
        const std::size_t gaps = out.size() - 2;
        for (std::size_t i = 0; i < out.size(); ++i) {
            const std::size_t n = std::min(i, gaps);
            const float by = o.letterSpacing * static_cast<float>(out.front().rtl ? gaps - n : n);
            out[i].x += by;
            out[i].before += by;
        }
        return out;
    }
};

}  // namespace

TEST_CASE("TextEdit mirror: a wrapped row's blanks hang with letter spacing between them and the text") {
    for (const LayoutDirection d : {kLtr, kRtl})
        for (const float spacing : {-1.f, 2.f}) {
            CAPTURE(d == kRtl);
            CAPTURE(spacing);
            Fix f(Twins::letters("aaaa bbbb cccc dddd", d == kLtr), 12);
            f.ctx.setFontProvider(std::make_unique<SpacedFont>());
            auto th = std::make_shared<wb::Theme>(f.te.theme());
            th->rule({"TextEdit"}, {.letterSpacing = spacing});
            f.ctx.setTheme(th);
            turn(f, d);
            f.te.layout().margin = {0, 0, 2 * kCell, 0};
            f.te.invalidateLayout();
            f.ctx.update(0);
            const auto& L = f.line(0);
            REQUIRE(L.rows > 1);
            for (std::uint32_t r = 0; r < L.rows; ++r) {
                CAPTURE(r);
                const std::size_t a = Impl::rowStartCol(L, r), b = Impl::rowEndCol(L, r);
                const std::string row = f.te.document().lineText(0).substr(a, b - a);
                const std::size_t letters = row.find_last_not_of(' ') + 1;
                // The box of the last letter, or of the first, without what the spacing adds to it.
                std::size_t last = a + letters - 1;
                while (last > a && (static_cast<unsigned char>(f.te.document().lineText(0)[last]) & 0xC0) == 0x80) --last;
                const Rect box = in(f).textBox(), at = rectOf(f, 0, last);
                const float gap = d == kRtl ? edge(f) - at.x - kCell : at.x + at.w - kCell - box.x;
                CHECK(std::abs(gap) < 0.1f);
            }
        }
}

TEST_CASE("TextEdit mirror: a row that ends in a mark without width and no blank hangs nothing") {
    for (const LayoutDirection d : {kLtr, kRtl})
        for (const float spacing : {-1.f, 0.f, 2.f}) {
            CAPTURE(d == kRtl);
            CAPTURE(spacing);
            const std::string mark = d == kLtr ? "\xE2\x80\x8F" : "\xE2\x80\x8E";
            // A word too long for a row, with a mark after each letter: each row ends in one.
            std::string word;
            for (int i = 0; i < 25; ++i) word += bidiText(Twins::letters("a", d == kLtr)) + mark;
            Fix f("", 9);
            f.ctx.setFontProvider(std::make_unique<SpacedFont>());
            auto th = std::make_shared<wb::Theme>(f.te.theme());
            th->rule({"TextEdit"}, {.letterSpacing = spacing});
            f.ctx.setTheme(th);
            turn(f, d);
            f.te.setText(word);
            f.ctx.update(0);
            const auto& L = f.line(0);
            REQUIRE(L.rows > 2);
            for (std::uint32_t r = 0; r < L.rows; ++r) {
                CAPTURE(r);
                const std::size_t b = Impl::rowEndCol(L, r);
                REQUIRE(word.substr(0, b).ends_with(mark));
                CHECK(Impl::rowHang(L, r, d == kRtl) == 0);
                // The last letter is at the edge, inside the box.
                std::size_t last = b - mark.size() - 1;
                while ((static_cast<unsigned char>(word[last]) & 0xC0) == 0x80) --last;
                const Rect at = rectOf(f, 0, last);
                CHECK(std::abs(d == kRtl ? edge(f) - at.x - at.w : at.x - in(f).textBox().x) < 0.1f);
            }
        }
}

TEST_CASE("TextEdit mirror: a wrapped row of blanks only has its caret at the edge") {
    for (const LayoutDirection d : {kLtr, kRtl}) {
        CAPTURE(d == kRtl);
        Fix f("            " + Twins::letters("bbbbbbbb", d == kLtr), 10);
        constexpr wb::Color kCaretInk{0, 200, 90, 255};
        auto th = std::make_shared<wb::Theme>(f.ctx.theme());
        th->rule({"TextEdit"}, {.foreground = kCaretInk});
        f.ctx.setTheme(th);
        turn(f, d);
        REQUIRE(f.line(0).rows == 2);
        for (const std::size_t col : {0u, 5u, 11u}) {
            CAPTURE(col);
            f.te.setSelection({{0, col}, {0, col}});
            f.ctx.update(0);
            CHECK(std::abs(caretFromEdge(f)) < 0.1f);
            const auto drawn = solids(f, kCaretInk);
            REQUIRE(drawn.size() == 1);
            const float from = d == kRtl ? edge(f) - drawn[0].x - drawn[0].w : drawn[0].x - in(f).textBox().x;
            CHECK(from > -0.01f);
            CHECK(from < 1);
        }
        CHECK(std::abs(gapAtEdge(f, 0, 12, 20)) < 0.1f);
    }
}

TEST_CASE("TextEdit mirror: rows keep hanging their blanks through random edits and widths") {
    std::mt19937 rng(21);
    for (const LayoutDirection d : {kLtr, kRtl}) {
        Fix f("", 12), fresh("", 12);
        turn(f, d);
        turn(fresh, d);
        f.te.setText(bidiText(Twins::letters("aaaa bbbb", d == kLtr)));
        std::size_t hung = 0;
        for (int i = 0; i < 600; ++i) {
            CAPTURE(d == kRtl);
            CAPTURE(i);
            const std::size_t n = f.te.document().lineLength(0) / (d == kLtr ? 2 : 1);  // about as many characters
            if (rng() % 12 == 0) {
                const wb::Insets m{0, 0, static_cast<float>(rng() % 6) * kCell, 0};
                f.te.layout().margin = m;
                fresh.te.layout().margin = m;
                f.te.invalidateLayout();
                fresh.te.invalidateLayout();
            }
            const std::size_t at = n > 0 ? rng() % (n + 1) : 0;
            const TextPosition a = f.te.document().clamp({0, at * (d == kLtr ? 2 : 1)});
            const TextPosition b = f.te.document().clamp({0, a.column + (rng() % 3 == 0 || n > 60 ? rng() % 9 : 0)});
            constexpr std::array<std::string_view, 6> kTyped{"", " ", "  ", "a", "aaaa ", "\t"};
            f.te.applyEdits(std::vector<wb::TextReplace>{{{a, b}, bidiText(Twins::letters(kTyped[rng() % kTyped.size()], d == kLtr))}});
            f.ctx.update(0);
            fresh.te.setText(f.te.text());
            fresh.ctx.update(0);
            const auto &got = f.line(0), &want = fresh.line(0);
            CAPTURE(f.te.text());
            REQUIRE(got.rows == want.rows);
            for (std::uint32_t r = 0; r < got.rows; ++r) {
                const bool right = d == kRtl;
                REQUIRE(std::abs(Impl::rowHang(got, r, right) - Impl::rowHang(want, r, right)) < 0.01f);
                REQUIRE(std::abs(in(f).rowX(got, r) - in(fresh).rowX(want, r)) < 0.01f);
                if (Impl::rowHang(got, r, right) > 0) ++hung;
            }
        }
        CHECK(hung > 300);
    }
}

TEST_CASE("TextEdit mirror: a wrapped row that reads from the edge keeps its place") {
    for (const LayoutDirection d : {kLtr, kRtl}) {
        CAPTURE(d == kRtl);
        Fix f(Twins::letters("aaaa bbbb cccc dddd", d == kRtl), 12);
        turn(f, d);
        REQUIRE(f.line(0).rows == 2);
        for (std::size_t n = 0; n < 10; ++n) {
            const Rect r = rectOf(f, 0, Twins::at(f, 0, n).column);
            const float x = static_cast<float>(n) * kCell;
            CHECK(std::abs((d == kLtr ? r.x - in(f).textBox().x : edge(f) - r.x - r.w) - x) < 0.1f);
        }
    }
}

TEST_CASE("TextEdit mirror: a touch handle after a wrapped row's blank stands at the edge") {
    for (const LayoutDirection d : {kLtr, kRtl}) {
        CAPTURE(d == kRtl);
        Fix f(Twins::letters("aaaa bbbb cccc dddd", d == kLtr), 10);
        turn(f, d);
        const auto& impl = in(f);
        const Rect r = const_cast<Impl&>(impl).caretLine(Twins::at(f, 0, 10), wb::detail::kRowEnd);
        CHECK(r.y == Approx(rectOf(f, 0, 0).y));
        CHECK(std::abs(r.x - (d == kLtr ? impl.textBox().x : edge(f))) < 0.1f);
    }
}

TEST_CASE("TextEdit mirror: a column selection is a rectangle over rows of different widths") {
    Fix f("abcdefghij\nab\nABCDEFGH\nabcdef");
    turn(f, kRtl);
    const wb::Modifiers m{.shift = true, .alt = true};
    const auto at = [&](float cells, int row) { return Vec2{edge(f) - cells * kCell, kY + kLine * (static_cast<float>(row) + 0.5f)}; };
    f.ptr(PointerAction::Down, at(1.1f, 0), m);
    f.ptr(PointerAction::Move, at(4.1f, 3), m);
    f.ptr(PointerAction::Up, at(4.1f, 3), m);
    const auto rects = solids(f, kSel);
    REQUIRE(rects.size() == 4);
    for (const std::size_t i : {0u, 2u, 3u}) {
        CHECK(std::abs(rects[i].x - (edge(f) - 4 * kCell)) < 0.5f);
        CHECK(std::abs(rects[i].w - 3 * kCell) < 0.5f);
    }
    CHECK(std::abs(rects[1].w - kCell) < 0.5f);  // the short row's part of it
    // Down and up again keeps the place on the screen.
    f.te.setSelection({{0, 7}, {0, 7}});
    const float x = f.caretX();
    f.key(Key::Down);
    f.key(Key::Down);
    CHECK(std::abs(f.caretX() - x) < 1);
    f.key(Key::Down);
    CHECK(std::abs(f.caretX() - x) < 1);
}

TEST_CASE("TextEdit mirror: places across hold on wrapped rows whose blanks hang") {
    for (const LayoutDirection d : {kLtr, kRtl}) {
        CAPTURE(d == kRtl);
        Fix f(Twins::letters("aaaa   bbbb cccc dddd", d == kLtr), 10);
        turn(f, d);
        REQUIRE(f.line(0).rows == 3);
        // Down and up again.
        f.te.setSelection({Twins::at(f, 0, 2), Twins::at(f, 0, 2)});
        const float x = f.caretX();
        for (const Key k : {Key::Down, Key::Down, Key::Up, Key::Up}) {
            f.key(k);
            CHECK(std::abs(f.caretX() - x) < 1);
        }
        CHECK(f.te.caret() == Twins::at(f, 0, 2));
        // A caret added on the row below.
        const wb::Modifiers m{.shift = true, .alt = true};
        f.key(Key::Down, m);
        REQUIRE(f.te.selections().size() == 2);
        CHECK(std::abs(f.caretX() - x) < 1);
        // A column selection.
        const auto at = [&](float cells, int row) {
            return Vec2{d == kRtl ? edge(f) - cells * kCell : in(f).textBox().x + cells * kCell, kY + kLine * (static_cast<float>(row) + 0.5f)};
        };
        f.ptr(PointerAction::Down, at(1.1f, 0), m);
        f.ptr(PointerAction::Move, at(3.1f, 1), m);
        f.ptr(PointerAction::Up, at(3.1f, 1), m);
        const auto rects = solids(f, kSel);
        REQUIRE(rects.size() == 2);
        for (const Rect& r : rects) {
            CHECK(std::abs(r.x - at(d == kRtl ? 3.f : 1.f, 0).x) < 0.5f);
            CHECK(std::abs(r.w - 2 * kCell) < 0.5f);
        }
    }
}

TEST_CASE("TextEdit mirror: a caret where the rows start is whole at every scale") {
    for (const float scale : {1.f, 1.25f, 1.5f, 2.f, 3.f})
        for (const float width : {300.f, 301.f, 333.f}) {
            CAPTURE(scale);
            CAPTURE(width);
            wb::Context ctx;
            auto& win = ctx.createWindow({.size{width, 200}});
            ctx.setUserScale(scale);
            ctx.setLayoutDirection(kRtl);
            auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
            th->rule({"TextEdit"}, {.foreground = kInk});
            ctx.setTheme(th);
            auto& te = win.root().add<wb::TextEdit>();
            for (const std::string& text : {std::string(), bidiText("SHALOM"), std::string("some english")}) {
                te.setText(text);
                te.focus();
                te.setSelection(text == "some english" ? TextSelection{{0, 12}, {0, 12}} : TextSelection{});
                ctx.update(0);
                const Rect box = wb::TestAccess::textEdit(te).textBox();
                const float limit = (box.x + box.w) * scale;
                int carets = 0;
                const wb::DrawList& dl = ctx.paintWindow(win);
                for (const auto& cmd : dl.commands) {
                    if (cmd.effect != wb::Effect::Solid || cmd.indexCount < 6) continue;
                    for (std::uint32_t i = 0; i + 5 < cmd.indexCount; i += 6) {
                        float lo = 1e9f, hi = -1e9f;
                        bool ink = true;
                        for (std::uint32_t k = 0; k < 6; ++k) {
                            const wb::Vertex& v = dl.vertices[dl.indices[cmd.indexOffset + i + k]];
                            lo = std::min(lo, v.pos.x), hi = std::max(hi, v.pos.x);
                            ink = ink && v.color == kInk.packABGR();
                        }
                        if (!ink) continue;
                        ++carets;
                        CHECK(hi - lo == Approx(std::max(1.f, std::round(scale))));
                        CHECK(hi <= limit + 0.02f);
                        CHECK(hi > limit - 1.1f);
                        CHECK(std::abs(lo - std::round(lo)) < 0.01f);
                    }
                }
                CHECK(carets == 1);
                const auto area = te.textInputArea();
                REQUIRE(area);
                CHECK(area->cursorX == Approx(area->rect.w - 1));
            }
        }
}

TEST_CASE("TextEdit mirror: a placeholder stands at the right and shows its start when cut") {
    for (const LayoutDirection d : {kLtr, kRtl}) {
        CAPTURE(d == kRtl);
        Fix f;
        auto th = std::make_shared<wb::Theme>(f.te.theme());
        th->rule({"TextEdit", "", {}, "placeholder"}, {.foreground = kInk});
        th->rule({"TextEdit"}, {.foreground = kMark});
        f.ctx.setTheme(th);
        turn(f, d);
        const auto shown = [&](std::string_view s) {
            f.te.setPlaceholder(bidiText(s));
            f.ctx.update(0);
            const auto r = hull(f, kInk);
            REQUIRE(r);
            return *r;
        };
        const Rect box = in(f).textBox();
        for (const char* s : {"a hint", "HINT"}) {
            const Rect r = shown(s);
            if (d == kRtl) CHECK(std::abs(r.x + r.w - edge(f)) < 1);
            else CHECK(std::abs(r.x - box.x) < 1);
        }
        CHECK(std::abs(shown(std::string(90, 'a')).x - box.x) < 1);
        const Rect hebrew = shown(std::string(90, 'A'));
        CHECK(std::abs(hebrew.x + hebrew.w - edge(f)) < 1);
    }
}

TEST_CASE("TextEdit mirror: a press beside a selected row is not on it") {
    Fix f("some words\nmore");
    turn(f, kRtl);
    f.te.setSelection({{0, 0}, {0, 10}});
    f.ctx.update(0);
    // Left of the row: a caret at once, not a drag of the text that a release would end.
    f.ptr(PointerAction::Down, {in(f).textBox().x + 20, kY + 8});
    CHECK(f.te.selections()[0].empty());
    CHECK(f.te.caret() == TextPosition{0, 0});
    f.ptr(PointerAction::Up, {in(f).textBox().x + 20, kY + 8});
    // On the outer half of its last letter it is, up to the edge.
    f.te.setSelection({{0, 0}, {0, 10}});
    f.ctx.update(1);
    f.ptr(PointerAction::Down, {edge(f) - 0.4f, kY + 8});
    CHECK_FALSE(f.te.selections()[0].empty());
    f.ptr(PointerAction::Up, {edge(f) - 0.4f, kY + 8});
    CHECK(f.te.caret() == TextPosition{0, 10});
}

TEST_CASE("TextEdit mirror: arrows go through an empty line the way the text reads") {
    Fix f("AB\n\nCD");
    turn(f, kRtl);
    f.te.setSelection({{0, 4}, {0, 4}});
    f.key(Key::Left);
    CHECK(f.te.caret() == TextPosition{1, 0});
    f.key(Key::Left);
    CHECK(f.te.caret() == TextPosition{2, 0});
    f.key(Key::Right);
    CHECK(f.te.caret() == TextPosition{1, 0});
    f.key(Key::Right);
    CHECK(f.te.caret() == TextPosition{0, 4});
    // And they collapse a selection that ends in one to the end they point to.
    f.te.setSelection({{0, 0}, {1, 0}});
    f.key(Key::Left);
    CHECK(f.te.caret() == TextPosition{1, 0});
    f.te.setSelection({{0, 0}, {1, 0}});
    f.key(Key::Right);
    CHECK(f.te.caret() == TextPosition{0, 0});
}

TEST_CASE("TextEdit mirror: a mark at the end of a long line shows with the row's left end") {
    Fix f(std::string(200, 'a') + "\nx");
    turn(f, kRtl);
    const auto layer = f.te.decorationLayer("d");
    f.te.setDecorations(layer, {{{{0, 200}, {0, 200}}, "mark", DecorationKind::Highlight, {}}});
    f.te.setScrollOffset({1e6f, 0});
    f.ctx.update(0);
    const Rect first = rectOf(f, 0, 0);
    REQUIRE(first.x >= in(f).textBox().x);
    const auto marks = solids(f, kMark);
    REQUIRE(marks.size() == 1);
    CHECK(std::abs(marks[0].x + marks[0].w - first.x) < 0.5f);
}

TEST_CASE("TextEdit mirror: a wave goes with its word when the row grows") {
    Fix f("some words AB");  // (a mixed line keeps the peaks at places of its row)
    auto th = std::make_shared<wb::Theme>(f.te.theme());
    th->rule({"TextDecoration", "wave", {}, ""}, {.foreground = kWave});
    f.ctx.setTheme(th);
    turn(f, kRtl);
    const auto layer = f.te.decorationLayer("d");
    f.te.setDecorations(layer, {{{{0, 1}, {0, 4}}, "wave", DecorationKind::Squiggle, {}}});
    const auto shape = [&] {
        f.ctx.update(0);
        const float x = rectOf(f, 0, 1).x;
        std::vector<long> out;
        for (const wb::Vertex& v : f.ctx.paintWindow(f.win).vertices)
            if (v.color == kWave.packABGR()) out.push_back(std::lround((v.pos.x - x) * 16));
        return out;
    };
    const auto before = shape();
    CHECK(before.size() > 8);
    f.te.setSelection({{0, 15}, {0, 15}});
    f.type("a");
    const auto after = shape();
    REQUIRE(after.size() == before.size());
    for (std::size_t i = 0; i < before.size(); ++i) CHECK(std::abs(after[i] - before[i]) <= 1);
}

// --- what is put in is in view ---

namespace {

// Whether the characters [from, to) of a line are in the text box.
bool inView(const Fix& f, std::size_t from, std::size_t to, std::size_t line = 0) {
    const Rect box = in(f).textBox();
    for (std::size_t i = from; i < to; ++i) {
        const auto r = f.te.rectAt(Twins::at(f, line, i));
        if (!r || r->x < box.x - 0.5f || r->x + r->w > box.x + box.w + 0.5f) return false;
    }
    return true;
}

}  // namespace

TEST_CASE("TextEdit mirror: what is typed, pasted or composed in a long line is in view") {
    for (const LayoutDirection d : {kLtr, kRtl})
        for (const char base : {'a', 'A'})
            for (const char put : {'x', 'X'})
                for (const int where : {0, 1, 2, 3}) {
                    CAPTURE(d == kRtl);
                    CAPTURE(base);
                    CAPTURE(put);
                    CAPTURE(where);
                    Fix f(std::string(200, base));
                    turn(f, d);
                    const std::size_t n = where == 0 ? 0 : where == 1 ? 200 : where == 2 ? 100 : 130;
                    f.te.setSelection({Twins::at(f, 0, n), Twins::at(f, 0, n)});
                    f.key(Key::Left);  // brings the caret into view, from either side
                    f.key(Key::Right);
                    f.te.setSelection({Twins::at(f, 0, n), Twins::at(f, 0, n)});
                    for (std::size_t k = 1; k <= 5; ++k) {
                        f.type(std::string(1, put));
                        CAPTURE(k);
                        CHECK(inView(f, n + k - 1, n + k));
                        CHECK(caretInView(f));
                    }
                    CHECK(inView(f, n, n + 5));
                    f.platform.clipboard = bidiText(std::string(12, put));
                    f.key(Key::V, ctrl());
                    CHECK(inView(f, n + 5, n + 17));
                    CHECK(caretInView(f));
                    // Longer than the box: the letters beside the caret.
                    f.platform.clipboard = bidiText(std::string(90, put));
                    f.key(Key::V, ctrl());
                    CHECK(inView(f, n + 106, n + 107));
                    CHECK(caretInView(f));
                    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{bidiText(std::string(6, put)), -1, 0});
                    f.ctx.update(0);
                    const auto& c = *in(f).composeLine;
                    const std::size_t a = f.te.caret().column, b = a + in(f).preedit.size();
                    const Rect box = in(f).textBox();
                    for (const std::size_t col : {a, b}) {
                        const std::uint8_t side = col == b ? wb::detail::kAfter : wb::detail::kBefore;
                        const float x = in(f).rowX(c, 0) + Impl::xOf(c, col, side);
                        CHECK(x > box.x - 0.5f);
                        CHECK(x < edge(f) + 0.5f);
                    }
                }
}

TEST_CASE("TextEdit mirror: a word dragged into another long line is in view, with the caret") {
    for (const LayoutDirection d : {kLtr, kRtl})
        for (const char base : {'a', 'A'})
            for (const char put : {'x', 'X'})
                for (const bool down : {false, true})  // to the line after it, or before it
                for (const int to : {-1, 0, 1}) {  // the left edge of the box, near the word, the right edge
                    CAPTURE(d == kRtl);
                    CAPTURE(base);
                    CAPTURE(put);
                    CAPTURE(to);
                    CAPTURE(down);
                    const std::string with = std::string(100, base) + std::string(5, put) + std::string(100, base);
                    const std::string without(200, base);
                    Fix f(down ? with + "\n" + without : without + "\n" + with);
                    turn(f, d);
                    const std::size_t line = down ? 0 : 1, other = 1 - line;
                    f.te.revealPosition(Twins::at(f, line, 102), wb::RevealAlign::Center);
                    f.te.setSelection({Twins::at(f, line, 100), Twins::at(f, line, 105)});
                    f.ctx.update(1);
                    const Rect box = in(f).textBox();
                    const auto from = f.te.rectAt(Twins::at(f, line, 102)), into = f.te.rectAt(Twins::at(f, other, 102));
                    REQUIRE(from);
                    REQUIRE(into);
                    REQUIRE(box.contains(from->center()));
                    const float y = into->center().y;
                    const float x = to == 0 ? from->center().x + 60 : to < 0 ? box.x + 1 : box.x + box.w - 1;
                    f.ptr(PointerAction::Down, from->center());
                    f.ptr(PointerAction::Move, {from->center().x + 12, from->center().y});
                    f.ptr(PointerAction::Move, {x, y});
                    f.ptr(PointerAction::Up, {x, y});
                    f.ctx.update(0);
                    REQUIRE(f.te.caret().line == other);
                    const std::size_t n = Twins::charAt(f, f.te.caret()).second;
                    // One that reads as the line does goes in at the letter's edge nearest to the drop, which can
                    // be outside.
                    CHECK(inView(f, n - ((base == 'a') == (put == 'x') ? 4 : 5), n, other));
                    CHECK(caretInView(f));
                }
}

TEST_CASE("TextEdit mirror: what a plug-in puts in at the caret is in view") {
    for (const LayoutDirection d : {kLtr, kRtl})
        for (const char base : {'a', 'A'}) {
            CAPTURE(d == kRtl);
            CAPTURE(base);
            Fix f(std::string(200, base));
            turn(f, d);
            const TextPosition p = Twins::at(f, 0, 100);
            f.te.setSelection({p, p});
            f.key(Key::Left);
            f.key(Key::Right);
            for (int i = 0; i < 3; ++i) {
                const std::size_t n = Twins::charAt(f, f.te.caret()).second;
                const std::string put = bidiText(std::string(25, base == 'a' ? 'X' : 'x'));
                const TextPosition from = f.te.caret(), to{0, from.column + put.size()};
                f.te.runAsInputEvent([&] { f.te.applyEdits({{{from, from}, put}}, {{to, to}}); });
                f.ctx.update(0);
                CHECK(Twins::charAt(f, f.te.caret()).second == n + 25);
                CHECK(inView(f, n, n + 25));
                CHECK(caretInView(f));
            }
        }
}

TEST_CASE("TextEdit mirror: a resize and a scroll keep the place") {
    const auto narrow = [](Fix& f, float by) {
        f.te.layout().margin = {0, 0, by, 0};
        f.te.invalidateLayout();
        f.ctx.update(0);
    };
    SUBCASE("the paragraph's start") {
        for (const LayoutDirection d : {kLtr, kRtl})
            for (const char base : {'a', 'A'})
                for (const std::size_t from : {0u, 60u}) {
                    CAPTURE(d == kRtl);
                    CAPTURE(base);
                    CAPTURE(from);
                    Fix f(std::string(200, base));
                    turn(f, d);
                    f.te.setSelection({Twins::at(f, 0, from + 20), Twins::at(f, 0, from + 20)});
                    f.key(Key::Home);
                    f.key(base == 'a' ? Key::Right : Key::Left);
                    if (from > 0) {
                        // The start is out of view, on the side it is read from.
                        for (std::size_t i = 0; i < 80; ++i) f.key(base == 'a' ? Key::Right : Key::Left);
                    }
                    const auto start = [&] {  // from the side it is read from
                        const Rect r = rectOf(f, 0, 0), box = in(f).textBox();
                        return base == 'a' ? r.x - box.x : box.x + box.w - r.x - r.w;
                    };
                    const float before = start();
                    CHECK((before < -kCell) == (from > 0));
                    for (const float by : {40.f, 100.f, 230.f, 100.f, 0.f}) {
                        CAPTURE(by);
                        narrow(f, by);
                        CHECK(std::abs(start() - before) <= 1.05f);
                    }
                }
    }
    SUBCASE("short lines stay when a long one is there") {
        for (const LayoutDirection d : {kLtr, kRtl}) {
            const std::string line = d == kLtr ? "AB" : "ab";
            Fix f(line + "\n" + std::string(200, 'a'));
            turn(f, d);
            f.te.setSelection({});
            narrow(f, 100);
            CHECK(f.te.scrollOffset().x == 0);
        }
    }
    SUBCASE("the first row and the offset") {
        std::string s;
        for (int i = 0; i < 60; ++i) s += "line " + std::to_string(i) + " of words that wrap when it gets narrow\n";
        Fix f(s, 30);
        turn(f, kRtl);
        f.te.setScrollOffset({0, 700});
        f.ctx.update(1);
        f.ctx.update(1);
        const std::size_t line = f.te.positionAt({edge(f) - 2, kY + 1}).line + 1;
        const float y = rectOf(f, line, 0).y;
        narrow(f, 60);
        // The rows above it take more room now: the line at the top is the one that stays.
        CHECK(f.te.positionAt({edge(f) - 2, kY + 1}).line + 1 == line);
        CHECK(rectOf(f, line, 0).y >= y);
        // Not wrapped: the same distance from the right edge.
        f.te.setWrapMode(wb::WrapMode::Off);
        narrow(f, 0);
        f.te.setScrollOffset({55, f.te.scrollOffset().y});
        f.ctx.update(0);
        const float x = edge(f) - rectOf(f, line, 3).x;
        narrow(f, 90);
        CHECK(f.te.scrollOffset().x == 55);
        CHECK(std::abs(edge(f) - rectOf(f, line, 3).x - x) < 0.5f);
    }
}

TEST_CASE("TextEdit mirror: switching while editing") {
    Fix f("some words here\n" + std::string(150, 'a') + "\nSHALOM");
    f.te.setSelection({{0, 5}, {0, 10}});
    f.type("w");
    f.te.setSelection({{0, 2}, {0, 6}});
    const auto before = f.te.selections();
    const std::string text = f.te.text();
    f.te.openFind(true);
    f.ctx.update(0);
    REQUIRE(in(f).find.bar);
    const wb::TextFindBar& bar = *in(f).find.bar;
    const Rect ltr = bar.bounds(), view = f.te.bounds();
    CHECK(ltr.x + ltr.w > view.x + view.w - 20);
    turn(f, kRtl);
    CHECK(f.te.selections() == before);
    CHECK(f.te.text() == text);
    CHECK(bar.visible());
    CHECK(bar.bounds().x == Approx(2 * view.x + view.w - ltr.x - ltr.w));
    CHECK(bar.findField().bounds().x > bar.status().bounds().x);
    f.te.closeFind();
    f.te.focus();
    f.ctx.update(0);
    // A composition goes on.
    f.te.setSelection({{0, 4}, {0, 4}});
    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{"compose", -1, 0});
    f.ctx.update(0);
    for (const LayoutDirection d : {kLtr, kRtl}) {
        turn(f, d);
        CHECK(in(f).preedit == "compose");
        const auto area = f.te.textInputArea();
        REQUIRE(area);
        const float row = 7 + static_cast<float>(f.te.document().lineLength(0));
        const float x = (d == kRtl ? edge(f) - row * kCell : in(f).textBox().x) + 11 * kCell;
        CHECK(std::abs(area->rect.x + area->cursorX - x) < 1);
    }
    f.type("compose");
    CHECK(f.te.document().lineText(0).substr(4, 7) == "compose");
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == text);
    f.key(Key::Z, ctrl());
    CHECK(f.te.document().lineText(0) == "some words here");
    // The caret of a long line stays in view, and Up and Down go by where it is now.
    f.te.setSelection({{1, 140}, {1, 140}});
    f.key(Key::Right);
    REQUIRE(caretInView(f));
    for (const LayoutDirection d : {kLtr, kRtl, kLtr}) {
        turn(f, d);
        CHECK(caretInView(f));
    }
    // Down goes by where the caret is now, not by where it was before the turn.
    f.te.setText("abcdef\nabcdef\nabcdefghijkl");
    turn(f, kLtr);
    f.te.setSelection({{0, 2}, {0, 2}});
    f.key(Key::Down);
    turn(f, kRtl);
    f.key(Key::Down);
    CHECK(f.te.caret() == TextPosition{2, 8});
    // A column selection goes on from the letter it began at.
    for (const LayoutDirection d : {kRtl, kLtr}) {
        CAPTURE(d == kRtl);
        f.te.setText("abcdefghij\nabcdefghij\nabcdef");
        turn(f, d == kRtl ? kLtr : kRtl);
        const wb::Modifiers m{.shift = true, .alt = true};
        const Rect a = rectOf(f, 0, 1);
        f.ptr(PointerAction::Down, {a.x + 1, a.center().y}, m);
        turn(f, d);
        const Rect b = rectOf(f, 1, 4);
        f.ptr(PointerAction::Move, {b.x + 1, b.center().y}, m);
        REQUIRE(f.te.selections().size() == 2);
        CHECK(f.te.selections()[0] == TextSelection{{0, 1}, {0, 4}});
        CHECK(f.te.selections()[1] == TextSelection{{1, 1}, {1, 4}});
        f.ptr(PointerAction::Up, {b.x + 1, b.center().y}, m);
    }
}

TEST_CASE("TextEdit mirror: a popup at a place follows it when the row grows") {
    Fix f("some words");
    turn(f, kRtl);
    auto& popup = f.win.overlay().add<wb::Popup>();
    popup.add<wb::Label>("here");
    REQUIRE(f.te.openPopupAt(popup, {0, 5}));
    f.ctx.update(0);
    const float x = popup.bounds().x;
    f.te.setSelection({{0, 10}, {0, 10}});
    f.type("abc");
    CHECK(popup.bounds().x == Approx(x - 3 * kCell).epsilon(0.01));
}

namespace {

// A plug-in that knows nothing of directions: it keeps what the hooks and the editor tell it.
struct Watcher : wb::TextEditPlugin {
    std::optional<TextPosition> pressed;
    bool pointerDown(wb::TextEdit& e, const wb::PointerEvent& p, TextPosition at) override {
        pressed = at;
        const auto r = e.rectAt(at);
        inside = r && p.pos.x >= r->x - 1 && p.pos.x <= r->x + r->w + 1 && p.pos.y >= r->y && p.pos.y < r->y + r->h;
        return true;
    }
    bool inside = false;
};

}  // namespace

TEST_CASE("TextEdit mirror: a plug-in's places are where the text is") {
    Fix f("some words\nSHALOM OLAM");
    turn(f, kRtl);
    const auto w = std::make_shared<Watcher>();
    f.te.addPlugin(w);
    for (const std::size_t line : {0u, 1u})
        for (std::size_t n = 1; n < 9; ++n) {
            const TextPosition at = Twins::at(f, line, n);
            const Rect r = rectOf(f, line, at.column);
            f.ptr(PointerAction::Down, {r.x + r.w * (line == 0 ? 0.3f : 0.7f), r.center().y});
            f.ptr(PointerAction::Up, r.center());
            REQUIRE(w->pressed);
            CHECK(*w->pressed == at);
            CHECK(w->inside);
        }
    // The place a hover reports.
    std::optional<std::pair<TextPosition, Rect>> rested;
    f.te.hoverRested.connect([&](TextPosition p, Rect r) { rested = {p, r}; });
    const Rect r = rectOf(f, 0, 7);
    f.ptr(PointerAction::Move, r.center());
    f.ctx.update(wb::TextEdit::kHoverSeconds + 0.1);
    f.ctx.update(0);
    REQUIRE(rested);
    CHECK(rested->first == TextPosition{0, 7});
    CHECK(rested->second.x == Approx(r.x));
}

TEST_CASE("TextEdit mirror: touch handles stand at the selection's ends") {
    Fix f("some words here and as many as it takes to be long");
    turn(f, kRtl);
    const Rect word = rectOf(f, 0, 6);
    const wb::PointerEvent down{PointerAction::Down, PointerType::Touch, word.center(), 0, 1};
    f.ctx.queueEvent(f.win.id(), down);
    f.ctx.update(0);
    f.ctx.update(1);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Touch, word.center(), 0, 1});
    f.ctx.update(0);
    REQUIRE(f.te.selections()[0].range() == TextRange{{0, 5}, {0, 10}});
    std::vector<float> tips;
    for (const auto& c : f.win.overlay().children())
        if (auto* h = dynamic_cast<wb::detail::SelectionHandle*>(c.get()); h && h->isOpen()) tips.push_back(h->bounds().center().x);
    // The bar over it, in the middle.
    const float middle = (rectOf(f, 0, 5).x + rectOf(f, 0, 10).x) / 2;
    int bars = 0;
    for (const auto& c : f.win.overlay().children())
        if (auto* bar = dynamic_cast<wb::detail::EditBar*>(c.get()); bar && bar->isOpen()) {
            ++bars;
            const float half = bar->bounds().w / 2, room = f.win.size().w - half;
            CHECK(std::abs(bar->bounds().center().x - std::clamp(middle, half, room)) < 12);
        }
    CHECK(bars == 1);
    REQUIRE(tips.size() == 2);
    std::ranges::sort(tips);
    CHECK(std::abs(tips[0] - rectOf(f, 0, 5).x) < 16);
    CHECK(std::abs(tips[1] - rectOf(f, 0, 10).x) < 16);
}

TEST_CASE("TextEdit mirror: the touch bar is over all of a word of two directions") {
    Fix f("some abcdABCD here and as many words as it");
    turn(f, kRtl);
    const Rect letter = rectOf(f, 0, 6);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Touch, letter.center(), 0, 1});
    f.ctx.update(0);
    f.ctx.update(1);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Touch, letter.center(), 0, 1});
    f.ctx.update(0);
    REQUIRE(f.te.selections()[0].range() == TextRange{{0, 5}, {0, 17}});
    const float middle = rectOf(f, 0, 5).x + 4 * kCell;
    int bars = 0;
    for (const auto& c : f.win.overlay().children())
        if (auto* bar = dynamic_cast<wb::detail::EditBar*>(c.get()); bar && bar->isOpen()) {
            ++bars;
            CHECK(std::abs(bar->bounds().center().x - middle) < 2);
        }
    CHECK(bars == 1);
}

TEST_CASE("TextEdit mirror: the touch bar over several rows is reflected") {
    Twins t(kProse, 0);
    std::array<float, 2> centres{};
    for (Fix* f : {&t.a, &t.b}) {
        const bool rtl = f == &t.b;
        const auto touch = [&](PointerAction a, Vec2 p) {
            f->ctx.queueEvent(f->win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, 1});
            f->ctx.update(0.02);
        };
        const Vec2 word = rectOf(*f, 4, Twins::at(*f, 4, 8).column).center();
        touch(PointerAction::Down, word);
        f->ctx.update(1);
        touch(PointerAction::Up, word);
        const wb::detail::SelectionHandle* end = nullptr;
        for (const auto& c : f->win.overlay().children())
            if (auto* h = dynamic_cast<wb::detail::SelectionHandle*>(c.get()); h && h->isOpen())
                if (!end || (h->bounds().x > end->bounds().x) != rtl) end = h;
        REQUIRE(end);
        const Vec2 from = end->bounds().center();
        touch(PointerAction::Down, from);
        for (const float y : {10.f, 25.f, 3 * kLine}) touch(PointerAction::Move, {from.x, from.y + y});
        touch(PointerAction::Up, {from.x, from.y + 3 * kLine});
        CHECK(f->te.selections()[0].range().end.line == 7);
        f->ctx.update(0.5);
        int bars = 0;
        for (const auto& c : f->win.overlay().children())
            if (auto* bar = dynamic_cast<wb::detail::EditBar*>(c.get()); bar && bar->isOpen()) {
                ++bars;
                centres[rtl ? 1 : 0] = bar->bounds().center().x;
            }
        CHECK(bars == 1);
    }
    CHECK(Twins::selections(t.a) == Twins::selections(t.b));
    CHECK(centres[0] > t.width() / 2 + 10);
    CHECK(std::abs(t.width() - centres[1] - centres[0]) < 2);
}

TEST_CASE("TextEdit mirror: a plain document costs nothing more") {
    std::string s;
    for (int i = 0; i < 200; ++i) s += "line number with words, and some more of them to be wider than the box is made to be\n";
    const auto work = [&](LayoutDirection d, int cells) {
        Fix f("", cells);
        turn(f, d);
        f.te.setText(s);
        f.ctx.update(0);
        const wb::TextEditStats& st = in(f).stats;
        std::vector<std::uint64_t> out;
        const auto note = [&] {
            f.ctx.paintWindow(f.win);
            for (const std::uint64_t v : {st.linesLaidOut, st.segmentsShaped, st.wrapLinesMeasured, st.chunksMeasured,
                                          st.textBytesRead, st.segmentsBuilt})
                out.push_back(v);
        };
        note();
        f.te.setScrollOffset({30, 300});
        f.ctx.update(0);
        note();
        f.te.setSelection({{25, 4}, {25, 4}});
        f.type("x");
        note();
        f.ctx.update(1);
        note();
        CHECK_FALSE(in(f).directionKnown.has_value());
        return out;
    };
    // Shown first, scrolled, typed into and a frame later. In each: lines laid out, segments shaped, wrapped lines
    // measured, chunks measured, text bytes read and segments built.
    const std::vector<std::uint64_t> plain{25, 24, 0, 24, 4032, 24, 42, 41, 0, 41, 6888, 41,
                                           43, 42, 0, 42, 7058, 42, 43, 42, 0, 42, 7058, 42};
    const std::vector<std::uint64_t> wrapped{9,  24, 9,   8,   1344,  24,  15, 41, 202, 200, 17950, 600,
                                             24, 66, 211, 209, 19410, 627, 24, 66, 211, 209, 19410, 627};
    for (const LayoutDirection d : {kLtr, kRtl}) {
        CAPTURE(d == kRtl);
        CHECK(work(d, 0) == plain);
        CHECK(work(d, 30) == wrapped);
    }
}
