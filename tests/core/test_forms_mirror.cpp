// Calendars, date and time fields, colour pickers and property grids in a right-to-left layout: that their
// places, presses and drags are the reflection of the left-to-right ones over random use, and what the mirror
// test (test_mirror.cpp) does not compare: which way an arrow points, that a colour scale is not turned, the
// order of a time's parts, and a direction or a width that changes under way.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "mirror.hpp"
#include "test_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

using doctest::Approx;
using wb::Color;
using wb::ColorF;
using wb::Date;
using wb::Insets;
using wb::Key;
using wb::LayoutDirection;
using wb::Modifiers;
using wb::PointerAction;
using wb::PointerType;
using wb::PropertyDesc;
using wb::PropertyType;
using wb::PropertyValue;
using wb::Rect;
using wb::Vec2;
using wb::WidgetState;
using Path = std::vector<std::string>;

constexpr LayoutDirection kLtr = LayoutDirection::LeftToRight, kRtl = LayoutDirection::RightToLeft;
constexpr LayoutDirection kBoth[] = {kLtr, kRtl};
// Colours that only the part they are for has.
constexpr Color kHeader{31, 202, 41, 255}, kWeekday{71, 11, 91, 255}, kPicked{41, 51, 191, 255}, kLit{201, 11, 21, 255},
    kArrow{99, 33, 177, 255}, kGrip{61, 203, 199, 255}, kSegment{211, 201, 31, 255}, kSwatch{17, 121, 87, 255},
    kSquare{143, 5, 66, 255}, kInsert{5, 77, 141, 255};
constexpr Insets kCalendarPad{14, 6, 4, 8}, kHeaderPad{20, 2, 4, 2}, kDayPad{9, 0, 1, 0}, kTimePad{13, 3, 4, 2},
    kSegmentPad{6, 1, 2, 1}, kButtonPad{9, 3, 4, 2}, kSwatchPad{7, 2, 1, 2}, kPreviewPad{5, 1, 2, 1}, kRowPad{9, 3, 4, 2},
    kCategoryPad{11, 2, 5, 3};
const std::string kHebrew = "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D";

bool close(float a, float b, float by = 0.02f) { return std::abs(a - b) <= by; }
bool near(Rect a, Rect b, float by = 0.02f) {
    return close(a.x, b.x, by) && close(a.y, b.y, by) && close(a.w, b.w, by) && close(a.h, b.h, by);
}
std::string show(Rect r) {
    return "{" + std::to_string(r.x) + ", " + std::to_string(r.y) + ", " + std::to_string(r.w) + ", " +
           std::to_string(r.h) + "}";
}
LayoutDirection opposite(LayoutDirection d) { return d == kRtl ? kLtr : kRtl; }
float rightOf(Rect r) { return r.x + r.w; }
// Where r starts and ends for a reader, from the side of `box` where the layout starts.
float startIn(Rect box, Rect r, LayoutDirection d) { return d == kRtl ? rightOf(box) - rightOf(r) : r.x - box.x; }

// One vertex as drawn, in layout units.
struct Dot {
    float x = 0, y = 0;
    std::uint32_t color = 0;
    auto operator<=>(const Dot&) const = default;
};

// A window with a theme of uneven paddings, whose parts have colours of their own.
struct Base {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;

    explicit Base(LayoutDirection d, wb::Size size = {640, 480}) : win(ctx.createWindow({.size = size})) {
        ctx.setPlatform(&plat);
        ctx.setAppleModifiers(false);
        ctx.setReducedMotionOverride(true);
        auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
        theme->rule({"Calendar"}, {.padding = kCalendarPad});
        theme->rule({"Calendar", "", {}, "header"}, {.background = kHeader, .padding = kHeaderPad});
        theme->rule({"Calendar", "", {}, "weekday"}, {.foreground = kWeekday, .padding = Insets{6, 2, 0, 2}});
        for (const char* part : {"day", "today", "outside"}) {
            theme->rule({"Calendar", "", {}, part}, {.padding = kDayPad});
            theme->rule({"Calendar", "", WidgetState::Checked, part}, {.background = kPicked});
            theme->rule({"Calendar", "", WidgetState::Hovered, part}, {.background = kLit});
        }
        theme->rule({"CalendarButton"}, {.foreground = kArrow});
        theme->rule({"TimeField"}, {.padding = kTimePad});
        theme->rule({"TimeField", "", {}, "segment"}, {.padding = kSegmentPad});
        theme->rule({"TimeField", "", WidgetState::Focused, "segment"}, {.background = kSegment});
        theme->rule({"ColorPicker", "", {}, "preview"}, {.padding = kPreviewPad});
        theme->rule({"ColorPicker", "", {}, "checker"}, {.background = kSwatch, .foreground = kSquare});
        theme->rule({"ColorButton"}, {.padding = kButtonPad});
        theme->rule({"ColorButton", "", {}, "swatch"}, {.padding = kSwatchPad});
        theme->rule({"ColorButton", "", {}, "checker"}, {.background = kSwatch, .foreground = kSquare});
        theme->rule({"PropertyRow"}, {.padding = kRowPad});
        theme->rule({"PropertyRow", "", {}, "arrow"}, {.foreground = kArrow});
        theme->rule({"PropertyRow", "", {}, "grip"}, {.foreground = kGrip});
        theme->rule({"PropertyRow", "", {}, "insert"}, {.background = kInsert});
        theme->rule({"PropertyCategory"}, {.padding = kCategoryPad});
        theme->rule({"PropertyCategory", "", {}, "arrow"}, {.foreground = kSegment});
        ctx.setTheme(theme);
        ctx.setLayoutDirection(d);
    }
    ~Base() { ctx.setPlatform(nullptr); }

