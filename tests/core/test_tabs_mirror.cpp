// Tab bars and toolbars in a right-to-left layout: that their places, presses, drags and menus are the
// reflection of the left-to-right ones over random use, and what the mirror test (test_mirror.cpp) does not
// compare: which way an arrow points, switches of the direction under way and a held tab over a resize.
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
#include <utility>
#include <vector>

#include "mirror.hpp"
#include "test_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

using doctest::Approx;
using wb::Color;
using wb::GamepadButton;
using wb::Insets;
using wb::Key;
using wb::LayoutDirection;
using wb::Modifiers;
using wb::Orientation;
using wb::PointerAction;
using wb::PointerType;
using wb::Rect;
using wb::Vec2;
using wb::WidgetState;

constexpr LayoutDirection kLtr = LayoutDirection::LeftToRight, kRtl = LayoutDirection::RightToLeft;
constexpr LayoutDirection kBoth[] = {kLtr, kRtl};
// Colours that only the part they are for has.
constexpr Color kHeld{31, 202, 41, 255}, kHover{71, 11, 91, 255}, kCurrent{41, 51, 191, 255}, kClose{201, 11, 21, 255},
    kBar{211, 201, 31, 255}, kInsert{61, 203, 199, 255}, kChevron{99, 33, 177, 255};
constexpr Insets kTabPad{18, 3, 6, 4};
constexpr wb::TextureId kIcon{77};
constexpr Modifiers kCtrl{.ctrl = true};

bool close(float a, float b, float by = 0.02f) { return std::abs(a - b) <= by; }
bool near(Rect a, Rect b, float by = 0.02f) {
    return close(a.x, b.x, by) && close(a.y, b.y, by) && close(a.w, b.w, by) && close(a.h, b.h, by);
}
std::string show(Rect r) {
    return "{" + std::to_string(r.x) + ", " + std::to_string(r.y) + ", " + std::to_string(r.w) + ", " +
           std::to_string(r.h) + "}";
}
LayoutDirection opposite(LayoutDirection d) { return d == kRtl ? kLtr : kRtl; }

// A window with a theme whose parts have colours of their own.
struct Base {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;

    Base(LayoutDirection d, wb::Size size) : win(ctx.createWindow({.size = size})) {
        ctx.setPlatform(&plat);
        ctx.setAppleModifiers(false);
        ctx.setReducedMotionOverride(true);
        auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
        theme->rule({"TabBar", "", {}, "tab"}, {.padding = kTabPad});
        theme->rule({"TabBar", "", WidgetState::Hovered, "tab"}, {.background = kHover});
        theme->rule({"TabBar", "", WidgetState::Checked, "tab"}, {.background = kCurrent});
        for (const wb::WidgetStates s : {wb::WidgetStates(WidgetState::Pressed), WidgetState::Pressed | WidgetState::Checked})
            theme->rule({"TabBar", "", s, "tab"}, {.background = kHeld, .backgroundMix = wb::ColorMix{}});
        theme->rule({"TabBar", "", {}, "close"}, {.background = kClose});
        theme->rule({"TabBar", "", {}, "indicator"}, {.background = kBar});
        theme->rule({"TabBar", "", {}, "insert"}, {.background = kInsert});
        theme->rule({"TabBar", "", {}, "overflow"}, {.foreground = kChevron});
        theme->rule({"Toolbar"}, {.padding = Insets{9, 3, 4, 2}});
        theme->rule({"ToolbarOverflow"}, {.foreground = kChevron});
        ctx.setTheme(theme);
        ctx.setLayoutDirection(d);
    }
    ~Base() { ctx.setPlatform(nullptr); }

    float width() const { return win.layoutSize().w; }
    void pointer(PointerAction a, Vec2 p, PointerType t = PointerType::Mouse, int button = 0, int clicks = 1) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p * ctx.userScale(), button, 1, a == PointerAction::Down ? clicks : 0});
        ctx.update(0);
    }
    void click(Vec2 p, int button = 0, int clicks = 1) {
        ctx.update(1);
        for (int i = 1; i <= clicks; ++i) {
            pointer(PointerAction::Down, p, PointerType::Mouse, button, i);
            pointer(PointerAction::Up, p, PointerType::Mouse, button);
        }
    }
    void wheel(Vec2 p, Vec2 d) {
        ctx.queueEvent(win.id(), wb::ScrollEvent{p * ctx.userScale(), d});
        ctx.update(0);
    }
    void key(Key k, Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        ctx.update(0);
    }
    void pad(GamepadButton b) {
        ctx.queueEvent(win.id(), wb::GamepadEvent{b, true});
        ctx.queueEvent(win.id(), wb::GamepadEvent{b, false});
        ctx.update(0);
    }
    void turn(LayoutDirection d) {
        ctx.setLayoutDirection(d);
        ctx.update(0);
    }
    // The vertices of what is drawn in one colour, or with one texture, in layout units. Triangles beside
    // their clip do not count: whether a tab that only touches the strip's edge is drawn is a matter of rounding.
    std::vector<Vec2> points(Color c) {
        return pointsOf([&](const wb::Vertex& v, wb::TextureId) { return v.color == c.packABGR(); });
    }
    std::vector<Vec2> points(wb::TextureId t) {
        return pointsOf([&](const wb::Vertex&, wb::TextureId of) { return of == t; });
    }
    std::vector<Vec2> pointsOf(const std::function<bool(const wb::Vertex&, wb::TextureId)>& takes) {
        const wb::DrawList& dl = ctx.paintWindow(win);
        std::vector<Vec2> out;
        for (const wb::DrawCmd& c : dl.commands)
            for (std::uint32_t i = c.indexOffset; i + 2 < c.indexOffset + c.indexCount; i += 3) {
                const wb::Vertex* const v[] = {&dl.vertices[dl.indices[i]], &dl.vertices[dl.indices[i + 1]],
                                               &dl.vertices[dl.indices[i + 2]]};
                const auto [first, last] = std::minmax({v[0]->pos.x, v[1]->pos.x, v[2]->pos.x});
                if (!takes(*v[0], c.texture) || last < c.clip.x + 0.1f || first > c.clip.x + c.clip.w - 0.1f) continue;
                for (const wb::Vertex* at : v) out.push_back(at->pos * (1 / ctx.userScale()));
            }
        return out;
    }
    template <class What>
    std::optional<Rect> drawn(What what) {
        const std::vector<Vec2> at = points(what);
        if (at.empty()) return std::nullopt;
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (const Vec2 p : at) x0 = std::min(x0, p.x), y0 = std::min(y0, p.y), x1 = std::max(x1, p.x), y1 = std::max(y1, p.y);
        return Rect{x0, y0, x1 - x0, y1 - y0};
    }
};

struct TabSetup {
    std::vector<std::string> titles{"One", "The second", "3", "Number four"};
    wb::Size window{640, 200};
    bool extras = true;  // some tabs with an icon, some with a close button
};

wb::TabInfo tabOf(std::string title, std::size_t i, bool extras) {
    wb::TabInfo t{.text = std::move(title)};
    if (extras && i % 3 == 1) t.icon = wb::Icon{.texture = kIcon, .size = {16, 16}, .monochrome = false};
    if (extras && i % 2 == 0) t.closable = true;
    return t;
}
std::vector<std::string> titles(std::size_t n) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < n; ++i) out.push_back("Tab " + std::to_string(i) + std::string(i % 4, 'x'));
    return out;
}

// A tab bar as wide as its window.
struct Tabs : Base {
    wb::TabBar& bar;
    std::vector<std::string> said;

    explicit Tabs(LayoutDirection d, const TabSetup& s = {}) : Base(d, s.window), bar(win.root().add<wb::Column>().add<wb::TabBar>()) {
        for (std::size_t i = 0; i < s.titles.size(); ++i) bar.addTab(tabOf(s.titles[i], i, s.extras));
        const auto say = [this](std::string what, std::size_t i) { said.push_back(what + " " + std::to_string(i)); };
        bar.onCurrentChanged([say](std::optional<std::size_t> i) { say("current", i.value_or(999)); });
        bar.onTabMoved([say](std::size_t a, std::size_t b) { say("moved " + std::to_string(a) + " to", b); });
        bar.onCloseRequested([say](std::size_t i) { say("close", i); });
        bar.onTabDoubleClicked([say](std::size_t i) { say("double", i); });
        ctx.update(0);
    }
    bool right() const { return bar.layoutDirection() == kRtl; }
    float y() const { return bar.bounds().center().y; }
    // Where a tab starts and ends, in reading order.
    float start(std::size_t i) const { return right() ? bar.tabRect(i).x + bar.tabRect(i).w : bar.tabRect(i).x; }
    float end(std::size_t i) const { return right() ? bar.tabRect(i).x : bar.tabRect(i).x + bar.tabRect(i).w; }
    Vec2 at(float x) const { return {x, y()}; }
    std::string order() const {
        std::string out;
        for (std::size_t i = 0; i < bar.count(); ++i) out += bar.tab(i).text + "|";
        return out;
    }
};

