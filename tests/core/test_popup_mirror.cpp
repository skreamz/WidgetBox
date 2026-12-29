// Popups and menus in a right-to-left layout: which side they open on, where they flip, and what the mirror
// test (test_mirror.cpp) does not compare: which way a submenu's arrow points, and the keys one by one.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "mirror.hpp"
#include "test_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

using doctest::Approx;
using wb::Align;
using wb::GamepadButton;
using wb::Key;
using wb::LayoutDirection;
using wb::Placement;
using wb::PointerAction;
using wb::Rect;
using wb::Size;
using wb::Vec2;
constexpr LayoutDirection kLtr = LayoutDirection::LeftToRight, kRtl = LayoutDirection::RightToLeft;
constexpr LayoutDirection kBoth[] = {kLtr, kRtl};
constexpr Align kAligns[] = {Align::Start, Align::Center, Align::End, Align::Fill};

bool near(Rect a, Rect b) {
    const auto close = [](float x, float y) { return std::abs(x - y) <= 0.02f; };
    return close(a.x, b.x) && close(a.y, b.y) && close(a.w, b.w) && close(a.h, b.h);
}
std::string text(Rect r) {
    return "{" + std::to_string(r.x) + ", " + std::to_string(r.y) + ", " + std::to_string(r.w) + ", " +
           std::to_string(r.h) + "}";
}

// A 400 x 300 window whose Canvas gives anchors real places.
struct Rig {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    explicit Rig(LayoutDirection d = kRtl)
        : win(ctx.createWindow({.size = {400, 300}})), canvas(win.root().add<wb::Canvas>()) {
        auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
        theme->rule({"Popup"}, {.padding = wb::Insets{}});
        ctx.setTheme(theme);
        ctx.setLayoutDirection(d);
        ctx.setAppleModifiers(false);
    }
    wb::Panel& anchor(Rect r) {
        auto& a = canvas.add<wb::Panel>();
        move(a, r);
        return a;
    }
    static void move(wb::Widget& w, Rect r) {
        w.layout().offsets = {r.x, r.y, 0, 0};
        w.layout().preferred = Size{r.w, r.h};
        w.invalidateLayout();
    }
    wb::Popup& popup(Size s) {
        auto& p = win.overlay().add<wb::Popup>();
        p.add<wb::Widget>().layout().preferred = s;
        return p;
    }
    void pointer(PointerAction a, Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, 0});
        ctx.update(0);
    }
    void click(Vec2 p) {
        pointer(PointerAction::Down, p);
        pointer(PointerAction::Up, p);
    }
    void key(Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, {}});
        ctx.update(0);
    }
    void pad(GamepadButton b) {
        ctx.queueEvent(win.id(), wb::GamepadEvent{b, true});
        ctx.queueEvent(win.id(), wb::GamepadEvent{b, false});
        ctx.update(0);
    }
    Rect across(Rect r) const { return wb::detail::mirrorIn({0, 0, win.layoutSize().w, 0}, r); }
};

// Where a popup of `size` goes at an anchor in the real place `at`.
Rect placed(LayoutDirection d, Rect at, Size size, Placement p, Align align, float gap = 4) {
    Rig r(d);
    auto& popup = r.popup(size);
    popup.setAlign(align).setGap(gap).open(r.anchor(at), p);
    r.ctx.update(0);
    CHECK(popup.isOpen());
    CHECK(popup.placement() == p);  // as asked for
    return popup.bounds();
}

// The other side: what a reflection makes of a real one.
Placement turned(Placement p) {
    return p == Placement::Left ? Placement::Right : p == Placement::Right ? Placement::Left : p;
}

std::vector<wb::MenuItem*> itemsOf(const wb::Widget& w) {
    std::vector<wb::MenuItem*> out;
    for (const auto& c : w.children()) {
        if (auto* it = dynamic_cast<wb::MenuItem*>(c.get())) out.push_back(it);
        for (wb::MenuItem* it : itemsOf(*c)) out.push_back(it);
    }
    return out;
}

// A menu of three levels, each with a leaf before its submenu.
struct Menus : Rig {
    wb::Button& anchor;
    wb::Menu& one;
    wb::Menu& two;
    wb::Menu& three;
    std::vector<wb::NavDirection> out;
    explicit Menus(LayoutDirection d = kRtl)
        : Rig(d), anchor(canvas.add<wb::Button>("Anchor")), one(win.overlay().add<wb::Menu>()),
          two(one.addSubmenu("More")), three(two.addSubmenu("Still more")) {
        move(anchor, {160, 20, 80, 24});
        one.addAction("Leaf", [] {});
        two.addAction("Leaf", [] {});
        three.addAction("Deep", [] {});
        one.onNavigateOut([this](wb::NavDirection n) { out.push_back(n); });
        ctx.update(0);
    }
    wb::MenuItem* focused() const { return dynamic_cast<wb::MenuItem*>(win.focusedWidget()); }
    void openAll() {
        one.showBelow(anchor, true);
        ctx.update(0);
        const Key end = layoutDirectionOf() == kRtl ? Key::Left : Key::Right;
        key(end);
        key(end);
        REQUIRE(three.isOpen());
    }
    LayoutDirection layoutDirectionOf() const { return one.layoutDirection(); }
};