    float width() const { return win.layoutSize().w; }
    void queue(PointerAction a, Vec2 p, PointerType t = PointerType::Mouse, int clicks = 1) {
        ctx.queueEvent(win.id(),
                       wb::PointerEvent{a, t, p * ctx.userScale(), 0, 1, a == PointerAction::Down ? clicks : 0});
    }
    void pointer(PointerAction a, Vec2 p, PointerType t = PointerType::Mouse, int clicks = 1) {
        queue(a, p, t, clicks);
        ctx.update(0);
    }
    void click(Vec2 p, int clicks = 1) {
        ctx.update(1);
        for (int i = 1; i <= clicks; ++i) {
            pointer(PointerAction::Down, p, PointerType::Mouse, i);
            pointer(PointerAction::Up, p);
        }
    }
    void key(Key k, Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void focus(wb::Widget& w) {
        w.focus();
        ctx.update(0);
    }
    void turn(LayoutDirection d) {
        ctx.setLayoutDirection(d);
        ctx.update(0);
    }
    // The vertices of the triangles drawn wholly in `box`, with their colours, by their place in the box.
    std::vector<Dot> dots(Rect box, std::optional<Color> only = std::nullopt) {
        const wb::DrawList& dl = ctx.paintWindow(win);
        const float s = 1 / ctx.userScale();
        std::vector<Dot> out;
        for (const wb::DrawCmd& c : dl.commands)
            for (std::uint32_t i = c.indexOffset; i + 2 < c.indexOffset + c.indexCount; i += 3) {
                Dot three[3];
                bool in = true;
                for (std::uint32_t k = 0; k < 3; ++k) {
                    const wb::Vertex& v = dl.vertices[dl.indices[i + k]];
                    three[k] = {v.pos.x * s - box.x, v.pos.y * s - box.y, v.color};
                    in = in && three[k].x > -0.01f && three[k].y > -0.01f && three[k].x < box.w + 0.01f &&
                         three[k].y < box.h + 0.01f && (!only || v.color == only->packABGR());
                }
                if (in) out.insert(out.end(), three, three + 3);
            }
        return out;
    }
    std::vector<Dot> dots(Color c) { return dots({0, 0, win.layoutSize().w, win.layoutSize().h}, c); }
    // The box of what is drawn in one colour, whole.
    std::optional<Rect> drawn(Color c, std::optional<Rect> in = std::nullopt) {
        const Rect all = in.value_or(Rect{0, 0, win.layoutSize().w, win.layoutSize().h});
        const std::vector<Dot> at = dots(all, c);
        if (at.empty()) return std::nullopt;
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (const Dot& p : at) x0 = std::min(x0, p.x), y0 = std::min(y0, p.y), x1 = std::max(x1, p.x), y1 = std::max(y1, p.y);
        return Rect{all.x + x0, all.y + y0, x1 - x0, y1 - y0};
    }
    // Which way the chevron drawn in `c` inside `box` points: -1 to the left, 1 to the right, 0 up or down. Its
    // tip is the point in the middle of its height, and its two ends are at the top and the bottom.
    int points(Color c, Rect box) {
        const std::vector<Dot> at = dots(box, c);
        REQUIRE(at.size() > 0);
        const auto [top, bottom] = std::minmax_element(at.begin(), at.end(), [](const Dot& a, const Dot& b) { return a.y < b.y; });
        const auto [left, right] = std::minmax_element(at.begin(), at.end(), [](const Dot& a, const Dot& b) { return a.x < b.x; });
        const float w = right->x - left->x, h = bottom->y - top->y;
        if (w > h) return 0;
        const float ends = (top->x + bottom->x) * 0.5f, middle = (left->x + right->x) * 0.5f;
        return ends < middle ? 1 : -1;
    }
};

// Equal but for rounding, in the same order.
bool same(const std::vector<Dot>& a, const std::vector<Dot>& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const Dot& p, const Dot& q) {
               return p.color == q.color && close(p.x, q.x, 0.05f) && close(p.y, q.y, 0.05f);
           });
}

// The same done to a window left to right and, reflected, to one right to left. Everything is given as for left
// to right.
template <class F>
struct Twins {
    F l, r;
    template <class... A>
    explicit Twins(const A&... a) : l(kLtr, a...), r(kRtl, a...) {}

    Rect across(Rect a) const { return wb::detail::mirrorIn({0, 0, l.width(), 0}, a); }
    Vec2 across(Vec2 p) const { return {l.width() - p.x, p.y}; }
    void both(const std::function<void(F&)>& f) {
        f(l);
        f(r);
        l.ctx.update(0);
        r.ctx.update(0);
    }
    void wait(double dt) { l.ctx.update(dt), r.ctx.update(dt); }
    void pointer(PointerAction a, Vec2 p, PointerType t = PointerType::Mouse) {
        l.pointer(a, p, t);
        r.pointer(a, across(p), t);
    }
    void click(Vec2 p, int clicks = 1) {
        l.click(p, clicks);
        r.click(across(p), clicks);
    }
    void key(Key k, Modifiers m = {}) {
        l.key(k, m);
        r.key(wb::detail::sided(k, true), m);
    }
    void sameWidgets(const wb::Widget& a, const wb::Widget& b) {
        if (a.visible() != b.visible() || a.children().size() != b.children().size()) {
            FAIL_CHECK("other widgets under a " << a.typeName());
            return;
        }
        if (!a.visible()) return;
        const Rect want = across(a.bounds());
        CHECK_MESSAGE(near(want, b.bounds(), 0.05f), a.typeName(), " ", show(b.bounds()), ", not ", show(want));
        CHECK(a.hasFocus() == b.hasFocus());
        for (std::size_t i = 0; i < a.children().size(); ++i) sameWidgets(*a.children()[i], *b.children()[i]);
    }
    void same(const std::string& when) {
        CAPTURE(when);
        CHECK(l.said() == r.said());
        CHECK(l.plat.cursor == r.plat.cursor);
        sameWidgets(l.win.root(), r.win.root());
        sameWidgets(l.win.overlay(), r.win.overlay());
        const float pixel = l.ctx.userScale() == 1 ? 0.05f : 1.1f / l.ctx.userScale();
        for (const Color c : {kHeader, kPicked, kLit, kArrow, kGrip, kInsert, kSegment}) {
            const auto a = l.drawn(c), b = r.drawn(c);
            CAPTURE(c.packABGR());
            REQUIRE(a.has_value() == b.has_value());
            if (a) CHECK_MESSAGE(near(across(*a), *b, pixel), show(across(*a)), " against ", show(*b));
        }
    }
};

std::string text(Date d) { return d.format("YYYY-MM-DD"); }
std::string text(std::optional<Date> d) { return d ? text(*d) : "none"; }

// --- calendars ---

// A calendar on the 22nd of December 2026, a Tuesday, away from the window's edges.
struct Month : Base {
    wb::Calendar& cal;
    std::string signals;
    explicit Month(LayoutDirection d, wb::Size size = {400, 420}) : Base(d, size), cal(add(win)) {
        cal.onDateChanged([this](Date to) { signals += text(to) + " "; });
        cal.onDateActivated([this](Date at) { signals += "!" + text(at) + " "; });
        ctx.update(0);
        focus(cal);
    }
    static wb::Calendar& add(wb::Window& w) {
        auto& col = w.root().add<wb::Column>();
        col.setPadding(Insets{30, 10, 12, 6});
        auto& c = col.add<wb::Calendar>(Date{2026, 12, 22});
        c.layout().stretch = 1;
        return c;
    }
    int cellOf(Date d) const {
        for (int i = 0; i < wb::Calendar::kCells; ++i)
            if (cal.cellDate(i) == d) return i;
        return -1;
    }
    Vec2 at(Date d) const { return cal.cellRect(cellOf(d)).center(); }
    std::string said() const {
        std::string out = signals + text(cal.date()) + " in " + std::to_string(cal.visibleYear()) + "-" +
                          std::to_string(cal.visibleMonth()) + " lit " + std::to_string(cal.hoveredCell().value_or(-1));
        return out;
    }
};

}  // namespace

TEST_CASE("forms mirror: a calendar used at random is the reflection") {
    for (const float scale : {1.f, 1.25f, 1.5f})
        for (unsigned seed = 0; seed < 2; ++seed) {
            CAPTURE(scale);
            CAPTURE(seed);
            std::mt19937 rng(seed);
            Twins<Month> t;
            t.both([&](Month& f) { f.ctx.setUserScale(scale); });
            for (int step = 0; step < 50; ++step) {
                const unsigned what = rng() % 10, n = rng() % 1000;
                const Vec2 p{(static_cast<float>(rng() % 997) + 0.37f) / 998 * t.l.width(),
                             (static_cast<float>(rng() % 997) + 0.37f) / 998 * t.l.win.layoutSize().h};
                switch (what) {
                case 0: case 1: t.click(p); break;
                case 2: t.pointer(PointerAction::Move, p); break;
                case 3: {
                    t.pointer(PointerAction::Down, p);
                    t.pointer(PointerAction::Move, {p.x + 3, p.y});
                    t.pointer(PointerAction::Up, {p.x + 3, p.y});
                    t.wait(1);
                    break;
                }
                case 4: case 5: case 6: {
                    const Key keys[] = {Key::Left, Key::Right, Key::Up, Key::Down, Key::Home, Key::End, Key::PageUp,
                                        Key::PageDown, Key::Left, Key::Right};
                    t.key(keys[n % std::size(keys)]);
                    break;
                }
                case 7: t.both([&](Month& f) { f.cal.setFirstWeekday(static_cast<int>(n % 7)); }); break;
                case 8:
                    t.both([&](Month& f) {
                        f.win.resize({60 + static_cast<float>(n) * 0.61f, 420});
                    });
                    t.pointer(PointerAction::Move, {5, 1});  // where it was is no reflection now
                    break;
                default:
                    t.both([&](Month& f) {
                        f.cal.setRange(n % 3 ? std::optional(Date{2026, 12, 1}.addDays(-static_cast<int>(n % 90))) : std::nullopt,
                                       n % 4 ? std::optional(Date{2026, 12, 24}.addDays(static_cast<int>(n % 90))) : std::nullopt);
                    });
                    break;
                }
                t.same("step " + std::to_string(step) + " of kind " + std::to_string(what));
            }
        }
}