// The same done to a bar left to right and, reflected, to one right to left. Everything is given as for left
// to right.
struct Twins {
    Tabs l, r;
    explicit Twins(const TabSetup& s = {}) : l(kLtr, s), r(kRtl, s) {}

    Rect across(Rect a) const { return wb::detail::mirrorIn({0, 0, l.width(), 0}, a); }
    Vec2 across(Vec2 p) const { return {l.width() - p.x, p.y}; }
    void both(const std::function<void(Tabs&)>& f) {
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
    void click(Vec2 p, int button = 0, int clicks = 1) {
        l.click(p, button, clicks);
        r.click(across(p), button, clicks);
    }
    void key(Key k, Modifiers m = {}) {
        l.key(k, m);
        r.key(wb::detail::sided(k, true), m);
    }
    void same(const std::string& when) {
        CAPTURE(when);
        CHECK(close(l.bar.scrollOffset(), r.bar.scrollOffset()));
        CHECK(l.bar.current() == r.bar.current());
        CHECK(l.bar.overflowing() == r.bar.overflowing());
        CHECK(l.said == r.said);
        CHECK(l.order() == r.order());
        CHECK(near(across(l.bar.stripRect()), r.bar.stripRect()));
        for (std::size_t i = 0; i < l.bar.count(); ++i) {
            CAPTURE(i);
            const Rect want = across(l.bar.tabRect(i)), have = r.bar.tabRect(i);
            CHECK_MESSAGE(near(want, have), show(have) << ", not " << show(want));
        }
        for (float x = 3.3719f; x < l.width(); x += 17) {
            CAPTURE(x);
            CHECK(l.bar.tabAt(l.at(x)) == r.bar.tabAt(across(l.at(x))));
            CHECK(l.bar.insertionIndexAt(l.at(x)) == r.bar.insertionIndexAt(across(l.at(x))));
        }
        const float pixel = l.ctx.userScale() == 1 ? 0.05f : 1.1f / l.ctx.userScale();
        const auto compare = [&](auto what, const char* name) {
            CAPTURE(name);
            const auto a = l.drawn(what), b = r.drawn(what);
            REQUIRE(a.has_value() == b.has_value());
            if (a) CHECK_MESSAGE(near(across(*a), *b, pixel), show(across(*a)) << " against " << show(*b));
        };
        compare(kHeld, "the held tab");
        compare(kHover, "the hovered tab");
        compare(kCurrent, "the current tab");
        compare(kClose, "the close buttons");
        compare(kBar, "the current tab's bar");
        compare(kInsert, "the insert caret");
        compare(kChevron, "the overflow chevron");
        compare(kIcon, "the icons");
    }
};

// A part of a unit, another one each time: the way between two such points is no whole number, or rounding would
// say on which side of a limit it is.
float partOfUnit(std::mt19937& rng) { return 0.05f + static_cast<float>(rng() % 89989) / 100000; }

void useAtRandom(float scale, unsigned seeds) {
    for (unsigned seed = 0; seed < seeds; ++seed) {
        CAPTURE(seed);
        std::mt19937 rng(seed);
        Twins t({.titles = titles(seed % 3 == 0 ? 4 : seed % 3 == 1 ? 8 : 15)});
        t.both([&](Tabs& f) { f.ctx.setUserScale(scale); });
        t.same("at first");
        std::size_t made = 100;
        // Never on an edge: a box holds its left edge, and not the right one, its reflection.
        const auto spot = [&] {
            const float x = std::floor((static_cast<float>(rng() % 997) + 0.37f) / 998 * t.l.width());
            return t.l.at(x + partOfUnit(rng));
        };
        for (int step = 0; step < 70; ++step) {
            const unsigned what = rng() % 15;
            const std::string name = "step " + std::to_string(step) + " of kind " + std::to_string(what);
            const Vec2 p = spot(), q = spot();
            const std::size_t n = t.l.bar.count(), i = n ? rng() % n : 0, j = n ? rng() % n : 0;
            const auto amount = static_cast<float>(rng() % 400);
            switch (what) {
            case 0: t.click(p); break;
            case 1: t.click(p, 1); break;
            case 2: t.click(p, 0, 2); break;
            case 3: case 4: case 5: {
                const PointerType kind = what == 5 ? PointerType::Touch : PointerType::Mouse;
                t.wait(1);
                t.pointer(PointerAction::Down, p, kind);
                if (what == 5) t.wait(rng() % 2 ? 1 : 0.01);
                t.pointer(PointerAction::Move, {(p.x + q.x) * 0.5f, p.y}, kind);
                t.same(name + ", half way");
                t.pointer(PointerAction::Move, q, kind);
                for (int k = 0; k < 6; ++k) t.wait(0.02);
                t.same(name + ", held");
                if (rng() % 5 == 0) t.key(Key::Escape);
                t.pointer(PointerAction::Up, q, kind);
                break;
            }
            case 6: {
                const Vec2 d{static_cast<float>(rng() % 5) - 2, static_cast<float>(rng() % 5) - 2};
                t.l.wheel(p, d);
                t.r.wheel(t.across(p), {-d.x, d.y});
                t.pointer(PointerAction::Move, p);
                break;
            }
            case 7: {
                const Key keys[] = {Key::Left, Key::Right, Key::Home, Key::End, Key::Delete};
                t.both([](Tabs& f) { f.bar.focus(); });
                t.key(keys[rng() % std::size(keys)]);
                break;
            }
            case 8: {
                const GamepadButton b = rng() % 2 ? GamepadButton::LeftShoulder : GamepadButton::RightShoulder;
                t.both([](Tabs& f) { f.bar.focus(); });
                t.l.pad(b);
                t.r.pad(wb::detail::sided(b, true));
                break;
            }
            case 9: t.both([&](Tabs& f) { f.bar.insertTab(i, tabOf("new " + std::to_string(made), made, true)); }), ++made; break;
            case 10: if (n > 2) t.both([&](Tabs& f) { f.bar.removeTab(i); }); break;
            case 11: t.both([&](Tabs& f) { f.bar.moveTab(i, j); }); break;
            case 12:
                t.key(Key::Escape);  // an open overflow menu goes along with its button right to left only
                t.both([&](Tabs& f) { f.win.resize({180 + amount, 200}); });
                t.pointer(PointerAction::Move, {5, 195});  // the pointer stays where it was, which is no reflection now
                break;
            case 13: t.both([&](Tabs& f) {
                         f.bar.setInsertIndicator(amount < 80 ? std::nullopt : std::optional(amount < 160 ? n : i));
                     });
                     break;
            default: t.both([&](Tabs& f) { f.bar.setCurrent(j); }); break;
            }
            t.same(name);
        }
    }
}

}  // namespace

// --- tab bars: everything at once ---

TEST_CASE("tabs mirror: a bar used at random is the reflection") { useAtRandom(1, 8); }
TEST_CASE("tabs mirror: a bar at fractional scales used at random") {
    useAtRandom(1.25f, 4);
    useAtRandom(1.5f, 4);
}

// --- tab bars: places ---

TEST_CASE("tabs mirror: the first tab is at the right and its close button at its left") {
    Tabs f(kRtl);
    REQUIRE_FALSE(f.bar.overflowing());
    float x = 640;
    for (std::size_t i = 0; i < 4; ++i) {
        CAPTURE(i);
        CHECK(f.start(i) == Approx(x));
        x = f.end(i);
        CHECK(f.bar.tabAt(f.bar.tabRect(i).center()) == i);
    }
    // Tab 2 closes: the padding's right side is the end's.
    const Rect last = f.bar.tabRect(2);
    f.click({last.x + kTabPad.right + 8, f.y()});
    CHECK(f.said == std::vector<std::string>{"close 2"});
    f.said.clear();
    f.click({last.x + last.w - 8, f.y()});
    CHECK(f.said == std::vector<std::string>{"current 2"});
    // Tab 1's icon is before its text.
    const auto icon = f.drawn(kIcon);
    REQUIRE(icon);
    CHECK(icon->x + icon->w == Approx(f.start(1) - kTabPad.left));
    // Dropped right of the first tab it is the first, left of the last it is the last.
    CHECK(f.bar.insertionIndexAt(f.at(639)) == 0);
    CHECK(f.bar.insertionIndexAt(f.at(1)) == 4);
    CHECK(f.bar.insertionIndexAt(f.at(f.end(1) + 1)) == 2);
    for (const std::size_t i : {std::size_t{0}, std::size_t{2}, std::size_t{4}}) {
        f.bar.setInsertIndicator(i);
        const auto caret = f.drawn(kInsert);
        REQUIRE(caret);
        CHECK(std::abs(caret->center().x - (i == 0 ? 639 : i == 4 ? f.end(3) : f.start(2))) <= 1);
    }
}