// Whether the arrow drawn at the end side of a submenu item has its tip at the right (else at the left).
bool pointsRight(Rig& r, const wb::MenuItem& item) {
    const wb::Insets pad = item.style().padding;
    const Rect b = item.bounds();
    const bool rtl = item.layoutDirection() == kRtl;
    const Rect cell{rtl ? b.x + pad.right : b.x + b.w - pad.right - 12, b.y, 12, b.h};
    const float middle = b.y + pad.top + (b.h - pad.top - pad.bottom) * 0.5f;
    float tip = 0, ends = 0;
    int tips = 0, others = 0;
    for (const wb::Vertex& v : r.ctx.paintWindow(r.win).vertices) {
        if (v.pos.x <= cell.x || v.pos.x >= cell.x + cell.w || std::abs(v.pos.y - middle) > 6) continue;
        if (std::abs(v.pos.y - middle) <= 2) {
            tip += v.pos.x;
            ++tips;
        } else {
            ends += v.pos.x;
            ++others;
        }
    }
    REQUIRE(tips > 0);
    REQUIRE(others > 0);
    return tip / static_cast<float>(tips) > ends / static_cast<float>(others);
}

}  // namespace

// --- where a popup opens ---

TEST_CASE("popup mirror: every placement and alignment, with room and without, is the reflection") {
    const Rect anchors[] = {{150, 120, 80, 30}, {4, 120, 80, 30},  {316, 120, 80, 30}, {60, 4, 80, 30},
                            {230, 266, 80, 30}, {0, 270, 40, 30}, {360, 0, 40, 30},   {100, 100, 260, 30}};
    const Size sizes[] = {{60, 40}, {170, 60}, {90, 200}, {390, 20}, {500, 400}};
    const Placement all[] = {Placement::Below, Placement::Above, Placement::Right,
                             Placement::Left,  Placement::Start, Placement::End};
    for (const Rect at : anchors)
        for (const Size size : sizes)
            for (const Placement p : all)
                for (const Align align : kAligns) {
                    CAPTURE(text(at));
                    CAPTURE(size.w);
                    CAPTURE(static_cast<int>(p));
                    CAPTURE(static_cast<int>(align));
                    const Rect mirroredAnchor = wb::detail::mirrorIn({0, 0, 400, 0}, at);
                    const Rect want = wb::detail::mirrorIn({0, 0, 400, 0}, placed(kLtr, at, size, p, align));
                    const Rect got = placed(kRtl, mirroredAnchor, size, turned(p), align);
                    CHECK_MESSAGE(near(got, want), text(got), " is not ", text(want));
                }
}

TEST_CASE("popup mirror: Start and End are the sides where the layout starts and ends") {
    const Rect at{150, 120, 80, 30};
    const Size size{60, 40};
    for (const Align align : kAligns) {
        CAPTURE(static_cast<int>(align));
        CHECK(placed(kLtr, at, size, Placement::Start, align) == placed(kLtr, at, size, Placement::Left, align));
        CHECK(placed(kLtr, at, size, Placement::End, align) == placed(kLtr, at, size, Placement::Right, align));
        CHECK(near(placed(kRtl, at, size, Placement::Start, align), placed(kRtl, at, size, Placement::Right, align)));
        CHECK(near(placed(kRtl, at, size, Placement::End, align), placed(kRtl, at, size, Placement::Left, align)));
    }
    CHECK(near(placed(kRtl, at, size, Placement::Start, Align::Start), {234, 120, 60, 40}));
    CHECK(near(placed(kRtl, at, size, Placement::End, Align::Start), {86, 120, 60, 40}));
    // The named sides stay, and across the anchor the starting edges line up.
    CHECK(near(placed(kRtl, at, size, Placement::Left, Align::Start), {86, 120, 60, 40}));
    CHECK(near(placed(kRtl, at, size, Placement::Right, Align::End), {234, 110, 60, 40}));
    CHECK(near(placed(kRtl, at, size, Placement::Below, Align::Start), {170, 154, 60, 40}));
    CHECK(near(placed(kRtl, at, size, Placement::Above, Align::End), {150, 76, 60, 40}));
    // No room at the end: the other side.
    CHECK(near(placed(kRtl, {30, 120, 80, 30}, size, Placement::End, Align::Start), {114, 120, 60, 40}));
    CHECK(near(placed(kLtr, {300, 120, 80, 30}, size, Placement::End, Align::Start), {236, 120, 60, 40}));
}