TEST_CASE("forms mirror: a week starts at the right, whichever day it starts with") {
    for (const int first : {0, 5, 6}) {
        CAPTURE(first);
        Month f(kRtl);
        f.cal.setFirstWeekday(first);
        f.ctx.update(0);
        const Rect b = f.cal.bounds();
        CHECK(close(rightOf(f.cal.cellRect(0)), rightOf(b) - kCalendarPad.left));
        CHECK(close(f.cal.cellRect(6).x, b.x + kCalendarPad.right));
        CHECK(f.cal.cellRect(1).x < f.cal.cellRect(0).x);
        CHECK(f.cal.cellRect(7).y > f.cal.cellRect(0).y);
        REQUIRE(f.cal.cellDate(0));
        CHECK(f.cal.cellDate(0)->weekday() == first);
        for (int i = 0; i < wb::Calendar::kCells; ++i) CHECK(f.cal.cellAt(f.cal.cellRect(i).center()) == i);
        // The 22nd is found where it is drawn.
        const auto picked = f.drawn(kPicked);
        REQUIRE(picked);
        CHECK(f.cal.cellAt(picked->center()) == f.cellOf(Date{2026, 12, 22}));
    }
}

TEST_CASE("forms mirror: in a calendar Left is the next day and the other keys keep their meaning") {
    const Date start{2026, 12, 22};
    const std::vector<std::tuple<Key, Modifiers, Date>> keys{
        {Key::Left, {}, {2026, 12, 23}},   {Key::Right, {}, {2026, 12, 21}},    {Key::Up, {}, {2026, 12, 15}},
        {Key::Down, {}, {2026, 12, 29}},   {Key::Home, {}, {2026, 12, 21}},     {Key::End, {}, {2026, 12, 27}},
        {Key::PageUp, {}, {2026, 11, 22}}, {Key::PageDown, {}, {2027, 1, 22}},
        {Key::PageUp, {.shift = true}, {2025, 12, 22}}, {Key::PageDown, {.shift = true}, {2027, 12, 22}}};
    for (const auto& [k, mods, to] : keys) {
        CAPTURE(static_cast<int>(k));
        Month f(kRtl);
        f.key(k, mods);
        CHECK(f.signals == text(to) + " ");
        CHECK(f.cal.hasFocus());
    }
    // It stops at the range's ends, on the side that each is on, and the key is still used.
    Month f(kRtl);
    f.cal.setRange(start, start.addDays(1));
    f.key(Key::Right);
    CHECK(f.signals.empty());
    f.key(Key::Left);
    f.key(Key::Left);
    CHECK(f.signals == "2026-12-23 ");
    CHECK(f.cal.hasFocus());
}

TEST_CASE("forms mirror: the month buttons change sides, point outwards and keep their meaning") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Month f(d);
        wb::Button &prev = f.cal.previousButton(), &next = f.cal.nextButton();
        const Rect head = f.cal.headerRect();
        CHECK(close(startIn(head, prev.bounds(), d), 0));
        CHECK(close(startIn(head, next.bounds(), d), head.w - wb::Calendar::kNavSize));
        CHECK(f.points(kArrow, prev.bounds()) == (d == kRtl ? 1 : -1));
        CHECK(f.points(kArrow, next.bounds()) == (d == kRtl ? -1 : 1));
        const Vec2 right{rightOf(head) - 10, head.center().y}, left{head.x + 10, head.center().y};
        f.click(d == kRtl ? right : left);
        CHECK(f.cal.visibleMonth() == 11);
        f.click(d == kRtl ? left : right);
        f.click(d == kRtl ? left : right);
        CHECK(f.cal.visibleMonth() == 1);
        CHECK(f.cal.visibleYear() == 2027);
        CHECK(f.signals.empty());
    }
}

TEST_CASE("forms mirror: a calendar turned round lights no other day and clicks what shows") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Month f(d);
        const Date lit{2026, 12, 14}, other{2026, 12, 20};  // a Monday and the Sunday across from it
        f.pointer(PointerAction::Move, f.at(lit));
        CHECK(f.cal.hoveredCell() == f.cellOf(lit));
        f.turn(opposite(d));
        CHECK_FALSE(f.cal.hoveredCell());
        CHECK_FALSE(f.drawn(kLit));
        f.pointer(PointerAction::Move, f.at(lit));
        CHECK(f.cal.hoveredCell() == f.cellOf(lit));

        // Pressed before the turn and released after it, at a place that is another day now: no click.
        const Vec2 at = f.at(lit);
        f.ctx.update(1);
        f.pointer(PointerAction::Down, at);
        f.turn(d);
        CHECK(f.cal.cellAt(at) != f.cellOf(lit));
        f.pointer(PointerAction::Up, at);
        CHECK(f.signals.empty());

        // A press that comes before the next layout means what shows.
        const Vec2 shown = f.at(other);
        f.ctx.update(1);
        f.ctx.setLayoutDirection(opposite(d));
        f.queue(PointerAction::Down, shown);
        f.queue(PointerAction::Up, shown);
        f.ctx.update(0);
        CHECK(f.signals == "2026-12-20 ");
    }
}

// --- dates ---

namespace {

struct Dates : Base {
    wb::DateField& date;
    wb::TimeField& time;
    std::string signals;
    explicit Dates(LayoutDirection d, wb::Size size = {640, 480}) : Base(d, size), date(add<wb::DateField>(win)), time(add<wb::TimeField>(win)) {
        date.setDate(Date{2026, 12, 29});
        date.textField().setStylePatch(wb::StylePatch{.padding = Insets{12, 4, 6, 4}});
        time.setTime(wb::TimeOfDay{14, 5, 30});
        date.onDateChanged([this](std::optional<Date> to) { signals += text(to) + " "; });
        time.onTimeChanged([this](std::optional<wb::TimeOfDay>) { signals += time.text() + " "; });
        ctx.update(0);
    }
    std::string said() const { return signals + text(date.date()) + time.text(); }
    template <class W>
    static W& add(wb::Window& w) {
        if (w.root().children().empty()) w.root().add<wb::Column>().setPadding(Insets{30, 10, 12, 6});
        W& out = w.root().children().front()->add<W>();
        if constexpr (std::is_same_v<W, wb::DateField>) {
            out.layout().crossAlign = wb::Align::Start;
            out.layout().preferred.w = 200;
        }
        return out;
    }
    Rect timeBox() const { return wb::detail::paddedBox(time, kTimePad); }
    Rect segments() const {
        const Rect a = time.segmentRect(0), z = time.segmentRect(time.segmentCount() - 1);
        return {a.x, a.y, rightOf(z) - a.x, a.h};
    }
};

}  // namespace