TEST_CASE("tabs mirror: an overflowing strip starts at the right and the wheel goes on from there") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Tabs f(d, {.titles = titles(20), .window = {400, 200}});
        REQUIRE(f.bar.overflowing());
        CHECK(near(f.bar.stripRect(), {d == kRtl ? 24.f : 0.f, 0, 376, f.bar.bounds().h}));
        const auto chevron = f.drawn(kChevron);
        REQUIRE(chevron);
        CHECK(chevron->center().x == Approx(d == kRtl ? 12 : 388));
        CHECK(f.start(0) == Approx(d == kRtl ? 400 : 0));
        f.wheel({200, f.y()}, {0, -1});  // down: on
        const float line = f.bar.scrollOffset();
        CHECK(line > 0);
        f.wheel({200, f.y()}, {d == kRtl ? -1.f : 1.f, 0});  // towards the end
        CHECK(f.bar.scrollOffset() == Approx(2 * line));
        f.wheel({200, f.y()}, {d == kRtl ? 5.f : -5.f, 0});
        CHECK(f.bar.scrollOffset() == 0);
        // The current tab is shown, whole.
        for (const std::size_t i : {std::size_t{19}, std::size_t{0}, std::size_t{10}}) {
            CAPTURE(i);
            f.bar.setCurrent(i);
            const Rect s = f.bar.stripRect(), t = f.bar.tabRect(i);
            CHECK(t.x >= s.x - 0.01f);
            CHECK(t.x + t.w <= s.x + s.w + 0.01f);
        }
        // Narrower and wider, it stays shown and the strip hangs from its start.
        for (const float w : {331.f, 260.5f, 90.f, 500.f}) {
            CAPTURE(w);
            f.win.resize({w, 200});
            f.ctx.update(0);
            const Rect s = f.bar.stripRect(), t = f.bar.tabRect(10);
            CHECK(t.x >= s.x - 0.02f);
            CHECK(t.x + t.w <= s.x + s.w + 0.02f);
            CHECK(f.start(0) == Approx(d == kRtl ? w + f.bar.scrollOffset() : -f.bar.scrollOffset()));
        }
    }
}

TEST_CASE("tabs mirror: a bar narrower than one tab, or than its chevron") {
    for (const float w : {70.f, 40.f, 20.f}) {
        CAPTURE(w);
        Twins t({.titles = titles(5), .window = {w, 200}});
        t.same("narrow");
        t.both([](Tabs& f) { f.bar.setCurrent(3); });
        t.same("another current");
        t.both([](Tabs& f) { f.bar.setInsertIndicator(5); });
        t.same("the insert caret");
    }
}

TEST_CASE("tabs mirror: long titles of both scripts are cut inside their tab, before the close button") {
    std::string hebrew;
    for (int i = 0; i < 12; ++i) hebrew += "\xD7\x90\xD7\x91\xD7\x92 ";
    const TabSetup s{.titles = {std::string("A long title in English that does not fit"), "b", hebrew, "c"}, .window = {500, 200}};
    Twins t(s);
    t.same("long titles");
    for (Tabs* f : {&t.l, &t.r}) {
        CAPTURE(f->right());
        // Glyphs are all that is drawn in the tab's text colour.
        const Color ink = f->ctx.theme().resolve("TabBar", "", {}, "tab").foreground;
        for (const Vec2 p : f->points(ink)) {
            const auto i = f->bar.tabAt({std::clamp(p.x, 0.5f, 499.5f), f->y()});
            REQUIRE(i);
            const Rect in = f->bar.tabRect(*i).inset(wb::detail::sided(kTabPad, f->right()));
            CHECK(p.x >= in.x - 1);
            CHECK(p.x <= in.x + in.w + 1);
        }
    }
}

// --- the overflow menu ---

namespace {
std::vector<std::string> itemsOf(const wb::Menu& m) {
    std::vector<std::string> out;
    for (const auto& c : m.children()[0]->children())
        if (auto* it = dynamic_cast<const wb::MenuItem*>(c.get())) out.push_back(it->text());
    return out;
}
}  // namespace

TEST_CASE("tabs mirror: the overflow menu lists the tabs in order and stands below its button") {
    for (const bool inset : {false, true})
        for (const LayoutDirection d : kBoth) {
            CAPTURE(inset);
            CAPTURE(static_cast<int>(d));
            const float window = inset ? 900.f : 400.f;
            Tabs f(d, {.titles = titles(12), .window = {window, 500}, .extras = false});
            if (inset) {  // with room beside the bar at both sides
                f.bar.layout().preferred.w = 180;
                f.bar.layout().crossAlign = wb::Align::Center;
                f.bar.invalidateLayout();
                f.ctx.update(0);
            }
            const Rect b = f.bar.bounds();
            CHECK(b.w == Approx(inset ? 180 : 400));
            const Vec2 button{d == kRtl ? b.x + 12 : b.x + b.w - 12, f.y()};
            f.click(button);
            REQUIRE(f.bar.overflowMenu());
            REQUIRE(f.bar.overflowMenu()->isOpen());
            CHECK(itemsOf(*f.bar.overflowMenu()) == titles(12));
            const Rect m = f.bar.overflowMenu()->bounds();
            CHECK(m.y >= b.y + b.h - 1.01f);  // under the button, not on it
            CHECK(m.x >= 0);
            CHECK(m.x + m.w <= window);
            // With room it goes on from the button's end corner, without it is back from there.
            const float corner = d == kRtl ? b.x : b.x + b.w;
            CHECK((inset == (d == kRtl) ? m.x + m.w : m.x) == Approx(corner));
            // The seventh of its items selects the seventh tab.
            f.click(f.bar.overflowMenu()->children()[0]->children()[6]->bounds().center());
            CHECK(f.said == std::vector<std::string>{"current 6"});
        }
}

TEST_CASE("tabs mirror: an open overflow menu follows its button when the direction changes") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        const TabSetup s{.titles = titles(12), .window = {400, 500}};
        Tabs f(d, s), fresh(opposite(d), s);
        f.click(f.at(d == kRtl ? 12.f : 388.f));
        fresh.click(fresh.at(d == kRtl ? 388.f : 12.f));
        REQUIRE(f.bar.overflowMenu());
        REQUIRE(fresh.bar.overflowMenu());
        CHECK(f.bar.overflowMenu()->isOpen());
        f.turn(opposite(d));
        CHECK(f.bar.overflowMenu()->isOpen());
        CHECK(near(f.bar.overflowMenu()->bounds(), fresh.bar.overflowMenu()->bounds()));
    }
}