TEST_CASE("popup mirror: a popup at a point opens towards the end, and flips without room") {
    const auto at = [](LayoutDirection d, Vec2 p, Size size) {
        Rig r(d);
        auto& popup = r.popup(size);
        popup.openAt(r.anchor({10, 10, 20, 20}), p);
        r.ctx.update(0);
        return popup.bounds();
    };
    CHECK(near(at(kRtl, {200, 50}, {100, 60}), {100, 50, 100, 60}));
    CHECK(near(at(kRtl, {50, 50}, {100, 60}), {50, 50, 100, 60}));     // no room to the left
    CHECK(near(at(kRtl, {200, 280}, {100, 60}), {100, 220, 100, 60}));  // nor below
    for (const float x : {-20.f, 0.f, 30.f, 199.f, 200.f, 201.f, 370.f, 400.f, 450.f})
        for (const float w : {40.f, 190.f, 260.f, 390.f, 600.f}) {
            CAPTURE(x);
            CAPTURE(w);
            CHECK(near(at(kRtl, {400 - x, 50}, {w, 60}), wb::detail::mirrorIn({0, 0, 400, 0}, at(kLtr, {x, 50}, {w, 60}))));
        }
}

TEST_CASE("popup mirror: a popup against a rectangle and one as wide as its anchor") {
    Rig r;
    auto& a = r.anchor({10, 10, 20, 20});
    auto& p = r.popup({60, 40});
    p.openNear(a, {200, 100, 30, 20}, Placement::Below);
    r.ctx.update(0);
    CHECK(near(p.bounds(), {170, 124, 60, 40}));
    p.moveNear({220, 100, 30, 20});
    r.ctx.update(0);
    CHECK(near(p.bounds(), {190, 124, 60, 40}));
    p.openNear(a, {200, 100, 30, 20}, Placement::End);
    r.ctx.update(0);
    CHECK(near(p.bounds(), {136, 100, 60, 40}));
    p.setMatchAnchorWidth(true).open(r.anchor({100, 50, 150, 20}));
    r.ctx.update(0);
    CHECK(near(p.bounds(), {100, 74, 150, 40}));
}

TEST_CASE("popup mirror: the direction is the anchor's, in a part of the window with its own") {
    for (const LayoutDirection window : kBoth) {
        CAPTURE(static_cast<int>(window));
        const LayoutDirection part = window == kLtr ? kRtl : kLtr;
        Rig r(window);
        auto& a = r.anchor({150, 120, 80, 30});
        auto& p = r.popup({60, 40});
        p.open(a, Placement::End);
        r.ctx.update(0);
        const Rect left{86, 120, 60, 40}, right{234, 120, 60, 40};
        CHECK(near(p.bounds(), window == kLtr ? right : left));
        a.setLayoutDirection(part);  // while it is open
        r.ctx.update(0);
        CHECK(near(p.bounds(), part == kLtr ? right : left));
        p.open(a);
        r.ctx.update(0);
        CHECK(p.bounds().x == Approx(part == kLtr ? 150 : 170));
        p.openAt(a, {200, 50});
        r.ctx.update(0);
        CHECK(p.bounds().x == Approx(part == kLtr ? 200 : 140));
        // What the popup itself is asked to be turns its content, not its place.
        p.setLayoutDirection(window);
        p.open(a, Placement::End);
        r.ctx.update(0);
        CHECK(near(p.bounds(), part == kLtr ? right : left));
    }
}

TEST_CASE("popup mirror: tooltips") {
    std::vector<Rect> got[2];
    std::vector<float> hovered[2];
    for (const LayoutDirection d : kBoth) {
        Rig r(d);
        const auto turn = [&](Rect b) { return d == kRtl ? r.across(b) : b; };
        auto& mid = r.anchor(turn({150, 120, 80, 30}));
        auto& edge = r.anchor(turn({4, 60, 30, 20}));
        mid.setTooltip("a tooltip");
        edge.setTooltip("a much longer tooltip");
        const auto shown = [&] {
            r.ctx.update(0);
            for (const auto& c : r.win.overlay().children())
                if (c->typeName() == "Tooltip" && c->visible()) return turn(c->bounds());
            return Rect{};
        };
        auto& out = got[d == kRtl ? 1 : 0];
        for (wb::Widget* w : {&mid, &edge}) {
            r.win.showTooltip(*w);
            out.push_back(shown());
        }
        // At a spot of the widget, given in its own places.
        const Rect b = mid.bounds();
        r.win.showTooltip(mid, d == kRtl ? Rect{b.x + b.w - 20, b.y, 20, 10} : Rect{b.x, b.y, 20, 10});
        out.push_back(shown());
        r.win.hideTooltip();
        // Under the pointer.
        r.pointer(PointerAction::Move, edge.bounds().center());
        r.ctx.update(2);
        out.push_back(shown());
        for (const Rect& t : out) CHECK_FALSE(t.empty());
    }
    REQUIRE(got[0].size() == got[1].size());
    for (std::size_t i = 0; i < got[0].size(); ++i) CHECK_MESSAGE(near(got[0][i], got[1][i]), i);
}