TEST_CASE("forms mirror: a date field's button is at the left and its calendar lines up with the field's start") {
    Twins<Dates> t;
    t.same("at rest");
    const Rect field = t.r.date.textField().bounds(), button = t.r.date.button().bounds();
    CHECK(close(button.x, t.r.date.bounds().x));
    CHECK(close(rightOf(field), rightOf(t.r.date.bounds())));
    CHECK(close(field.x - rightOf(button), wb::DateField::kGap));
    t.click(t.l.date.button().bounds().center());
    REQUIRE(t.r.date.isOpen());
    t.same("open");
    wb::Calendar& cal = *t.r.date.calendar();
    CHECK(cal.layoutDirection() == kRtl);
    REQUIRE(cal.parent() != nullptr);
    CHECK(close(rightOf(cal.parent()->bounds()), rightOf(field)));
    t.key(Key::Right);
    CHECK(t.r.date.calendar()->date() == Date{2026, 12, 30});  // the key was Left there
    t.click(t.l.date.calendar()->cellRect(9).center());
    CHECK_FALSE(t.r.date.isOpen());
    CHECK_FALSE(t.r.signals.empty());
    CHECK(t.l.signals == t.r.signals);
    t.same("picked");
}

TEST_CASE("forms mirror: a date reads left to right and its caret goes the way the key points") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Dates f(d);
        wb::TextField& t = f.date.textField();
        f.focus(t);
        t.setSelection(4, 4);
        f.key(Key::Right);
        CHECK(t.caret() == 5);
        f.key(Key::Left);
        f.key(Key::Left);
        CHECK(t.caret() == 3);
        // Typed in the order of its parts.
        t.selectAll();
        f.type("2027-01-05");
        f.key(Key::Enter);
        CHECK(f.signals == "2027-01-05 ");
    }
}

TEST_CASE("forms mirror: a date typed in part and an open calendar outlast a turn") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Dates f(d);
        wb::TextField& t = f.date.textField();
        f.focus(t);
        t.selectAll();
        f.type("2027-0");
        f.turn(opposite(d));
        CHECK(t.text() == "2027-0");
        CHECK(t.hasFocus());
        CHECK(f.signals.empty());
        f.type("3-04");
        f.key(Key::Enter);
        CHECK(f.signals == "2027-03-04 ");

        f.date.open();
        f.ctx.update(0);
        wb::Calendar& cal = *f.date.calendar();
        f.key(Key::Down);
        f.turn(d);
        REQUIRE(f.date.isOpen());
        CHECK(cal.hasFocus());
        CHECK(cal.date() == Date{2027, 3, 11});
        const Rect popup = cal.parent()->bounds(), field = t.bounds();
        CHECK(close(d == kRtl ? rightOf(popup) : popup.x, d == kRtl ? rightOf(field) : field.x));
        f.key(d == kRtl ? Key::Left : Key::Right);
        CHECK(cal.date() == Date{2027, 3, 12});
        f.key(Key::Enter);
        CHECK(f.date.date() == Date{2027, 3, 12});
    }
}

TEST_CASE("forms mirror: a time stands at the start and its parts keep their order") {
    for (const bool wide : {false, true}) {
        CAPTURE(wide);
        Dates l(kLtr), r(kRtl);
        for (Dates* f : {&l, &r}) {
            f->time.setShowSeconds(true).setTwelveHour(true);
            if (!wide) f->time.layout().crossAlign = wb::Align::Start;
            f->ctx.update(0);
            f->focus(f->time);
        }
        const Rect box = r.timeBox();
        CHECK(close(rightOf(box), rightOf(r.time.bounds()) - kTimePad.left));
        CHECK(close(rightOf(r.segments()), rightOf(box)));
        CHECK(close(l.segments().x, l.timeBox().x));
        for (int i = 0; i < 4; ++i) {
            CAPTURE(i);
            const Rect a = l.time.segmentRect(i), b = r.time.segmentRect(i);
            CHECK(close(a.w, b.w));
            CHECK(close(a.x - l.segments().x, b.x - r.segments().x));
            r.click(b.center());
            l.click(a.center());
            CHECK(r.time.currentSegment() == i);
            // What is drawn as the current one is that box.
            const auto lit = r.drawn(kSegment);
            REQUIRE(lit);
            const Rect solid{b.x + 0.5f, b.y + 0.5f, b.w - 1, b.h - 1};  // inside its soft edge
            CHECK_MESSAGE(near(*lit, solid, 0.05f), show(*lit), " in ", show(b));
        }
    }
}

TEST_CASE("forms mirror: an empty time has its dashes where a time has its digits") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Dates f(d);
        f.time.setShowSeconds(true).setTwelveHour(true);
        f.ctx.update(0);
        std::vector<Rect> full;
        for (int i = 0; i < 4; ++i) full.push_back(f.time.segmentRect(i));
        f.time.setTime(std::nullopt);
        f.ctx.update(0);
        for (int i = 0; i < 4; ++i) {
            CAPTURE(i);
            const Rect a = full[static_cast<std::size_t>(i)], b = f.time.segmentRect(i);
            CHECK(close(a.x, b.x));
            CHECK(close(a.w, b.w));
        }
        f.focus(f.time);
        f.type("0930");
        CHECK(f.time.text() == "9:30:00 AM");
    }
}

TEST_CASE("forms mirror: a time in a field too narrow for it shows its hours") {
    for (const LayoutDirection d : kBoth) {
        Dates f(d);
        f.time.setShowSeconds(true).setTwelveHour(true);
        f.time.layout().crossAlign = wb::Align::Start;
        f.time.layout().preferred.w = 60;
        f.ctx.update(0);
        REQUIRE(f.segments().w > f.timeBox().w);
        CHECK(close(f.segments().x, f.timeBox().x));
    }
}

TEST_CASE("forms mirror: in a time Left goes to the part at the left and typing goes on to the next") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Dates f(d);
        f.focus(f.time);
        f.key(Key::Left);
        CHECK(f.time.currentSegment() == 0);  // the hours are at the left
        f.key(Key::Right);
        CHECK(f.time.currentSegment() == 1);
        f.key(Key::Right);
        CHECK(f.time.currentSegment() == 1);
        f.key(Key::Left);
        CHECK(f.time.currentSegment() == 0);
        f.key(Key::Up);
        CHECK(f.time.text() == "15:05");
        // Two digits, with a turn between them, then the minutes.
        f.type("1");
        f.turn(opposite(d));
        f.type("7");
        CHECK(f.time.currentSegment() == 1);
        f.type("42");
        CHECK(f.time.text() == "17:42");
    }
}

// --- colours ---