TEST_CASE("tabs mirror: an open overflow menu goes along when a resized window moves its button") {
    const auto narrow = [](Tabs& f) {  // a bar of 180 at the side where the layout starts
        f.bar.layout().preferred.w = 180;
        f.bar.layout().crossAlign = wb::Align::Start;
        f.bar.invalidateLayout();
        f.ctx.update(0);
    };
    const auto open = [](Tabs& f) {
        const Rect b = f.bar.bounds();
        f.click(f.at(f.right() ? b.x + 12 : b.x + b.w - 12));
        REQUIRE(f.bar.overflowMenu());
        REQUIRE(f.bar.overflowMenu()->isOpen());
    };
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Tabs f(d, {.titles = titles(12), .window = {900, 500}});
        narrow(f);
        open(f);
        const wb::Menu& menu = *f.bar.overflowMenu();
        for (int i = 0; i < 3; ++i) f.key(Key::Down);
        const wb::Widget* const marked = f.win.focusedWidget();
        REQUIRE(dynamic_cast<const wb::MenuItem*>(marked));
        for (const float w : {700.f, 1000.f, 431.5f, 250.f, 900.f}) {
            CAPTURE(w);
            f.win.resize({w, 500});
            f.ctx.update(0);
            Tabs fresh(d, {.titles = titles(12), .window = {w, 500}});
            narrow(fresh);
            open(fresh);
            CHECK(menu.isOpen());
            CHECK_MESSAGE(near(menu.bounds(), fresh.bar.overflowMenu()->bounds()),
                          show(menu.bounds()) << ", not " << show(fresh.bar.overflowMenu()->bounds()));
            CHECK(f.win.focusedWidget() == marked);
        }
        // Moved by something else than the window: a margin.
        f.bar.layout().margin.left = 60;
        f.bar.invalidateLayout();
        f.ctx.update(0);
        const Rect m = menu.bounds(), b = f.bar.bounds();
        CHECK((d == kRtl ? b.x + b.w : b.x) == Approx(d == kRtl ? 840 : 60));
        if (d == kRtl) CHECK(m.x + m.w == Approx(b.x));
        else CHECK(m.x == Approx(180));  // it stays, as ever left to right
        // All tabs fit again: the menu stays at the bar's end.
        while (f.bar.count() > 2) f.bar.removeTab(2);
        f.win.resize({800, 500});
        f.ctx.update(0);
        CHECK_FALSE(f.bar.overflowing());
        CHECK(menu.isOpen());
        if (d == kRtl) CHECK(menu.bounds().x + menu.bounds().w == Approx(f.bar.bounds().x));
        CHECK(menu.bounds().y == Approx(m.y));
        CHECK(f.win.focusedWidget() == marked);
    }
}

// --- keys and shoulders ---

TEST_CASE("tabs mirror: Left goes to the next tab and Home to the first") {
    Tabs f(kRtl);
    f.bar.focus();
    const auto after = [&](auto press) {
        press();
        return f.bar.current().value_or(99);
    };
    CHECK(after([&] { f.key(Key::Left); }) == 1);
    CHECK(after([&] { f.key(Key::Left); }) == 2);
    CHECK(after([&] { f.key(Key::Right); }) == 1);
    CHECK(after([&] { f.key(Key::End); }) == 3);
    CHECK(after([&] { f.key(Key::Left); }) == 0);  // round
    CHECK(after([&] { f.key(Key::Right); }) == 3);
    CHECK(after([&] { f.key(Key::Home); }) == 0);
    CHECK(after([&] { f.pad(GamepadButton::LeftShoulder); }) == 1);
    CHECK(after([&] { f.pad(GamepadButton::RightShoulder); }) == 0);
}

TEST_CASE("tabs mirror: the context menu key opens the menu at the tab's starting corner") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Tabs f(d);
        auto& menu = f.win.overlay().add<wb::Menu>();
        menu.addAction("Close", [] {});
        f.bar.setContextMenu(&menu);
        f.bar.setCurrent(1);
        f.bar.focus();
        f.key(Key::Menu);
        REQUIRE(menu.isOpen());
        const Rect m = menu.bounds();
        CHECK((d == kRtl ? m.x + m.w : m.x) == Approx(f.start(1)));
    }
}

TEST_CASE("tabs mirror: in a TabView the shoulders go as they point and Ctrl+Tab stays the next page") {
    for (const LayoutDirection d : kBoth)
        for (const bool own : {false, true}) {  // the direction is the window's, or the bar's own
            CAPTURE(static_cast<int>(d));
            CAPTURE(own);
            Base f(own ? opposite(d) : d, {400, 300});
            auto& view = f.win.root().add<wb::TabView>();
            for (const char* name : {"a", "b", "c"}) view.addPage<wb::Button>({.text = name}, name);
            if (own) view.bar().setLayoutDirection(d);
            f.ctx.update(0);
            const GamepadButton on = d == kRtl ? GamepadButton::LeftShoulder : GamepadButton::RightShoulder;
            const GamepadButton back = d == kRtl ? GamepadButton::RightShoulder : GamepadButton::LeftShoulder;
            for (const bool inPage : {true, false}) {
                CAPTURE(inPage);
                view.setCurrent(0);
                f.ctx.update(0);
                if (inPage) view.page(0)->focus();
                else view.bar().focus();
                const auto now = [&] { return view.current().value_or(99); };
                f.pad(on);
                CHECK(now() == 1);
                f.pad(back);
                CHECK(now() == 0);
                f.pad(back);
                CHECK(now() == 2);
                f.pad(on);
                CHECK(now() == 0);
                f.key(Key::Tab, kCtrl);
                CHECK(now() == 1);
                f.key(Key::PageDown, kCtrl);
                CHECK(now() == 2);
                f.key(Key::PageUp, kCtrl);
                CHECK(now() == 1);
                f.key(Key::Tab, {.shift = true, .ctrl = true});
                CHECK(now() == 0);
            }
            view.bar().focus();
            f.key(d == kRtl ? Key::Left : Key::Right);
            CHECK(view.current() == std::size_t{1});
        }
}

TEST_CASE("tabs mirror: the arrows and the shoulders pass over a disabled tab the way they point") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Base f(d, {400, 300});
        auto& bar = f.win.root().add<wb::TabBar>();
        for (const char* name : {"a", "b", "c", "d"}) bar.addTab({.text = name});
        bar.setTab(1, {.text = "b", .enabled = false});
        f.ctx.update(0);
        bar.focus();
        const auto now = [&] { return bar.current().value_or(99); };
        f.key(d == kRtl ? Key::Left : Key::Right);
        CHECK(now() == 2);
        f.key(d == kRtl ? Key::Right : Key::Left);
        CHECK(now() == 0);
        f.pad(d == kRtl ? GamepadButton::LeftShoulder : GamepadButton::RightShoulder);
        CHECK(now() == 2);
        f.pad(d == kRtl ? GamepadButton::RightShoulder : GamepadButton::LeftShoulder);
        CHECK(now() == 0);
    }
}

// --- dragging a tab ---

TEST_CASE("tabs mirror: dragging a tab opens the gap where the pointer is") {
    Tabs f(kRtl);
    const std::vector<float> before{f.start(0), f.start(1), f.start(2), f.start(3)};
    const float w0 = f.bar.tabRect(0).w;
    const Vec2 grab = f.at(f.start(0) - 20);
    f.ctx.update(1);
    f.pointer(PointerAction::Down, grab);
    for (float x = grab.x - 5; x > 10; x -= 7) {
        CAPTURE(x);
        f.pointer(PointerAction::Move, f.at(x));
        const auto held = f.drawn(kHeld);
        REQUIRE(held);
        const Rect strip = f.bar.stripRect();
        const float want = std::clamp(x + 20, strip.x + w0, strip.x + strip.w);
        CHECK(std::abs(held->x + held->w - want) <= 1);  // held 20 from its start
        // Those whose middle the held tab's middle passed closed up, and the others did not.
        const float middle = x + 20 - w0 * 0.5f;
        for (std::size_t i = 1; i < 4; ++i) {
            CAPTURE(i);
            const bool passed = before[i] - f.bar.tabRect(i).w * 0.5f > middle;
            CHECK(f.start(i) == Approx(passed ? before[i] + w0 : before[i]));
        }
    }
    f.pointer(PointerAction::Up, f.at(10));
    CHECK(f.said == std::vector<std::string>{"moved 0 to 3"});
    CHECK(f.order() == "The second|3|Number four|One|");
    CHECK(f.bar.current() == std::size_t{3});
}

TEST_CASE("tabs mirror: dragging a tab at random gives the order of the reflected drag") {
    for (const std::size_t count : {std::size_t{6}, std::size_t{16}}) {
        CAPTURE(count);
        Twins t({.titles = titles(count)});
        CHECK(t.l.bar.overflowing() == (count == 16));
        std::mt19937 rng(static_cast<unsigned>(count));
        const auto spot = [&] {
            const float x = static_cast<float>(rng() % 720) - 40;
            return t.l.at(x + partOfUnit(rng));
        };
        std::size_t moved = 0;
        for (int i = 0; i < 70; ++i) {
            CAPTURE(i);
            const std::string before = t.l.order();
            Vec2 p = spot();
            p.x = std::clamp(p.x, 1.37f, 638.37f);
            t.wait(1);
            t.pointer(PointerAction::Down, p);
            for (unsigned k = 1 + rng() % 4; k > 0; --k) {
                p = spot();
                t.pointer(PointerAction::Move, p);
                if (rng() % 3 == 0)
                    for (int n = 0; n < 12; ++n) t.wait(1.0 / 60);
                t.same("on its way");
            }
            if (rng() % 8 == 0) t.key(Key::Escape);
            t.pointer(PointerAction::Up, p);
            t.same("dropped");
            moved += t.l.order() != before;
        }
        CHECK(moved > 28);
    }
}