TEST_CASE("popup mirror: a popup stays with its anchor") {
    SUBCASE("on a resize") {
        Rig r;
        auto& row = r.win.root().add<wb::Row>();
        auto& a = row.add<wb::Panel>();
        a.layout().preferred = Size{50, 20};
        a.layout().crossAlign = Align::Start;
        a.layout().margin.left = 100;
        auto& p = r.popup({80, 40});
        p.open(a);
        r.ctx.update(0);
        CHECK(near(p.bounds(), {220, 24, 80, 40}));
        for (const float w : {500.f, 301.f, 190.f}) {
            r.win.resize({w, 300});
            r.ctx.update(0);
            CAPTURE(w);
            CHECK(a.bounds().x == Approx(w - 150));
            CHECK(p.isOpen());
            CHECK(near(p.bounds(), {w - 180, 24, 80, 40}));
        }
    }
    SUBCASE("on a scroll") {
        Rig r;
        auto& area = r.canvas.add<wb::ScrollArea>().setDirections(true, true);
        Rig::move(area, {0, 0, 400, 100});
        auto& row = area.add<wb::Row>();
        for (int i = 0; i < 10; ++i) row.add<wb::Panel>().layout().preferred = Size{90, 300};
        auto& a = *row.children()[2];
        auto& p = r.popup({60, 40});
        p.setAlign(Align::Start).open(a, Placement::End);
        r.ctx.update(0);
        const Rect before = a.bounds();
        CHECK(p.bounds().x == Approx(before.x - 64));
        area.setScrollOffset({30, 0});
        r.ctx.update(0);
        CHECK(a.bounds().x == Approx(before.x + 30));
        CHECK(p.bounds().x == Approx(before.x + 30 - 64));
        area.setScrollOffset({500, 0});  // out of view
        r.ctx.update(0);
        CHECK_FALSE(p.isOpen());
    }
}

// --- menus ---

TEST_CASE("popup mirror: a submenu opens towards the end, three deep, by the key that points to it") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        const bool rtl = d == kRtl;
        const Key open = rtl ? Key::Left : Key::Right, shut = rtl ? Key::Right : Key::Left;
        const wb::NavDirection openWay = rtl ? wb::NavDirection::Left : wb::NavDirection::Right;
        const wb::NavDirection shutWay = rtl ? wb::NavDirection::Right : wb::NavDirection::Left;
        Menus m(d);
        std::vector<Vec2> points;
        for (wb::Menu* menu : {&m.one, &m.two})
            menu->onAboutToOpen([&](wb::Widget&, Vec2 p) { points.push_back(p); });
        m.one.showBelow(m.anchor, true);
        m.ctx.update(0);
        const Rect a = m.anchor.bounds(), one = m.one.bounds();
        CHECK((rtl ? one.x + one.w : one.x) == Approx(rtl ? a.x + a.w : a.x));
        m.key(open);
        REQUIRE(m.two.isOpen());
        CHECK(m.two.placement() == Placement::End);
        const Rect item = itemsOf(m.one)[0]->bounds();
        CHECK((rtl ? m.two.bounds().x + m.two.bounds().w : m.two.bounds().x) == Approx(rtl ? item.x : item.x + item.w));
        CHECK(m.focused() == itemsOf(m.two)[0]);
        REQUIRE(points.size() == 2);
        CHECK(points[0] == Vec2{rtl ? a.x + a.w : a.x, a.y + a.h});
        CHECK(points[1] == Vec2{rtl ? item.x : item.x + item.w, item.y});
        m.key(open);
        REQUIRE(m.three.isOpen());
        CHECK(m.focused() == itemsOf(m.three)[0]);
        CHECK(m.out.empty());
        m.key(open);  // a leaf: on to the next menu of a bar, that way
        CHECK(m.out == std::vector{openWay});
        CHECK(m.three.isOpen());
        m.key(shut);
        CHECK_FALSE(m.three.isOpen());
        CHECK(m.focused() == itemsOf(m.two)[0]);
        m.key(shut);
        CHECK_FALSE(m.two.isOpen());
        CHECK(m.focused() == itemsOf(m.one)[0]);
        m.key(shut);  // the first menu of the chain
        CHECK(m.one.isOpen());
        CHECK(m.out == std::vector{openWay, shutWay});
        // The D-pad does as the keys.
        const GamepadButton padOpen = rtl ? GamepadButton::DPadLeft : GamepadButton::DPadRight;
        const GamepadButton padShut = rtl ? GamepadButton::DPadRight : GamepadButton::DPadLeft;
        m.pad(padOpen);
        CHECK(m.two.isOpen());
        m.pad(padShut);
        CHECK_FALSE(m.two.isOpen());
        m.pad(padShut);
        CHECK(m.out == std::vector{openWay, shutWay, shutWay});
    }
}