namespace {

struct Colors : Base {
    wb::ColorPicker& picker;
    wb::ColorButton& button;
    std::string signals;
    explicit Colors(LayoutDirection d, wb::Size size = {640, 640}) : Base(d, size), picker(add(win)), button(win.root().children().front()->add<wb::ColorButton>(ColorF{0.2f, 0.4f, 0.6f, 0.5f})) {
        picker.setOriginal({1, 0, 0, 1});
        picker.setSwatches({{1, 1, 0, 1}, {0, 1, 1, 1}, {1, 0, 1, 1}});
        picker.setColor({0.3f, 0.6f, 0.45f, 0.75f});
        button.layout().crossAlign = wb::Align::Start;
        button.layout().preferred = wb::Size{90, 30};
        picker.onColorChanged([this](ColorF) { signals += 'C'; }).onEditEnded([this](bool ok) { signals += ok ? 'E' : 'e'; });
        ctx.update(0);
    }
    static wb::ColorPicker& add(wb::Window& w) {
        auto& col = w.root().add<wb::Column>();
        col.setPadding(Insets{30, 10, 12, 6});
        auto& p = col.add<wb::ColorPicker>();
        p.layout().crossAlign = wb::Align::Start;
        p.layout().preferred.w = 300;
        return p;
    }
    std::string said() const { return signals + wb::formatHexColor(picker.color(), true); }
    wb::Widget& labelled(std::string_view label) {
        wb::Widget* found = nullptr;
        const std::function<void(wb::Widget&)> walk = [&](wb::Widget& w) {
            if (!found && w.label() == label) found = &w;
            for (const auto& c : w.children()) walk(*c);
        };
        walk(win.root());
        REQUIRE(found != nullptr);
        return *found;
    }
    // The area or a strip as a widget.
    wb::Widget& control(Rect at) {
        wb::Widget* found = nullptr;
        const std::function<void(wb::Widget&)> walk = [&](wb::Widget& w) {
            if (w.children().empty() && near(w.bounds(), at)) found = &w;
            for (const auto& c : w.children()) walk(*c);
        };
        walk(picker);
        REQUIRE(found != nullptr);
        return *found;
    }
};

}  // namespace

TEST_CASE("forms mirror: a colour picker's rows are turned and its area and strips are not") {
    Twins<Colors> t;
    t.sameWidgets(t.l.win.root(), t.r.win.root());
    CHECK(t.r.labelled("Original").bounds().x > t.r.labelled("Current").bounds().x);
    const Rect boxes[][2] = {{t.l.picker.areaRect(), t.r.picker.areaRect()},
                             {t.l.picker.hueRect(), t.r.picker.hueRect()},
                             {t.l.picker.alphaRect(), t.r.picker.alphaRect()}};
    for (const auto& [a, b] : boxes) {
        CAPTURE(a.y);
        REQUIRE_FALSE(a.empty());
        CHECK(near(t.across(a), b));
        // Every vertex and its colour: the gradients, the squares, the marker and the thumbs.
        const std::vector<Dot> one = t.l.dots(a), two = t.r.dots(b);
        CHECK(one.size() > 20);
        CHECK(same(one, two));
    }
}

TEST_CASE("forms mirror: clicks, drags and arrow keys in a colour area and strip are not turned") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Colors f(d);
        const Rect area = f.picker.areaRect(), hue = f.picker.hueRect(), alpha = f.picker.alphaRect();
        f.click({area.x + area.w * 0.25f, area.y + area.h * 0.5f});
        CHECK(wb::toHsv(f.picker.color()).s == Approx(0.25).epsilon(0.02));
        f.key(Key::Right, {.shift = true});
        CHECK(wb::toHsv(f.picker.color()).s == Approx(0.35).epsilon(0.02));
        f.key(Key::Left, {.shift = true});
        f.key(Key::Left, {.shift = true});
        CHECK(wb::toHsv(f.picker.color()).s == Approx(0.15).epsilon(0.02));
        f.click({hue.x + hue.w * 0.75f, hue.center().y});
        CHECK(f.picker.hue() == Approx(270).epsilon(0.01));
        f.key(Key::Right);
        CHECK(f.picker.hue() == Approx(271).epsilon(0.01));
        f.click({alpha.x + alpha.w * 0.25f, alpha.center().y});
        CHECK(f.picker.color().a == Approx(0.25).epsilon(0.02));
        f.key(Key::Left);
        CHECK(f.picker.color().a == Approx(0.24).epsilon(0.02));

        // A drag held over a turn goes on by what is under the pointer.
        f.pointer(PointerAction::Down, area.center());
        f.turn(opposite(d));
        const Rect now = f.picker.areaRect();
        CHECK_FALSE(near(now, area));
        f.pointer(PointerAction::Move, {now.x + now.w * 0.75f, now.y + now.h * 0.25f});
        CHECK(wb::toHsv(f.picker.color()).s == Approx(0.75).epsilon(0.02));
        CHECK(wb::toHsv(f.picker.color()).v == Approx(0.75).epsilon(0.02));
        f.signals.clear();
        f.pointer(PointerAction::Up, now.center());
        CHECK(f.signals == "E");
        const Rect strip = f.picker.hueRect();
        f.pointer(PointerAction::Down, strip.center());
        f.turn(d);
        f.pointer(PointerAction::Move, {f.picker.hueRect().x + f.picker.hueRect().w * 0.25f, strip.center().y});
        CHECK(f.picker.hue() == Approx(90).epsilon(0.02));
        f.pointer(PointerAction::Up, strip.center());
    }
}

TEST_CASE("forms mirror: a colour picker's previews and swatches are pressed where they show") {
    Twins<Colors> t;
    const Rect original = t.l.labelled("Original").bounds();
    t.click(original.center());
    CHECK(wb::formatHexColor(t.r.picker.color(), false) == "#FF0000");
    CHECK(t.l.said() == t.r.said());
    const Rect first = t.l.labelled("Swatch").bounds();
    CHECK(t.r.labelled("Swatch").bounds().x > t.r.picker.bounds().center().x);
    t.click(first.center());
    CHECK(wb::formatHexColor(t.r.picker.color(), false) == "#FFFF00");
    // The previews' colours, inside the uneven padding of their frame.
    const auto old = t.r.drawn({255, 0, 0, 255}, t.r.labelled("Original").bounds());
    REQUIRE(old);
    CHECK(close(rightOf(*old), rightOf(t.r.labelled("Original").bounds()) - kPreviewPad.left));
    CHECK(close(old->x, t.r.labelled("Original").bounds().x));
}

TEST_CASE("forms mirror: a colour button's swatch is opaque at its starting half") {
    Twins<Colors> t;
    const Rect inner = wb::detail::mirrorIf(true, wb::detail::paddedBox(t.r.button, kButtonPad),
                                            wb::detail::paddedBox(t.r.button, kButtonPad).inset(kSwatchPad));
    const auto solid = t.r.drawn(ColorF{0.2f, 0.4f, 0.6f, 1}.toColor());
    REQUIRE(solid);
    CHECK(close(rightOf(*solid), rightOf(inner)));
    CHECK(close(solid->w, std::floor(inner.w * 0.5f)));
    // The squares are the reflection too, and so are the lines of several colours at once.
    const auto reflected = [&](Color c) {
        std::vector<Dot> a = t.l.dots(t.l.button.bounds(), c);
        const std::vector<Dot> b = t.r.dots(t.r.button.bounds(), c);
        CHECK(a.size() > 6);
        CHECK(a.size() == b.size());
        for (Dot& p : a) p.x = t.l.button.bounds().w - p.x;
        const auto allIn = [](const std::vector<Dot>& some, const std::vector<Dot>& others) {
            return std::all_of(some.begin(), some.end(), [&](const Dot& p) {
                return std::any_of(others.begin(), others.end(),
                                   [&](const Dot& q) { return close(p.x, q.x, 0.05f) && close(p.y, q.y, 0.05f); });
            });
        };
        CHECK(allIn(a, b));
        CHECK(allIn(b, a));
    };
    reflected(kSquare);
    t.both([](Colors& f) { f.button.setMixed(true); });
    reflected(kSquare);
}