TEST_CASE("tabs mirror: dragging a tab back, or with Escape, moves nothing") {
    Tabs f(kRtl);
    const std::string order = f.order();
    const Vec2 grab = f.bar.tabRect(1).center();
    for (const bool escape : {false, true}) {
        CAPTURE(escape);
        f.ctx.update(1);
        f.pointer(PointerAction::Down, grab);
        f.pointer(PointerAction::Move, f.at(grab.x - 200));
        CHECK(f.start(2) > grab.x);  // it closed up
        if (escape) f.key(Key::Escape);
        else f.pointer(PointerAction::Move, f.at(grab.x - 3));
        CHECK(f.bar.tabRect(1).contains(grab));
        f.pointer(PointerAction::Up, f.at(grab.x - 3));
        CHECK(f.order() == order);
    }
    CHECK(f.said == std::vector<std::string>{"current 1"});
}

TEST_CASE("tabs mirror: dragging a tab at an edge scrolls the strip that way") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Tabs f(d, {.titles = titles(20), .window = {400, 200}});
        const float far = d == kRtl ? 26.f : 374.f, home = d == kRtl ? 398.f : 2.f;
        const Vec2 grab = f.bar.tabRect(1).center();
        f.ctx.update(1);
        f.pointer(PointerAction::Down, grab);
        f.pointer(PointerAction::Move, f.at(far));
        float last = f.bar.scrollOffset();
        for (int i = 0; i < 400; ++i) {
            f.ctx.update(1.0 / 60);
            CHECK(f.bar.scrollOffset() >= last);
            last = f.bar.scrollOffset();
        }
        CHECK(last == Approx(20 * 64 - 376));
        f.pointer(PointerAction::Move, f.at(home));
        for (int i = 0; i < 400; ++i) f.ctx.update(1.0 / 60);
        CHECK(f.bar.scrollOffset() == 0);
        f.pointer(PointerAction::Move, f.at(far));
        for (int i = 0; i < 400; ++i) f.ctx.update(1.0 / 60);
        f.pointer(PointerAction::Up, f.at(far));
        CHECK(f.said == std::vector<std::string>{"current 1", "moved 1 to 19"});
    }
}

TEST_CASE("tabs mirror: dragging a tab off the bar tears it off, with its own index") {
    for (const LayoutDirection d : kBoth)
        for (const bool below : {true, false}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(below);
            Tabs f(d);
            f.bar.setDragOutEnabled(true);
            f.bar.layout().margin = {30, 0, 30, 0};
            f.bar.invalidateLayout();
            f.ctx.update(0);
            std::vector<std::size_t> asked;
            f.bar.onDragStarting([&](std::size_t i, wb::DragData& data, wb::DragOptions&) {
                asked.push_back(i);
                data.setText("test/tab", "x");
            });
            const Vec2 grab = f.bar.tabRect(2).center();
            const float out = d == kRtl ? -1.f : 1.f;
            f.ctx.update(1);
            f.pointer(PointerAction::Down, grab);
            f.pointer(PointerAction::Move, f.at(grab.x + out * 40));
            CHECK(asked.empty());
            const float edge = d == kRtl ? 30.f : 610.f;
            f.pointer(PointerAction::Move, below ? Vec2{grab.x, 120} : f.at(edge + out * 14));
            CHECK(asked == std::vector<std::size_t>{2});
            CHECK(f.ctx.dragActive());
            CHECK(f.start(3) == Approx(f.end(2)));  // the tab is back in its place
            f.key(Key::Escape);
            f.pointer(PointerAction::Up, {grab.x, 120});
            CHECK(f.order() == "One|The second|3|Number four|");
        }
}

TEST_CASE("tabs mirror: a finger's swipe takes the tabs along and a long press drags one") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Tabs f(d, {.titles = titles(20), .window = {400, 200}, .extras = false});
        f.bar.setCurrent(9);
        const float at = f.bar.tabRect(9).x;
        f.pointer(PointerAction::Down, f.at(200), PointerType::Touch);
        for (const float by : {-60.f, 70.f, 30.f}) {
            f.pointer(PointerAction::Move, f.at(200 + by), PointerType::Touch);
            CHECK(f.bar.tabRect(9).x == Approx(at + by));
        }
        f.pointer(PointerAction::Up, f.at(230), PointerType::Touch);
        CHECK(f.said.empty());
        const std::optional<std::size_t> held = f.bar.tabAt(f.at(200));
        REQUIRE(held);
        f.pointer(PointerAction::Down, f.at(200), PointerType::Touch);
        f.ctx.update(1);
        f.pointer(PointerAction::Move, f.at(d == kRtl ? 130.f : 270.f), PointerType::Touch);
        f.pointer(PointerAction::Up, f.at(d == kRtl ? 130.f : 270.f), PointerType::Touch);
        CHECK(f.said == std::vector<std::string>{"moved " + std::to_string(*held) + " to " + std::to_string(*held + 1)});
    }
}

TEST_CASE("tabs mirror: a dragged tab that is closed, or whose bar hides, is let go") {
    for (const LayoutDirection d : kBoth)
        for (const int how : {0, 1, 2}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(how);
            Tabs f(d);
            const float out = d == kRtl ? -1.f : 1.f;
            f.ctx.update(1);
            f.pointer(PointerAction::Down, f.bar.tabRect(1).center());
            f.pointer(PointerAction::Move, f.bar.tabRect(1).center() + Vec2{out * 150, 0});
            if (how == 0) f.bar.removeTab(1);
            else if (how == 1) f.bar.setVisible(false);
            else f.turn(opposite(d)), f.bar.removeTab(1);
            f.ctx.update(0);
            CHECK_FALSE(f.drawn(kHeld));
            f.pointer(PointerAction::Move, {300, 10});
            f.pointer(PointerAction::Up, {300, 10});
            CHECK(f.said == std::vector<std::string>{"current 1"});
        }
}

// --- the direction, or the width, changes under way ---

TEST_CASE("tabs mirror: switching while a tab is dragged keeps it under the pointer") {
    for (const LayoutDirection d : kBoth)
        for (const std::size_t count : {std::size_t{6}, std::size_t{16}})
            for (const float x : {120.f, 320.f, 500.f}) {
                CAPTURE(static_cast<int>(d));
                CAPTURE(count);
                CAPTURE(x);
                Tabs f(d, {.titles = titles(count)});
                if (count == 16) f.wheel({300, f.y()}, {0, -1});
                const std::optional<std::size_t> tab = f.bar.tabAt(f.at(300));
                REQUIRE(tab);
                const float fromStart = std::abs(f.start(*tab) - 300);
                f.ctx.update(1);
                f.pointer(PointerAction::Down, f.at(300));
                const float w = f.bar.tabRect(*tab).w;
                f.pointer(PointerAction::Move, f.at(x + 7));
                f.pointer(PointerAction::Move, f.at(x));
                const auto heldAt = [&](LayoutDirection now) {
                    const auto held = f.drawn(kHeld);
                    REQUIRE(held);
                    const Rect s = f.bar.stripRect();
                    const float left = now == kRtl ? x + fromStart - w : x - fromStart;
                    CHECK(std::abs(held->x - std::clamp(left, s.x, s.x + s.w - w)) <= 1);
                };
                heldAt(d);
                const float offset = f.bar.scrollOffset();
                f.turn(opposite(d));
                CHECK(f.bar.scrollOffset() == Approx(offset));
                heldAt(opposite(d));  // before the pointer moves again
                // The gap is where the tab is held: less than a tab away from it.
                const Rect gap = f.bar.tabRect(*tab);
                const Rect held = *f.drawn(kHeld);
                CHECK(std::abs(gap.center().x - held.center().x) <= gap.w);
                // How many tabs stand before the gap.
                const auto place = [&] {
                    std::size_t n = 0;
                    for (std::size_t i = 0; i < count; ++i)
                        n += i != *tab && (f.right() ? f.start(i) > f.start(*tab) + 1 : f.start(i) < f.start(*tab) - 1);
                    return n;
                };
                // A small move changes the gap by one tab at most, and the drop goes to the gap.
                const std::size_t turned = place();
                f.pointer(PointerAction::Move, f.at(x + 2));
                const std::size_t before = place();
                CHECK(std::max(turned, before) - std::min(turned, before) <= 1);
                const std::string title = f.bar.tab(*tab).text;
                f.pointer(PointerAction::Up, f.at(x + 2));
                CHECK(f.bar.tab(before).text == title);
            }
}