TEST_CASE("popup mirror: a submenu with a direction of its own is closed by the key that points back") {
    for (const LayoutDirection d : kBoth)
        for (const bool pad : {false, true}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(pad);
            const bool rtl = d == kRtl;
            Menus m(d);
            m.two.setLayoutDirection(rtl ? kLtr : kRtl);
            const auto press = [&](bool left) {
                if (pad) m.pad(left ? GamepadButton::DPadLeft : GamepadButton::DPadRight);
                else m.key(left ? Key::Left : Key::Right);
            };
            m.one.showBelow(m.anchor, true);
            m.ctx.update(0);
            press(rtl);  // it opens to the side where the first menu ends
            REQUIRE(m.two.isOpen());
            CHECK((m.two.bounds().x < m.one.bounds().x) == rtl);
            press(!rtl);  // its item opens the third menu, which is where this key points
            REQUIRE(m.three.isOpen());
            CHECK((m.three.bounds().x > m.two.bounds().x) == rtl);
            press(rtl);  // and back
            CHECK_FALSE(m.three.isOpen());
            CHECK(m.two.isOpen());
            m.key(Key::Down);  // the leaf, which opens nothing
            REQUIRE(m.focused() == itemsOf(m.two)[1]);
            CHECK(m.out.empty());
            press(rtl);  // points away from both: to a bar's next menu
            CHECK(m.two.isOpen());
            CHECK(m.out == std::vector{rtl ? wb::NavDirection::Left : wb::NavDirection::Right});
            press(!rtl);
            CHECK_FALSE(m.two.isOpen());
            CHECK(m.one.isOpen());
            CHECK(m.focused() == itemsOf(m.one)[0]);
        }
}

TEST_CASE("popup mirror: menus three deep turn back at the window's edges") {
    // By how far the first menu's starting edge is from the window's starting side.
    std::vector<std::vector<Rect>> left;
    for (const LayoutDirection d : kBoth) {
        const bool rtl = d == kRtl;
        std::size_t n = 0;
        for (const float at : {0.f, 60.f, 130.f, 200.f, 290.f, 399.f}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(at);
            Menus m(d);
            m.one.showAt(m.anchor, {rtl ? 400 - at : at, 40}, true);
            m.ctx.update(0);
            const Key end = rtl ? Key::Left : Key::Right, start = rtl ? Key::Right : Key::Left;
            m.key(end);
            REQUIRE(m.two.isOpen());
            m.key(end);
            REQUIRE(m.three.isOpen());
            const wb::Menu* const menus[] = {&m.one, &m.two, &m.three};
            std::vector<Rect> boxes;
            for (const wb::Menu* menu : menus) {
                const Rect b = menu->bounds();
                CHECK(b.x >= 0);
                CHECK(b.x + b.w <= 400);
                boxes.push_back(b);
            }
            for (std::size_t i = 1; i < 3; ++i) {
                CAPTURE(i);
                // Beside its item: at the end when it fits there, else at the start when there is more room.
                const Rect item = itemsOf(*menus[i - 1])[0]->bounds(), b = boxes[i];
                const float after = rtl ? item.x : 400 - item.x - item.w, before = 400 - after - item.w;
                const bool atEnd = b.w <= after || after >= before;
                if (b.w <= std::max(after, before))
                    CHECK(b.x == Approx(atEnd != rtl ? item.x + item.w : item.x - b.w));
            }
            if (rtl) {
                for (std::size_t i = 0; i < 3; ++i) CHECK(near(boxes[i], m.across(left[n][i])));
            } else {
                left.push_back(boxes);
            }
            ++n;
            // The keys stay as the direction has them, whichever side a menu is on.
            m.key(start);
            CHECK_FALSE(m.three.isOpen());
            m.key(start);
            CHECK_FALSE(m.two.isOpen());
            CHECK(m.one.isOpen());
        }
    }
    // Both turns happened: the third menu back towards the end after the second went to the start, or
    // the third alone.
    bool second = false, third = false;
    for (const auto& b : left) {
        second = second || b[1].x < b[0].x;
        third = third || (b[1].x > b[0].x && b[2].x < b[1].x);
    }
    CHECK(second);
    CHECK(third);
}