TEST_CASE("forms mirror: a colour button's picker turns with it and keeps its session") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Colors f(d, {640, 1000});
        std::string ends;
        f.button.onEditBegun([&] { ends += 'B'; }).onEditEnded([&](bool ok) { ends += ok ? 'E' : 'e'; });
        f.click(f.button.bounds().center());
        REQUIRE(f.button.isOpen());
        wb::ColorPicker& p = *f.button.picker();
        CHECK(p.layoutDirection() == d);
        const auto popup = [&] {
            const wb::Widget* w = &p;
            while (w->parent() != &f.win.overlay()) w = w->parent();
            return w->bounds();
        };
        const auto lined = [&](LayoutDirection now) {
            const Rect b = f.button.bounds();
            return now == kRtl ? close(rightOf(popup()), rightOf(b)) : close(popup().x, b.x);
        };
        CHECK(lined(d));
        const Rect area = p.areaRect();
        f.click({area.x + area.w * 0.5f, area.y + 1});
        f.turn(opposite(d));
        CHECK(f.button.isOpen());
        CHECK(p.layoutDirection() == opposite(d));
        CHECK(lined(opposite(d)));
        CHECK(ends == "B");
        f.key(Key::Escape);
        CHECK(ends == "Be");
        CHECK(wb::formatHexColor(f.button.color(), true) == "#33669980");
    }
}

// --- property grids ---

namespace {

struct Thing {
    bool on = true;
    double speed = 2.5;
    std::string name = "Ann";
    wb::PropertyVector place{{1, 2, 3, 0}, 3};
    ColorF tint{1, 0, 0, 1};
    std::string file = "/a/b.txt";
    std::int64_t flags = 1;
    std::vector<std::string> tags{"a", "b", "c"};
};

template <class V>
PropertyDesc leaf(std::string id, PropertyType type, V& at, std::string category = {}) {
    PropertyDesc d;
    d.id = std::move(id);
    d.type = type;
    d.meta.category = std::move(category);
    d.get = [&at](std::size_t) { return PropertyValue(at); };
    d.set = [&at](std::size_t, const PropertyValue& v) { at = std::get<V>(v); };
    return d;
}

struct Props : Base {
    Thing thing;
    wb::PropertyGrid& grid;
    std::string signals;

    explicit Props(LayoutDirection d, wb::Size size = {500, 560}) : Base(d, size), grid(add(win)) {
        wb::PropertySet set;
        set.objects = 1;
        PropertyDesc inner;
        inner.id = "inner";
        inner.type = PropertyType::Object;
        inner.children = [this] {
            PropertyDesc deeper;
            deeper.id = "deeper";
            deeper.type = PropertyType::Object;
            deeper.children = [this] { return std::vector<PropertyDesc>{leaf("on", PropertyType::Bool, thing.on)}; };
            return std::vector<PropertyDesc>{deeper, leaf("place", PropertyType::Vector, thing.place)};
        };
        PropertyDesc tags;
        tags.id = "tags";
        tags.type = PropertyType::Array;
        auto a = std::make_shared<wb::PropertyArray>();
        a->size = [this](std::size_t) { return thing.tags.size(); };
        a->element = [this](std::size_t i) {
            PropertyDesc e;
            e.type = PropertyType::String;
            e.get = [this, i](std::size_t) { return PropertyValue(thing.tags.at(i)); };
            e.set = [this, i](std::size_t, const PropertyValue& v) { thing.tags.at(i) = std::get<std::string>(v); };
            return e;
        };
        a->insert = [this](std::size_t, std::size_t i) { thing.tags.insert(thing.tags.begin() + static_cast<std::ptrdiff_t>(i), "new"); };
        a->move = [this](std::size_t, std::size_t from, std::size_t to) {
            const std::string s = thing.tags.at(from);
            thing.tags.erase(thing.tags.begin() + static_cast<std::ptrdiff_t>(from));
            thing.tags.insert(thing.tags.begin() + static_cast<std::ptrdiff_t>(to), s);
        };
        tags.array = a;
        PropertyDesc flags = leaf("flags", PropertyType::Flags, thing.flags, "More");
        flags.meta.enumItems = {{"One", 1}, {"Two", 2}};
        PropertyDesc name = leaf("name", PropertyType::String, thing.name);
        name.meta.validate = [](const PropertyValue& v) -> std::optional<std::string> {
            if (std::get<std::string>(v) == "bad") return "No";
            return std::nullopt;
        };
        set.properties = {leaf("speed", PropertyType::Float, thing.speed), name, inner, tags,
                          leaf("tint", PropertyType::Color, thing.tint, "More"),
                          leaf("file", PropertyType::Path, thing.file, "More"), flags};
        grid.setProperties(std::move(set));
        grid.setFileSystem(std::make_shared<wb::MemoryFileSystem>());
        grid.onNameFractionChanged([this](float f) { signals += "f" + std::to_string(std::lround(f * 1000)) + " "; });
        for (const Path& p : {Path{"inner"}, Path{"inner", "deeper"}, Path{"tags"}}) {
            row(p).setExpanded(true);
            ctx.update(0);
        }
    }
    static wb::PropertyGrid& add(wb::Window& w) {
        auto& col = w.root().add<wb::Column>();
        col.setPadding(Insets{30, 10, 12, 6});
        auto& g = col.add<wb::PropertyGrid>();
        g.layout().stretch = 1;
        return g;
    }
    wb::PropertyRow& row(const Path& p) {
        wb::PropertyRow* r = grid.rowFor(p);
        REQUIRE(r != nullptr);
        return *r;
    }
    bool right() const { return grid.layoutDirection() == kRtl; }
    // The divider's x: where the value column starts.
    float divider() {
        const Rect b = row({"speed"}).editor()->bounds();
        return right() ? rightOf(b) : b.x;
    }
    float y() { return row({"speed"}).bounds().center().y; }
    Rect arrow(wb::PropertyRow& r) {
        const auto at = drawn(kArrow, r.bounds());
        REQUIRE(at);
        return *at;
    }
    std::string said() const {
        std::string out = signals + "/" + std::to_string(std::lround(grid.nameFraction() * 1000)) + "/";
        for (const std::string& t : thing.tags) out += t + ",";
        // Not the numbers: a drag to the right raises one in both layouts, so its reflection lowers it.
        return out + thing.name + wb::formatHexColor(thing.tint, true);
    }
};

}  // namespace

TEST_CASE("forms mirror: a property grid used at random is the reflection") {
    for (const float scale : {1.f, 1.25f, 1.5f})
        for (unsigned seed = 0; seed < 2; ++seed) {
            CAPTURE(scale);
            CAPTURE(seed);
            std::mt19937 rng(seed);
            Twins<Props> t;
            t.both([&](Props& f) { f.ctx.setUserScale(scale); });
            t.same("at first");
            for (int step = 0; step < 25; ++step) {
                const unsigned what = rng() % 9, n = rng() % 1000;
                const wb::Size size = t.l.win.layoutSize();
                const auto spot = [&] {
                    return Vec2{std::floor((static_cast<float>(rng() % 997) + 0.37f) / 998 * size.w) + 0.37f,
                                (static_cast<float>(rng() % 997) + 0.37f) / 998 * size.h};
                };
                const Vec2 p = spot(), q = spot();
                switch (what) {
                case 0: case 1: t.click(p); break;
                case 2: t.pointer(PointerAction::Move, {t.l.divider() + static_cast<float>(n % 9) - 4.13f, p.y}); break;
                case 3: {  // the divider, or beside it
                    const Vec2 from{t.l.divider() + static_cast<float>(n % 9) - 4.13f, t.l.y()};
                    t.wait(1);
                    t.pointer(PointerAction::Down, from);
                    t.pointer(PointerAction::Move, {q.x, from.y});
                    t.same("half way");
                    t.pointer(PointerAction::Move, {(q.x + from.x) / 2, from.y});
                    t.pointer(PointerAction::Up, {(q.x + from.x) / 2, from.y});
                    break;
                }
                case 4: t.wait(1); t.pointer(PointerAction::Down, p); t.pointer(PointerAction::Move, q); t.same("dragged"); t.pointer(PointerAction::Up, q); break;
                case 5: {
                    const Key keys[] = {Key::Left, Key::Right, Key::Enter, Key::Tab, Key::Tab, Key::Escape};
                    t.key(keys[n % std::size(keys)]);
                    break;
                }
                case 6:
                    t.both([&](Props& f) { f.win.resize({180 + static_cast<float>(n) * 0.73f, 560}); });
                    t.pointer(PointerAction::Move, {5, 2});  // where it was is no reflection now
                    break;
                case 7: t.both([&](Props& f) { f.grid.setNameFraction(static_cast<float>(n) / 1000); }); break;
                default:
                    if (t.l.grid.rowFor(Path{"inner"})) t.both([&](Props& f) { f.row({"inner"}).setExpanded(n % 2 == 0); });
                    break;
                }
                if (t.l.win.overlay().children().size() > 1) t.key(Key::Escape);  // a popup that the press opened
                t.same("step " + std::to_string(step) + " of kind " + std::to_string(what));
            }
        }
}