TEST_CASE("tabs mirror: switching while a tab is pressed, then dragging it, holds it where it was taken") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Tabs f(d, {.titles = {"One", "Two", "3", "Four", "Five"}, .extras = false});
        const float out = d == kRtl ? -1.f : 1.f;
        const float x = f.start(2) + out * 25;
        f.pointer(PointerAction::Down, f.at(x));
        f.turn(opposite(d));
        f.pointer(PointerAction::Move, f.at(x + 10));
        const auto held = f.drawn(kHeld);
        REQUIRE(held);
        // 25 from its start, which is at the other side now.
        CHECK(std::abs((d == kRtl ? held->x : held->x + held->w) - (x + 10 + out * 25)) <= 1);
        f.key(Key::Escape);
        f.pointer(PointerAction::Up, f.at(x));
    }
}

TEST_CASE("tabs mirror: switching while a dragged tab has become narrower keeps it under the pointer") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Tabs f(d, {.titles = {"A title of some length", "Two", "3"}, .extras = false});
        const float x = f.end(0) + (d == kRtl ? 4.f : -4.f);  // held by its end
        f.pointer(PointerAction::Down, f.at(x));
        f.pointer(PointerAction::Move, f.at(320));
        f.bar.setTab(0, {.text = "A"});
        f.turn(opposite(d));
        const auto held = f.drawn(kHeld);
        REQUIRE(held);
        CHECK(held->w <= 66);
        CHECK(held->x <= 321);
        CHECK(held->x + held->w >= 319);
        f.key(Key::Escape);
        f.pointer(PointerAction::Up, f.at(320));
    }
}

TEST_CASE("tabs mirror: switching while a dragged tab rests at the strip's edge scrolls on from the new side") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Tabs f(d, {.titles = titles(20), .window = {400, 200}});
        const float far = d == kRtl ? 10.f : 390.f;
        f.pointer(PointerAction::Down, f.bar.tabRect(1).center());
        f.pointer(PointerAction::Move, f.at(far));
        for (int i = 0; i < 400; ++i) f.ctx.update(1.0 / 60);
        CHECK(f.bar.scrollOffset() == Approx(20 * 64 - 376));
        f.turn(opposite(d));  // the pointer rests where the strip starts now
        for (int i = 0; i < 400; ++i) f.ctx.update(1.0 / 60);
        CHECK(f.bar.scrollOffset() == 0);
        f.pointer(PointerAction::Up, f.at(far));
        CHECK(f.said == std::vector<std::string>{"current 1", "moved 1 to 0"});
    }
}

TEST_CASE("tabs mirror: switching during a swipe goes on from there") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Tabs f(d, {.titles = titles(20), .window = {400, 200}});
        f.bar.setCurrent(9);
        f.pointer(PointerAction::Down, f.at(200), PointerType::Touch);
        f.pointer(PointerAction::Move, f.at(220), PointerType::Touch);
        f.pointer(PointerAction::Move, f.at(240), PointerType::Touch);
        const float offset = f.bar.scrollOffset();
        f.turn(opposite(d));
        CHECK(f.bar.scrollOffset() == Approx(offset));
        const float at = f.bar.tabRect(9).x;
        f.pointer(PointerAction::Move, f.at(225), PointerType::Touch);
        CHECK(f.bar.tabRect(9).x == Approx(at - 15));
        f.pointer(PointerAction::Up, f.at(225), PointerType::Touch);
    }
}

TEST_CASE("tabs mirror: switching under a resting pointer lights no other tab") {
    Tabs f(kLtr, {.titles = {"One", "Two"}, .extras = false});
    f.pointer(PointerAction::Move, f.bar.tabRect(1).center());
    REQUIRE(f.drawn(kHover));
    f.turn(kRtl);
    CHECK_FALSE(f.drawn(kHover));
    f.pointer(PointerAction::Move, f.bar.tabRect(1).center());
    REQUIRE(f.drawn(kHover));
    CHECK(std::abs(f.drawn(kHover)->x - f.bar.tabRect(1).x) <= 1);
}

TEST_CASE("tabs mirror: a window resized while a tab is dragged keeps the tab under the pointer") {
    for (const std::size_t count : {std::size_t{5}, std::size_t{16}}) {
        CAPTURE(count);
        Tabs f(kRtl, {.titles = titles(count), .window = {640, 200}});
        const Vec2 grab = f.bar.tabRect(1).center();
        const float half = f.bar.tabRect(1).w * 0.5f;
        f.ctx.update(1);
        f.pointer(PointerAction::Down, grab);
        f.pointer(PointerAction::Move, f.at(380));
        const std::string title = f.bar.tab(1).text;
        for (const float w : {600.f, 560.5f, 700.f, 640.f}) {
            CAPTURE(w);
            f.win.resize({w, 200});
            f.ctx.update(0);
            const auto held = f.drawn(kHeld);
            REQUIRE(held);
            CHECK(std::abs(held->center().x - 380) <= 1.1f);
            CHECK(std::abs(f.bar.tabRect(1).center().x - 380) <= 2 * half + 1);  // and the gap by it
        }
        f.pointer(PointerAction::Up, f.at(380));
        CHECK(f.bar.tab(1).text != title);
    }
}

TEST_CASE("tabs mirror: a bar turned round before its next layout still answers for what shows") {
    Tabs f(kLtr);
    const Rect was = f.bar.tabRect(0);
    f.ctx.setLayoutDirection(kRtl);
    CHECK(f.bar.tabRect(0) == was);
    CHECK(f.bar.tabAt(was.center()) == std::size_t{0});
    f.ctx.update(0);
    CHECK(near(f.bar.tabRect(0), wb::detail::mirrorIn({0, 0, 640, 0}, was)));
}

// --- toolbars ---

namespace {

// A toolbar of buttons with icons, texts or both, and separators.
struct Tools : Base {
    wb::Toolbar& bar;
    std::vector<std::string> ran;

    explicit Tools(LayoutDirection d, Orientation o = Orientation::Horizontal, wb::Size size = {640, 480})
        : Base(d, size), bar(win.root().add<wb::Column>().add<wb::Toolbar>(o)) {
        bar.layout().crossAlign = o == Orientation::Vertical ? wb::Align::Start : wb::Align::Fill;
        if (o == Orientation::Vertical) bar.layout().stretch = 1;
        const char* const names[] = {"Cut", "Copy", "Paste it", "Undo", "Redo", "Find", "Replace all", "Go"};
        for (std::size_t i = 0; i < std::size(names); ++i) {
            wb::Command& c = ctx.commands().add(names[i], names[i]);
            c.onTriggered([this, name = std::string(names[i])] { ran.push_back(name); });
            if (i % 3 != 2) c.setIcon(wb::Icon{.texture = kIcon, .size = {16, 16}, .monochrome = false});
            bar.addCommand(c).setShowText(i % 2 == 1).setStylePatch(wb::StylePatch{.padding = Insets{8, 3, 2, 4}});
            if (i % 3 == 0) bar.addSeparator();
        }
        ctx.update(0);
    }
    std::vector<std::size_t> hidden() const {
        std::vector<std::size_t> out;
        const auto kids = bar.children();
        for (const wb::Widget* w : bar.overflowItems())
            for (std::size_t i = 0; i < kids.size(); ++i)
                if (kids[i].get() == w) out.push_back(i);
        return out;
    }
    // The child of the bar that has the focus.
    std::size_t focused() const {
        const auto kids = bar.children();
        for (std::size_t i = 0; i < kids.size(); ++i)
            if (kids[i]->hasFocus()) return i;
        return 999;
    }
};

}  // namespace

TEST_CASE("toolbar mirror: at every width the first items show from the right and the rest go into the menu") {
    Tools l(kLtr), r(kRtl);
    const float left = 4, right = 9;  // the padding: its left side is the start's
    std::size_t most = 0;
    for (int w = 640; w >= 40; --w) {
        CAPTURE(w);
        for (Tools* f : {&l, &r}) {
            f->win.resize({static_cast<float>(w), 480});
            f->ctx.update(0);
        }
        const float width = r.width();
        const auto a = l.bar.children(), b = r.bar.children();
        REQUIRE(a.size() == b.size());
        for (std::size_t i = 0; i < a.size(); ++i) {
            CAPTURE(i);
            const Rect want = wb::detail::mirrorIn({0, 0, width, 0}, a[i]->bounds());
            CHECK_MESSAGE(near(want, b[i]->bounds()), show(b[i]->bounds()) << ", not " << show(want));
        }
        const std::vector<std::size_t> hidden = r.hidden();
        CHECK(hidden == l.hidden());
        CHECK(std::is_sorted(hidden.begin(), hidden.end()));
        most = std::max(most, hidden.size());
        const wb::Widget* more = r.bar.overflowButton() && r.bar.overflowButton()->visible() ? r.bar.overflowButton() : nullptr;
        CHECK(static_cast<bool>(more) == !hidden.empty());
        // Those shown stand one after the other from the right; none is on the button.
        float x = width - right;
        const std::size_t items = b.size() - (r.bar.overflowButton() ? 1 : 0);
        for (std::size_t i = 0; i < items - hidden.size(); ++i) {
            CAPTURE(i);
            CHECK(b[i]->bounds().x + b[i]->bounds().w == Approx(x));
            x = b[i]->bounds().x - 2;
        }
        if (more) {
            CHECK(more->bounds().x == Approx(left));  // the padding's end, in a bar too narrow for it as well
            if (items > hidden.size()) CHECK(more->bounds().x + more->bounds().w <= x + 0.01f);
        }
    }
    CHECK(most == 11);
}