TEST_CASE("popup mirror: a submenu without room at the end opens at the other side, by the same key") {
    Menus m;
    m.one.showAt(m.anchor, {70, 40}, true);
    m.ctx.update(0);
    m.key(Key::Left);
    REQUIRE(m.two.isOpen());
    const Rect item = itemsOf(m.one)[0]->bounds();
    REQUIRE(item.x < m.two.bounds().w);
    CHECK(m.two.bounds().x == Approx(item.x + item.w));
    m.key(Key::Right);
    CHECK_FALSE(m.two.isOpen());
}

TEST_CASE("popup mirror: the pointer goes from an item into its submenu at the left") {
    Menus m;
    m.one.showBelow(m.anchor);
    m.ctx.update(0);
    const Rect item = itemsOf(m.one)[0]->bounds();
    m.pointer(PointerAction::Move, item.center());
    m.ctx.update(0.4);
    m.ctx.update(0);
    REQUIRE(m.two.isOpen());
    const Rect sub = m.two.bounds(), leaf = itemsOf(m.two)[1]->bounds();
    CHECK(sub.x + sub.w == Approx(item.x));  // no gap to cross
    for (float x = item.center().x; x > sub.x + sub.w - 12; x -= 3) {
        m.pointer(PointerAction::Move, {x, item.center().y});
        CHECK(m.two.isOpen());
    }
    m.pointer(PointerAction::Move, leaf.center());
    CHECK(m.two.isOpen());
    CHECK(m.focused() == itemsOf(m.two)[1]);
    m.pointer(PointerAction::Move, itemsOf(m.one)[1]->bounds().center());  // another item closes it
    CHECK_FALSE(m.two.isOpen());
}

TEST_CASE("popup mirror: a submenu's arrow points to the side it opens on") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Menus m(d);
        m.one.showBelow(m.anchor);
        m.ctx.update(0);
        CHECK(pointsRight(m, *itemsOf(m.one)[0]) == (d == kLtr));
        // The switch while it is open.
        m.ctx.setLayoutDirection(d == kLtr ? kRtl : kLtr);
        m.ctx.update(0);
        CHECK(pointsRight(m, *itemsOf(m.one)[0]) == (d == kRtl));
    }
}

TEST_CASE("popup mirror: a picture for the arrow is turned, and one for the tick is not") {
    for (const float scale : {1.f, 1.25f, 1.5f, 1.75f}) {
        for (const LayoutDirection d : kBoth) {
            CAPTURE(scale);
            CAPTURE(static_cast<int>(d));
            Menus m(d);
            m.ctx.setUserScale(scale);
            auto& grid = m.ctx.commands().add("grid", "Grid");
            grid.setCheckable(true).setChecked(true);
            auto& ticked = m.one.addCommand(grid);
            const auto mark = [](unsigned texture) {
                wb::NineSlice n;
                n.texture = wb::TextureId{texture};
                n.textureSize = {8, 8};
                return wb::PartSkin{.mark = n};
            };
            wb::MenuItem& item = *itemsOf(m.one)[0];
            item.setSkin("arrow", {}, mark(71));
            ticked.setSkin("check", {}, mark(72));
            m.one.showBelow(m.anchor);
            m.ctx.update(1);
            // Which edge of the picture is at the left, and where the picture stands.
            const auto drawn = [&](unsigned texture) {
                const wb::DrawList& dl = m.ctx.paintWindow(m.win);
                std::pair<const wb::Vertex*, const wb::Vertex*> ends{nullptr, nullptr};
                for (const wb::DrawCmd& c : dl.commands) {
                    if (c.texture != wb::TextureId{texture}) continue;
                    for (std::uint32_t i = c.indexOffset; i < c.indexOffset + c.indexCount; ++i) {
                        const wb::Vertex& v = dl.vertices[dl.indices[i]];
                        if (!ends.first || v.pos.x < ends.first->pos.x) ends.first = &v;
                        if (!ends.second || v.pos.x > ends.second->pos.x) ends.second = &v;
                    }
                }
                REQUIRE(ends.first);
                return std::pair{*ends.first, *ends.second};
            };
            const auto [left, right] = drawn(71);
            CHECK((left.uv.x < right.uv.x) == (d == kLtr));
            const Rect b = item.bounds();
            const float pad = item.style().padding.right;
            const float middle = d == kLtr ? b.x + b.w - pad - 6 : b.x + pad + 6;
            for (const wb::Vertex& v : {left, right}) {
                CHECK(std::abs(v.pos.x - std::round(v.pos.x)) < 0.001f);
                CHECK(std::abs(v.pos.y - std::round(v.pos.y)) < 0.001f);
            }
            CHECK(std::abs((left.pos.x + right.pos.x) * 0.5f - middle * scale) <= 0.51f);  // drawn on whole pixels
            const auto [tickLeft, tickRight] = drawn(72);
            CHECK(tickLeft.uv.x < tickRight.uv.x);
        }
    }
}