TEST_CASE("forms mirror: a property's name is at the right, its share the same and nested ones step to the left") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Props f(d);
        const wb::PropertyRow& speed = f.row({"speed"});
        const Rect b = speed.bounds();
        CHECK(close(startIn(b, speed.nameLabel()->bounds(), d), kRowPad.left));
        CHECK(close(startIn(b, speed.editor()->bounds(), d), 0.4f * b.w));
        CHECK(close(startIn(b, speed.editor()->bounds(), d) + speed.editor()->bounds().w, b.w - kRowPad.right));
        const float step = wb::PropertyGrid::kIndent;
        CHECK(close(startIn(b, f.row({"inner"}).nameLabel()->bounds(), d), kRowPad.left + step));
        CHECK(close(startIn(b, f.row({"inner", "deeper"}).nameLabel()->bounds(), d), kRowPad.left + 2 * step));
        CHECK(close(startIn(b, f.row({"inner", "deeper", "on"}).nameLabel()->bounds(), d), kRowPad.left + 2 * step));
        // A check box is as wide as it is, at the start of its column.
        const Rect on = f.row({"inner", "deeper", "on"}).editor()->bounds();
        CHECK(close(startIn(b, on, d), 0.4f * b.w));
        CHECK(on.w < 60);
        // A vector counts from there too, and a path's button is at the end.
        const auto parts = f.row({"inner", "place"}).editor()->children();
        REQUIRE(parts.size() == 3);
        CHECK(close(startIn(b, parts[0]->bounds(), d), 0.4f * b.w));
        for (std::size_t i = 0; i < 3; ++i) {
            CHECK(dynamic_cast<wb::NumberField&>(*parts[i]).prefix() == std::string(1, static_cast<char>('X' + i)));
            CHECK(startIn(b, parts[i]->bounds(), d) >= startIn(b, parts[i > 0 ? i - 1 : 0]->bounds(), d));
        }
        const auto path = f.row({"file"}).editor()->children();
        REQUIRE(path.size() == 2);
        CHECK(startIn(b, path[1]->bounds(), d) > startIn(b, path[0]->bounds(), d));
    }
}

TEST_CASE("forms mirror: the divider of a property grid is dragged and stays under the pointer") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Props f(d);
        const float w = f.row({"speed"}).bounds().w, sign = d == kRtl ? -1.f : 1.f, y = f.y(), x = f.divider();
        CHECK(close(f.divider(), d == kRtl ? rightOf(f.row({"speed"}).bounds()) - 0.4f * w : f.row({"speed"}).bounds().x + 0.4f * w));
        f.pointer(PointerAction::Move, {x + 2, y});
        CHECK(f.plat.cursor == wb::PlatformBackend::Cursor::ResizeH);
        f.pointer(PointerAction::Down, {x + 2, y});
        f.pointer(PointerAction::Move, {x + 2 + sign * 50, y});
        CHECK(close(f.divider(), x + sign * 50));  // the names are wider
        CHECK(f.grid.nameFraction() == Approx(0.4 + 50 / w).epsilon(0.001));
        // Past the widest, and back.
        f.pointer(PointerAction::Move, {x + 2 + sign * 5000, y});
        CHECK(f.grid.nameFraction() == Approx(0.85));
        f.pointer(PointerAction::Move, {x + 2 - sign * 20, y});
        CHECK(close(f.divider(), x - sign * 20));
        f.pointer(PointerAction::Up, {x + 2 - sign * 20, y});
        f.click({f.divider(), y}, 2);
        CHECK(f.grid.nameFraction() == Approx(0.4));
        // The number is the same in the other direction.
        f.grid.setNameFraction(0.3f);
        f.turn(opposite(d));
        CHECK(f.grid.nameFraction() == Approx(0.3));
        const Rect b = f.row({"speed"}).bounds();
        CHECK(close(startIn(b, f.row({"speed"}).editor()->bounds(), opposite(d)), 0.3f * b.w));
    }
}

TEST_CASE("forms mirror: a divider held over a turn is under the pointer at its next move") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Props f(d);
        const float x = f.divider(), y = f.y();
        f.pointer(PointerAction::Move, {x, y});
        f.pointer(PointerAction::Down, {x, y});
        f.pointer(PointerAction::Move, {x + 30, y});
        CHECK(close(f.divider(), x + 30));
        f.signals.clear();
        f.turn(opposite(d));
        CHECK(f.signals.empty());  // the share is the user's: a turn does not change it
        f.pointer(PointerAction::Move, {x + 31, y});
        CHECK(close(f.divider(), x + 31));
        f.turn(d);
        f.pointer(PointerAction::Move, {x + 10, y});
        CHECK(close(f.divider(), x + 10));
        f.turn(opposite(d));
        f.pointer(PointerAction::Move, {x + 12, y});
        f.pointer(PointerAction::Up, {x + 12, y});
        CHECK(close(f.divider(), x + 12));
        CHECK(f.plat.cursor == wb::PlatformBackend::Cursor::ResizeH);  // the pointer is still on it
    }
}

TEST_CASE("forms mirror: a divider held over a resize is under the pointer at its next move") {
    Props f(kRtl);
    const float x = f.divider(), y = f.y();
    f.pointer(PointerAction::Down, {x + 2, y});
    f.pointer(PointerAction::Move, {x + 32, y});
    for (const float w : {430.f, 610.f, 520.5f}) {
        CAPTURE(w);
        f.win.resize({w, 560});
        f.ctx.update(0);
        f.pointer(PointerAction::Move, {x + 33, y});
        CHECK(close(f.divider(), x + 31));
        f.pointer(PointerAction::Move, {x + 20, y});
        CHECK(close(f.divider(), x + 18));
    }
}

TEST_CASE("forms mirror: a divider held while one side of its grid moves is under the pointer at its next move") {
    // Only the left side, so the width; then both sides as far, so not the width; then only the right side.
    Props f(kRtl);
    auto& col = dynamic_cast<wb::Column&>(*f.grid.parent());
    const float x = f.divider(), y = f.y();
    f.pointer(PointerAction::Down, {x + 2, y});
    f.pointer(PointerAction::Move, {x + 12, y});
    for (const Insets pad : {Insets{30, 10, 60, 6}, Insets{50, 10, 40, 6}, Insets{20, 10, 40, 6}}) {
        const Rect before = f.row({"speed"}).bounds();
        col.setPadding(pad);
        f.ctx.update(0);
        CHECK_FALSE(near(f.row({"speed"}).bounds(), before));
        f.pointer(PointerAction::Move, {x + 22, y});
        CHECK(close(f.divider(), x + 20));
        f.pointer(PointerAction::Move, {x + 7, y});
        CHECK(close(f.divider(), x + 5));
    }
}