TEST_CASE("toolbar mirror: wrapped lines start at the right, and a vertical bar's columns too") {
    for (const Orientation o : {Orientation::Horizontal, Orientation::Vertical})
        for (const float size : {90.f, 201.f, 333.5f}) {
            CAPTURE(static_cast<int>(o));
            CAPTURE(size);
            const wb::Size window = o == Orientation::Horizontal ? wb::Size{size, 400} : wb::Size{400, size};
            Tools l(kLtr, o, window), r(kRtl, o, window);
            for (Tools* f : {&l, &r}) {
                f->bar.setWrap(true);
                f->bar.layout().preferred.w = o == Orientation::Vertical ? 300.f : size;
                f->bar.invalidateLayout();
                f->ctx.update(0);
            }
            const auto a = l.bar.children(), b = r.bar.children();
            REQUIRE(a.size() == b.size());
            CHECK(r.bar.overflowItems().empty());
            for (std::size_t i = 0; i < a.size(); ++i) {
                CAPTURE(i);
                CHECK(near(wb::detail::mirrorIn({0, 0, window.w, 0}, a[i]->bounds()), b[i]->bounds()));
            }
        }
}

TEST_CASE("toolbar mirror: Left goes to the next item, by key and by D-pad, to the overflow button and round") {
    for (const bool pad : {false, true}) {
        CAPTURE(pad);
        Tools f(kRtl, Orientation::Horizontal, {260, 480});
        REQUIRE(f.bar.overflowButton());
        const std::size_t more = f.bar.children().size() - 1;
        const auto go = [&](bool left) {
            if (pad) f.pad(left ? GamepadButton::DPadLeft : GamepadButton::DPadRight);
            else f.key(left ? Key::Left : Key::Right);
        };
        f.bar.children()[0]->focus();
        std::vector<std::size_t> visited{f.focused()};
        while (visited.back() != more && visited.size() < 20) {
            go(true);
            visited.push_back(f.focused());
        }
        REQUIRE(visited.size() > 2);
        CHECK(visited.back() == more);
        CHECK(std::is_sorted(visited.begin(), visited.end()));
        CHECK(std::adjacent_find(visited.begin(), visited.end()) == visited.end());  // on at every press
        go(false);
        CHECK(f.focused() == visited[visited.size() - 2]);
        if (pad) continue;
        go(true);
        go(true);
        CHECK(f.focused() == 0);
        go(false);
        CHECK(f.focused() == more);
    }
}

TEST_CASE("toolbar mirror: in a vertical bar Up and Down stay, and its menu opens by the key that points to it") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Tools f(d, Orientation::Vertical, {300, 200});
        wb::ToolbarOverflow* more = f.bar.overflowButton();
        REQUIRE(more);
        f.bar.children()[0]->focus();
        f.key(Key::Down);
        CHECK(f.focused() == 2);  // past the separator
        f.key(Key::Up);
        CHECK(f.focused() == 0);
        f.key(Key::Up);
        CHECK(more->hasFocus());
        f.key(d == kRtl ? Key::Right : Key::Left);
        CHECK_FALSE((f.bar.overflowMenu() && f.bar.overflowMenu()->isOpen()));
        more->focus();
        f.key(d == kRtl ? Key::Left : Key::Right);
        REQUIRE(f.bar.overflowMenu());
        CHECK(f.bar.overflowMenu()->isOpen());
        // Beside the button, not on it.
        const Rect m = f.bar.overflowMenu()->bounds(), b = more->bounds();
        CHECK((d == kRtl ? m.x + m.w : m.x) == Approx(d == kRtl ? b.x : b.x + b.w));
        // It goes along when the bar is turned round.
        f.turn(opposite(d));
        CHECK(f.bar.overflowMenu()->isOpen());
        const Rect m2 = f.bar.overflowMenu()->bounds(), b2 = more->bounds();
        CHECK((d == kRtl ? m2.x : m2.x + m2.w) == Approx(d == kRtl ? b2.x + b2.w : b2.x));
    }
}

TEST_CASE("toolbar mirror: a vertical bar's open menu goes along when a resized window moves its button") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Tools f(d, Orientation::Vertical, {500, 200});
        REQUIRE(f.bar.overflowButton());
        f.bar.overflowButton()->focus();
        f.key(Key::Enter);
        REQUIRE(f.bar.overflowMenu());
        const wb::Menu& menu = *f.bar.overflowMenu();
        f.key(Key::Down);
        const auto* const marked = dynamic_cast<const wb::MenuItem*>(f.win.focusedWidget());
        REQUIRE(marked);
        for (const float w : {400.f, 700.f, 431.5f, 500.f}) {
            CAPTURE(w);
            f.win.resize({w, 200});
            f.ctx.update(0);
            Tools fresh(d, Orientation::Vertical, {w, 200});
            fresh.click(fresh.bar.overflowButton()->bounds().center());
            REQUIRE(fresh.bar.overflowMenu());
            CHECK(menu.isOpen());
            CHECK_MESSAGE(near(menu.bounds(), fresh.bar.overflowMenu()->bounds()),
                          show(menu.bounds()) << ", not " << show(fresh.bar.overflowMenu()->bounds()));
            CHECK(f.win.focusedWidget() == marked);
        }
        // A wider item moves the button's end corner; left to right the menu stays, as ever.
        const float was = menu.bounds().x;
        auto* first = dynamic_cast<wb::ToolButton*>(f.bar.children()[0].get());
        REQUIRE(first);
        first->layout().minSize.w = 160;
        first->invalidateLayout();
        f.ctx.update(0);
        const Rect b = f.bar.overflowButton()->bounds(), m = menu.bounds();
        CHECK(b.w >= 160);
        if (d == kRtl) CHECK(m.x + m.w == Approx(b.x));
        else CHECK(m.x == Approx(was));
        CHECK(f.win.focusedWidget() == marked);
        f.key(Key::Enter);
        CHECK(f.ran == std::vector<std::string>{marked->text()});
    }
}

TEST_CASE("toolbar mirror: a vertical bar at the window's end edge opens its menu back from there") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Tools f(d, Orientation::Vertical, {300, 120});
        f.bar.layout().crossAlign = wb::Align::End;
        f.bar.invalidateLayout();
        f.ctx.update(0);
        const Rect b = f.bar.overflowButton()->bounds();
        CHECK((d == kRtl ? b.x < 20 : b.x + b.w > 280));
        f.click(b.center());
        REQUIRE(f.bar.overflowMenu());
        const Rect m = f.bar.overflowMenu()->bounds();
        CHECK(m.x >= 0);
        CHECK(m.x + m.w <= 300);
        CHECK((d == kRtl ? m.x : m.x + m.w) == Approx(d == kRtl ? b.x : b.x + b.w));
    }
}

TEST_CASE("toolbar mirror: the overflow menu lists the hidden commands in order, below the button") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Tools f(d, Orientation::Horizontal, {260, 480});
        const Rect b = f.bar.overflowButton()->bounds();
        f.click(b.center());
        REQUIRE(f.bar.overflowMenu());
        const wb::Menu& menu = *f.bar.overflowMenu();
        REQUIRE(menu.isOpen());
        std::vector<std::string> want;
        for (const wb::Widget* w : f.bar.overflowItems())
            if (auto* t = dynamic_cast<const wb::ToolButton*>(w)) want.push_back(t->text());
        CHECK(want.size() > 2);
        CHECK(itemsOf(menu) == want);
        const Rect m = menu.bounds();
        CHECK(m.y >= b.y + b.h - 0.01f);
        CHECK(m.x >= 0);
        CHECK(m.x + m.w <= 260);
        CHECK(m.x <= b.x + b.w);
        CHECK(m.x + m.w >= b.x);
        f.click(menu.children()[0]->children()[1]->bounds().center());
        CHECK(f.ran == std::vector<std::string>{want[1]});
    }
}