TEST_CASE("popup mirror: a menu bar goes from title to title as the arrows point") {
    Rig r;
    auto& col = r.win.root().add<wb::Column>();
    auto& bar = col.add<wb::MenuBar>();
    auto& other = col.add<wb::Button>("Other");
    wb::Menu* menus[3] = {};
    const char* names[] = {"&File", "&Edit", "&View"};
    for (std::size_t i = 0; i < 3; ++i) {
        menus[i] = &bar.addMenu(names[i]);
        menus[i]->addAction("Leaf", [] {});
        menus[i]->addSubmenu("More").addAction("Deep", [] {});
    }
    other.focus();
    r.ctx.update(0);
    const auto title = [&](std::size_t i) -> wb::Widget& { return *bar.children()[i]; };
    CHECK(title(0).bounds().x + title(0).bounds().w == Approx(400 - bar.style().padding.left));
    CHECK(title(1).bounds().x + title(1).bounds().w == Approx(title(0).bounds().x));
    const auto open = [&] {
        for (int i = 0; i < 3; ++i)
            if (menus[i]->isOpen()) return i;
        return -1;
    };
    r.key(Key::F10);
    CHECK(title(0).hasFocus());
    r.key(Key::Left);
    CHECK(title(1).hasFocus());
    r.pad(GamepadButton::DPadLeft);
    CHECK(title(2).hasFocus());
    r.key(Key::Left);  // round again
    CHECK(title(0).hasFocus());
    r.key(Key::Right);
    CHECK(title(2).hasFocus());
    r.key(Key::Right);
    CHECK(title(1).hasFocus());
    r.key(Key::Down);
    CHECK(open() == 1);
    const Rect at = title(1).bounds(), menu = menus[1]->bounds();
    CHECK(menu.x + menu.w == Approx(at.x + at.w));
    r.key(Key::Left);
    CHECK(open() == 2);
    r.key(Key::Right);
    CHECK(open() == 1);
    r.key(Key::Right);
    CHECK(open() == 0);
    r.key(Key::Down);  // the submenu's item
    r.key(Key::Left);
    CHECK(open() == 0);
    wb::Menu& sub = *itemsOf(*menus[0])[1]->submenu();
    REQUIRE(sub.isOpen());
    r.key(Key::Left);  // a leaf in it: the next menu that way
    CHECK(open() == 1);
    CHECK_FALSE(sub.isOpen());
    // The pointer over another title.
    r.pointer(PointerAction::Move, title(2).bounds().center());
    CHECK(open() == 2);
    r.key(Key::Escape);
    CHECK(other.hasFocus());
}

TEST_CASE("popup mirror: a menu bar too narrow for its titles loses the last ones") {
    Rig r;
    auto& bar = r.canvas.add<wb::MenuBar>();
    for (const char* n : {"File", "Edit", "Selection", "View"}) bar.addMenu(n).addAction("Leaf", [] {});
    Rig::move(bar, {100, 10, 90, 24});
    r.ctx.update(0);
    const float start = 190 - bar.style().padding.left;
    CHECK(bar.children()[0]->bounds().x + bar.children()[0]->bounds().w == Approx(start));
    CHECK(bar.children()[3]->bounds().x < 100);
}

TEST_CASE("popup mirror: switching the direction with a menu open") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        const LayoutDirection then = d == kLtr ? kRtl : kLtr;
        Menus m(d);
        int closed = 0;
        for (wb::Menu* menu : {&m.one, &m.two, &m.three}) menu->onClosed([&closed] { ++closed; });
        m.openAll();
        m.key(d == kRtl ? Key::Right : Key::Left);  // back to the second level
        m.key(Key::Down);
        wb::MenuItem* const marked = m.focused();
        REQUIRE(marked == itemsOf(m.two)[1]);
        closed = 0;
        m.ctx.setLayoutDirection(then);
        m.ctx.update(0);
        CHECK(m.one.isOpen());
        CHECK(m.two.isOpen());
        CHECK(closed == 0);
        CHECK(m.focused() == marked);
        // As a menu opened in that direction.
        Menus fresh(then);
        fresh.openAll();
        CHECK(near(m.one.bounds(), fresh.one.bounds()));
        CHECK(near(m.two.bounds(), fresh.two.bounds()));
        CHECK((m.two.bounds().x < m.one.bounds().x) == (then == kRtl));
        m.key(Key::Up);
        m.key(then == kRtl ? Key::Left : Key::Right);
        CHECK(m.three.isOpen());
        CHECK(near(m.three.bounds(), fresh.three.bounds()));
    }
}