TEST_CASE("forms mirror: a turn under a pointer that rests on the divider gives the plain cursor back") {
    for (const LayoutDirection d : kBoth) {
        Props f(d);
        f.pointer(PointerAction::Move, {f.divider(), f.y()});
        REQUIRE(f.plat.cursor == wb::PlatformBackend::Cursor::ResizeH);
        f.turn(opposite(d));
        CHECK(f.plat.cursor == wb::PlatformBackend::Cursor::Arrow);
        f.pointer(PointerAction::Move, {f.divider(), f.y()});
        CHECK(f.plat.cursor == wb::PlatformBackend::Cursor::ResizeH);
    }
}

TEST_CASE("forms mirror: the arrows of rows and categories point to the end while closed and down while open") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Props f(d);
        wb::PropertyRow& inner = f.row({"inner"});
        const Rect b = inner.bounds();
        const auto place = [&](Rect a) { return startIn(b, a, d) + a.w * 0.5f; };
        CHECK(f.points(kArrow, b) == 0);
        CHECK(close(place(f.arrow(inner)), kRowPad.left + 6, 0.1f));
        f.click(f.arrow(inner).center());
        CHECK_FALSE(inner.expanded());
        CHECK(f.points(kArrow, inner.bounds()) == (d == kRtl ? -1 : 1));
        CHECK(close(place(f.arrow(inner)), kRowPad.left + 6, 1));

        wb::PropertyCategory& more = *f.grid.category("More");
        CHECK(f.points(kSegment, more.bounds()) == 0);
        f.click(more.bounds().center());
        CHECK_FALSE(more.expanded());
        CHECK(f.points(kSegment, more.bounds()) == (d == kRtl ? -1 : 1));
        CHECK(close(place(*f.drawn(kSegment, more.bounds())), kCategoryPad.left + 6, 1));
    }
}

TEST_CASE("forms mirror: in a property grid Left opens a branch or category and Right closes it") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Props f(d);
        const Key open = d == kRtl ? Key::Left : Key::Right, shut = d == kRtl ? Key::Right : Key::Left;
        wb::PropertyRow& inner = f.row({"inner"});
        f.focus(inner);
        f.key(open);  // open already
        CHECK(inner.expanded());
        f.focus(inner);
        f.key(shut);
        CHECK_FALSE(inner.expanded());
        CHECK(inner.hasFocus());
        f.key(open);
        CHECK(inner.expanded());
        wb::PropertyCategory& more = *f.grid.category("More");
        f.focus(more);
        f.key(shut);
        CHECK_FALSE(more.expanded());
        f.key(open);
        CHECK(more.expanded());
    }
}

TEST_CASE("forms mirror: an array's button is at the end and its elements are moved by their grips") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Props f(d);
        const Rect b = f.row({"tags"}).bounds();
        const std::optional<Rect> grip = f.row({"tags", "0"}).grip();
        REQUIRE(grip);
        CHECK(close(startIn(b, *grip, d), kRowPad.left));
        CHECK(close(startIn(b, f.row({"tags", "0"}).nameLabel()->bounds(), d), kRowPad.left + wb::PropertyGrid::kIndent));
        const auto dotsAt = f.drawn(kGrip, f.row({"tags", "0"}).bounds());
        REQUIRE(dotsAt);
        CHECK(close(dotsAt->center().x, grip->center().x));

        const Rect last = f.row({"tags", "2"}).bounds();
        const float down = last.y + last.h * 0.8f;
        f.pointer(PointerAction::Down, grip->center());
        f.pointer(PointerAction::Move, {grip->center().x, grip->center().y + 12});
        f.pointer(PointerAction::Move, {grip->center().x, down});
        CHECK(f.drawn(kInsert));
        f.pointer(PointerAction::Up, {grip->center().x, down});
        CHECK(f.thing.tags == std::vector<std::string>{"b", "c", "a"});

        wb::Button* plus = nullptr;
        const std::function<void(wb::Widget&)> walk = [&](wb::Widget& w) {
            if (auto* button = dynamic_cast<wb::Button*>(&w); button && button->text() == "+") plus = button;
            for (const auto& c : w.children()) walk(*c);
        };
        walk(f.row({"tags"}));
        REQUIRE(plus != nullptr);
        CHECK(startIn(b, plus->bounds(), d) > 0.4f * b.w + 40);  // after the count
        f.click(plus->bounds().center());
        CHECK(f.thing.tags.size() == 4);
    }
}

TEST_CASE("forms mirror: a property edited over a turn keeps what was typed") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Props f(d);
        auto& name = dynamic_cast<wb::TextField&>(*f.row({"name"}).editor());
        f.focus(name);
        name.selectAll();
        f.type("Bo");
        f.turn(opposite(d));
        CHECK(name.text() == "Bo");
        CHECK(name.hasFocus());
        f.type("b");
        f.key(Key::Enter);
        CHECK(f.thing.name == "Bob");
        auto& x = dynamic_cast<wb::NumberField&>(*f.row({"inner", "place"}).editor()->children()[1]);
        f.focus(x);
        x.selectAll();
        f.type("4");
        f.turn(d);
        f.type("2");
        f.key(Key::Enter);
        CHECK(f.thing.place.v[1] == 42);
        // A refusal's text stands under the value.
        f.focus(name);
        name.selectAll();
        f.type("bad");
        f.key(Key::Enter);
        const auto rowParts = f.row({"name"}).children();
        const Rect note = rowParts.back()->bounds(), b = f.row({"name"}).bounds();
        CHECK(note.y > name.bounds().y);
        CHECK(close(startIn(b, note, d), 0.4f * b.w));
    }
}

TEST_CASE("forms mirror: the list of a property's flags lines up with its button") {
    Twins<Props> t;
    wb::Widget& button = *t.l.row({"flags"}).editor();
    t.click(button.bounds().center());
    t.same("open");
    const Rect b = t.r.row({"flags"}).editor()->bounds();
    bool found = false;
    for (const auto& c : t.r.win.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->isOpen()) {
            found = true;
            CHECK(close(rightOf(p->bounds()), rightOf(b)));
        }
    CHECK(found);
}

TEST_CASE("forms mirror: long names of both scripts are cut inside the name column") {
    for (const LayoutDirection d : kBoth)
        for (const bool hebrew : {false, true}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(hebrew);
            Base f(d, {300, 200});
            auto& grid = f.win.root().add<wb::Column>().add<wb::PropertyGrid>();
            std::string value = "v";
            PropertyDesc p = leaf("p", PropertyType::String, value);
            for (int i = 0; i < 9; ++i) p.label += hebrew ? kHebrew + " " : "a word ";
            wb::PropertySet set;
            set.objects = 1;
            set.properties = {p};
            grid.setProperties(std::move(set));
            f.ctx.update(0);
            const wb::PropertyRow& row = *grid.rowFor(Path{"p"});
            const Rect b = row.bounds(), at = row.nameLabel()->bounds();
            CHECK(close(startIn(b, at, d), kRowPad.left));
            CHECK(startIn(b, at, d) + at.w <= 0.4f * b.w);
            CHECK(at.w > 60);
        }
}