TEST_CASE("toolbar mirror: the overflow button's arrowheads point to the end") {
    for (const Orientation o : {Orientation::Horizontal, Orientation::Vertical})
        for (const LayoutDirection d : kBoth) {
            CAPTURE(static_cast<int>(o));
            CAPTURE(static_cast<int>(d));
            Tools f(d, o, o == Orientation::Horizontal ? wb::Size{200, 400} : wb::Size{300, 120});
            const Rect b = f.bar.overflowButton()->bounds();
            const std::vector<Vec2> at = f.points(kChevron);
            REQUIRE_FALSE(at.empty());
            // An arrowhead's tip is at the middle of the line across, its ends at the sides.
            float tip = 0, ends = 0;
            int tips = 0, others = 0;
            for (const Vec2 p : at) {
                const Vec2 q = p - b.center();
                const float along = o == Orientation::Horizontal ? q.x : q.y, across = o == Orientation::Horizontal ? q.y : q.x;
                if (std::abs(across) < 1.6f) tip += along, ++tips;
                else ends += along, ++others;
            }
            REQUIRE(tips > 0);
            REQUIRE(others > 0);
            const bool forward = tip / static_cast<float>(tips) > ends / static_cast<float>(others);
            CHECK(forward == (o == Orientation::Vertical || d == kLtr));
        }
}

TEST_CASE("toolbar mirror: a tool button's icon is before its text, inside its padding") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Base f(d, {400, 200});
        auto& bar = f.win.root().add<wb::Column>().add<wb::Toolbar>();
        wb::Command& c = f.ctx.commands().add("save", "Save it");
        c.setIcon(wb::Icon{.texture = kIcon, .size = {16, 16}, .monochrome = false});
        auto& b = bar.addCommand(c).setShowText(true);
        b.setStylePatch(wb::StylePatch{.foreground = kHeld, .padding = Insets{20, 3, 2, 4}});
        f.ctx.update(0);
        const auto icon = f.drawn(kIcon), text = f.drawn(kHeld);
        REQUIRE(icon);
        REQUIRE(text);
        const Rect r = b.bounds();
        if (d == kRtl) {
            CHECK(icon->x + icon->w == Approx(r.x + r.w - 20));
            CHECK(text->x + text->w <= icon->x);
        } else {
            CHECK(icon->x == Approx(r.x + 20));
            CHECK(text->x >= icon->x + icon->w);
        }
    }
}

// --- what else is open while an overflow menu moves ---

namespace {

// Opens the bar's overflow menu, with a submenu "More" that holds "Deep" at its end, as an app adds one.
struct WithSubmenu {
    wb::Menu* menu = nullptr;
    wb::Menu* sub = nullptr;
    int ran = 0;

    template <class F>
    void open(F& f, const std::function<void()>& press) {
        press();  // the first time makes the menu
        REQUIRE(f.bar.overflowMenu());
        menu = f.bar.overflowMenu();
        menu->close();
        menu->onAboutToOpen([this](wb::Widget&, Vec2) {
            sub = &menu->addSubmenu("More");
            sub->addAction("Deep", [this] { ++ran; });
        });
        f.ctx.update(1);
        press();
        REQUIRE(menu->isOpen());
        f.key(Key::End);
        f.key(menu->layoutDirection() == kRtl ? Key::Left : Key::Right);
        REQUIRE(sub);
        REQUIRE(sub->isOpen());
        beside();
    }
    // The submenu stands beside its item, on the side where the layout ends.
    void beside() const {
        const Rect item = menu->children()[0]->children().back()->bounds(), m = sub->bounds();
        const bool right = menu->layoutDirection() == kRtl;
        CHECK_MESSAGE((right ? m.x + m.w : m.x) == Approx(right ? item.x : item.x + item.w),
                      show(m) << " beside " << show(item));
        CHECK(std::abs(m.y - item.y) < item.h);
    }
};

enum class Then { Click, Escape };
constexpr Then kThens[] = {Then::Click, Then::Escape};

// After the menu moved, with its submenu open: `menuX` was the menu's place before.
void useSubmenu(Base& f, WithSubmenu& w, Then then, float menuX, bool moves) {
    CHECK(w.menu->isOpen());
    CHECK(w.sub->isOpen());
    CHECK((std::abs(w.menu->bounds().x - menuX) > 50) == moves);
    w.beside();
    const wb::Widget& deep = *w.sub->children()[0]->children()[0];
    CHECK(deep.hasFocus());
    if (then == Then::Click) {
        f.click(deep.bounds().center());
        CHECK(w.ran == 1);
        CHECK_FALSE(w.menu->isOpen());
    } else {
        f.key(Key::Escape);
        CHECK_FALSE(w.sub->isOpen());
        CHECK(w.menu->isOpen());
        CHECK(w.menu->children()[0]->children().back()->hasFocus());
    }
}

// A popup opened after the menu stays over it, and is the first that Escape closes.
void laterStaysOnTop(Base& f, wb::Widget& anchor, const wb::Menu& menu, const std::function<void()>& move) {
    auto& later = f.win.overlay().add<wb::Popup>();
    later.add<wb::Label>("later");
    int closed = 0;
    later.onClosed([&closed] { ++closed; });
    later.openAt(anchor, {250, 150});
    f.ctx.update(0);
    const wb::Widget* const focus = f.win.focusedWidget();
    const float x = menu.bounds().x;
    move();
    CHECK(std::abs(menu.bounds().x - x) > 50);
    CHECK(menu.isOpen());
    CHECK(later.isOpen());
    CHECK(closed == 0);
    CHECK(f.win.focusedWidget() == focus);
    CHECK(f.win.overlay().children().back().get() == &later);
    f.key(Key::Escape);
    CHECK_FALSE(later.isOpen());
    CHECK(menu.isOpen());
}

struct NarrowTabs : Tabs {  // a bar of 180 at the side where the layout starts
    explicit NarrowTabs(LayoutDirection d) : Tabs(d, {.titles = titles(12), .window = {900, 500}}) {
        bar.layout().preferred.w = 180;
        bar.layout().crossAlign = wb::Align::Start;
        bar.invalidateLayout();
        ctx.update(0);
    }
    void openMenu() { click(at(right() ? bar.bounds().x + 12 : bar.bounds().x + bar.bounds().w - 12)); }
};
struct TallTools : Tools {
    explicit TallTools(LayoutDirection d) : Tools(d, Orientation::Vertical, {700, 200}) {}
    void openMenu() { click(bar.overflowButton()->bounds().center()); }
};

template <class F>
void submenuGoesAlong() {
    for (const LayoutDirection d : kBoth)
        for (const bool turn : {false, true})
            for (const Then then : kThens) {
                CAPTURE(static_cast<int>(d));
                CAPTURE(turn);
                CAPTURE(static_cast<int>(then));
                F f(d);
                WithSubmenu w;
                w.open(f, [&f] { f.openMenu(); });
                const float x = w.menu->bounds().x;
                if (turn) f.turn(opposite(d));
                else f.win.resize({f.width() - 200, f.win.layoutSize().h}), f.ctx.update(0);
                useSubmenu(f, w, then, x, turn || d == kRtl);
            }
}

template <class F>
void laterGoesOnTop() {
    for (const bool turn : {false, true}) {
        CAPTURE(turn);
        F f(kRtl);
        f.openMenu();
        REQUIRE(f.bar.overflowMenu());
        laterStaysOnTop(f, f.bar, *f.bar.overflowMenu(), [&] {
            if (turn) f.turn(kLtr);
            else f.win.resize({f.width() - 200, f.win.layoutSize().h}), f.ctx.update(0);
        });
    }
}

}  // namespace

TEST_CASE("tabs mirror: a submenu of the overflow menu goes along with it and stays on top") { submenuGoesAlong<NarrowTabs>(); }
TEST_CASE("toolbar mirror: a submenu of a vertical bar's overflow menu goes along with it and stays on top") {
    submenuGoesAlong<TallTools>();
}
TEST_CASE("tabs mirror: a popup opened after the overflow menu stays over it when the menu moves") { laterGoesOnTop<NarrowTabs>(); }
TEST_CASE("toolbar mirror: a popup opened after a vertical bar's overflow menu stays over it when the menu moves") {
    laterGoesOnTop<TallTools>();
}