TEST_CASE("popup mirror: a menu of a part with its own direction, and its submenus") {
    Menus m(kLtr);
    m.anchor.setLayoutDirection(kRtl);
    m.openAll();
    CHECK(m.two.bounds().x + m.two.bounds().w == Approx(itemsOf(m.one)[0]->bounds().x));
    CHECK(m.three.layoutDirection() == kRtl);
    CHECK_FALSE(pointsRight(m, *itemsOf(m.one)[0]));
}

TEST_CASE("popup mirror: a shortcut keeps its order at the end side of its menu") {
    wb::test::FakePlatform platform;
    float left[2] = {};
    for (const LayoutDirection d : kBoth) {
        Menus m(d);
        auto& item = m.one.addAction("Save", [] {}, wb::Shortcut{.key = Key::S, .ctrl = true});
        item.setStylePatch(wb::StylePatch{.padding = wb::Insets{20, 2, 6, 2}});
        CHECK(item.shortcutText() == "Ctrl+S");
        m.one.showBelow(m.anchor);
        m.ctx.update(0);
        const Rect b = item.bounds();
        // Its glyphs, each further right than the one before: the last six the item draws.
        const wb::DrawList& dl = m.ctx.paintWindow(m.win);
        std::vector<float> xs;
        for (const wb::DrawCmd& c : dl.commands) {
            if (c.effect != wb::Effect::Textured) continue;
            for (std::uint32_t i = c.indexOffset; i + 6 <= c.indexOffset + c.indexCount; i += 6) {
                const wb::Vertex& v = dl.vertices[dl.indices[i]];
                if (v.pos.y >= b.y && v.pos.y < b.y + b.h) xs.push_back(v.pos.x);
            }
        }
        REQUIRE(xs.size() == 10);  // "Ctrl+S", then "Save"
        CHECK(std::is_sorted(xs.begin(), xs.begin() + 6));
        CHECK((xs[0] < xs[6]) == (d == kRtl));
        left[d == kRtl ? 1 : 0] = d == kRtl ? xs[0] - b.x : 0;
    }
    CHECK(left[1] == Approx(6 + 12));  // the padding's right side, then the arrow's column
}

// --- the preview at the pointer ---

TEST_CASE("popup mirror: a drag's preview is at the end side of the pointer") {
    for (const LayoutDirection window : kBoth)
        for (const std::optional<LayoutDirection> own : {std::optional<LayoutDirection>{}, {kLtr}, {kRtl}}) {
            Rig r(window);
            const bool rtl = own.value_or(window) == kRtl;
            CAPTURE(static_cast<int>(window));
            CAPTURE(rtl);
            auto& source = r.anchor({180, 20, 60, 40});
            source.setLayoutDirection(own);
            source.setDragSource([](wb::DragData& data, wb::DragOptions& o) {
                data.setText("text/plain", "x");
                o.label = "a label";
                o.icon = wb::Icon{.texture = wb::TextureId{61}, .size = {16, 16}};
                return true;
            });
            r.ctx.update(0);
            r.pointer(PointerAction::Down, {200, 40});
            r.pointer(PointerAction::Move, {220, 40});
            const auto preview = [&]() -> const wb::Widget* {
                for (const auto& c : r.win.overlay().children())
                    if (c->typeName() == "DragPreview") return c.get();
                return nullptr;
            };
            REQUIRE(preview());
            const auto check = [&](bool turnedNow, float x) {
                const Rect b = preview()->bounds();
                CHECK((turnedNow ? b.x + b.w : b.x) == Approx(turnedNow ? x - 12 : x + 12));
                CHECK(b.y == Approx(40 + 16));
                // The icon comes first, then the label.
                const float pad = preview()->style().padding.left;
                const wb::DrawList& dl = r.ctx.paintWindow(r.win);
                float left = HUGE_VALF, textLeft = HUGE_VALF, textRight = -HUGE_VALF;
                for (const wb::DrawCmd& c : dl.commands)
                    for (std::uint32_t i = c.indexOffset; i < c.indexOffset + c.indexCount; ++i) {
                        const float at = dl.vertices[dl.indices[i]].pos.x;
                        if (c.texture == wb::TextureId{61}) {
                            left = std::min(left, at);
                        } else if (c.effect == wb::Effect::Textured) {
                            textLeft = std::min(textLeft, at);
                            textRight = std::max(textRight, at);
                        }
                    }
                CHECK(left == Approx(turnedNow ? b.x + b.w - pad - 16 : b.x + pad));
                CHECK(std::abs(turnedNow ? textRight - (left - 6) : textLeft - (left + 16 + 6)) <= 1);
            };
            check(rtl, 220);
            // Switched in the middle of the drag.
            const LayoutDirection then = window == kLtr ? kRtl : kLtr;
            r.ctx.setLayoutDirection(then);
            r.ctx.update(0);
            r.pointer(PointerAction::Move, {210, 40});
            check(own.value_or(then) == kRtl, 210);
        }
}
