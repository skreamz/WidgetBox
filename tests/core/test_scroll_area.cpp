#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::PointerAction;
using wb::PointerType;

void ptr(wb::Context& c, wb::Window& w, PointerAction a, wb::Vec2 p,
         PointerType t = PointerType::Mouse, std::uint64_t id = 0) {
    c.queueEvent(w.id(), wb::PointerEvent{a, t, p, 0, id});
    c.update(0);
}

void wheel(wb::Context& c, wb::Window& w, wb::Vec2 p, wb::Vec2 delta) {
    c.queueEvent(w.id(), wb::ScrollEvent{p, delta});
    c.update(0);
}

void key(wb::Context& c, wb::Window& w, wb::Key k, bool shift = false) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true, false, {.shift = shift}});
    c.update(0);
}

// A 200 x 100 ScrollArea at the window's top-left, holding `n` Buttons each 40 high (or one
// plain block of `blockHeight` when n is 0).
struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 300}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::ScrollArea& sa = col.add<wb::ScrollArea>();
    std::vector<wb::Button*> buttons;
    std::vector<int> clicks;

    explicit Fixture(int n = 10) {
        sa.layout().preferred = wb::Size{200, 100};
        sa.layout().crossAlign = wb::Align::Start;
        clicks.assign(static_cast<std::size_t>(n), 0);
        for (int i = 0; i < n; ++i) {
            auto& b = sa.add<wb::Button>("b" + std::to_string(i));
            b.layout().preferred.h = 40;
            b.onClick([this, i] { ++clicks[static_cast<std::size_t>(i)]; });
            buttons.push_back(&b);
        }
    }
    wb::Button& b(int i) { return *buttons[static_cast<std::size_t>(i)]; }
};

float bottom(wb::Rect r) { return r.y + r.h; }

// A Column that records whether an arrange is in progress below it.
struct ArrangeProbe : wb::Column {
    bool arranging = false;
    void arrange(wb::Rect r) override {
        arranging = true;
        wb::Column::arrange(r);
        arranging = false;
    }
};

}  // namespace

TEST_CASE("wheel scrolls content taller than the viewport and clamps at the ends") {
    Fixture f(0);
    auto& block = f.sa.add<wb::Widget>();
    block.layout().preferred.h = 300;
    f.ctx.update(0);
    CHECK(f.sa.viewportSize().h == doctest::Approx(100));
    CHECK(f.sa.contentSize().h == doctest::Approx(300));
    CHECK(f.sa.contentSize().w == doctest::Approx(200));

    wheel(f.ctx, f.win, {50, 50}, {0, -1});
    CHECK(f.sa.scrollOffset().y == doctest::Approx(48));
    for (int i = 0; i < 9; ++i) wheel(f.ctx, f.win, {50, 50}, {0, -1});
    CHECK(f.sa.scrollOffset().y == doctest::Approx(200));
    CHECK(block.bounds().y == doctest::Approx(-200));
    wheel(f.ctx, f.win, {50, 50}, {0, 1});
    CHECK(f.sa.scrollOffset().y == doctest::Approx(152));
    for (int i = 0; i < 5; ++i) wheel(f.ctx, f.win, {50, 50}, {0, 1});
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
    CHECK(f.sa.scrollOffset().x == doctest::Approx(0));

    // setScrollOffset clamps too, and NaN counts as 0.
    f.sa.setScrollOffset({50, 1000});
    CHECK(f.sa.scrollOffset().x == doctest::Approx(0));
    CHECK(f.sa.scrollOffset().y == doctest::Approx(200));
    f.sa.setScrollOffset({0, std::numeric_limits<float>::quiet_NaN()});
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
}

TEST_CASE("a horizontal ScrollArea scrolls with the horizontal wheel") {
    Fixture f(0);
    f.sa.setDirections(true, false);
    auto& block = f.sa.add<wb::Widget>();
    block.layout().preferred = wb::Size{500, 20};
    f.ctx.update(0);
    CHECK(f.sa.contentSize().w == doctest::Approx(500));
    CHECK(f.sa.contentSize().h == doctest::Approx(100));
    wheel(f.ctx, f.win, {50, 50}, {0, -1});  // vertical wheel: not a scrollable axis
    CHECK(f.sa.scrollOffset().x == doctest::Approx(0));
    wheel(f.ctx, f.win, {50, 50}, {1, 0});
    CHECK(f.sa.scrollOffset().x == doctest::Approx(48));
    CHECK(block.bounds().x == doctest::Approx(-48));
}

TEST_CASE("a wheel at the limit bubbles to an outer ScrollArea") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 300}});
    auto& col = win.root().add<wb::Column>();
    auto& outer = col.add<wb::ScrollArea>();
    outer.layout().preferred = wb::Size{200, 150};
    outer.layout().crossAlign = wb::Align::Start;
    auto& inner = outer.add<wb::ScrollArea>();
    inner.layout().preferred.h = 100;
    inner.add<wb::Widget>().layout().preferred.h = 148;  // inner can scroll 48
    outer.add<wb::Widget>().layout().preferred.h = 200;  // outer content 300, max 150
    ctx.update(0);

    wheel(ctx, win, {50, 50}, {0, -1});
    CHECK(inner.scrollOffset().y == doctest::Approx(48));
    CHECK(outer.scrollOffset().y == doctest::Approx(0));
    wheel(ctx, win, {50, 50}, {0, -1});  // inner is at its limit: the outer scrolls
    CHECK(inner.scrollOffset().y == doctest::Approx(48));
    CHECK(outer.scrollOffset().y == doctest::Approx(48));
    // Back up: the inner scrolls first again.
    wheel(ctx, win, {50, 20}, {0, 1});
    CHECK(inner.scrollOffset().y == doctest::Approx(0));
    CHECK(outer.scrollOffset().y == doctest::Approx(48));
}

TEST_CASE("children are offset by the scroll and painting pushes the viewport clip") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 300}});
    auto& col = win.root().add<wb::Column>();
    col.add<wb::Widget>().layout().preferred.h = 30;  // the ScrollArea starts at y 30
    auto& sa = col.add<wb::ScrollArea>().setSpacing(10);
    sa.layout().preferred = wb::Size{200, 100};
    sa.layout().crossAlign = wb::Align::Start;
    std::vector<wb::Panel*> kids;
    for (int i = 0; i < 4; ++i) {
        auto& p = sa.add<wb::Panel>();
        p.layout().preferred.h = 60;
        kids.push_back(&p);
    }
    ctx.update(0);
    CHECK(sa.contentSize().h == doctest::Approx(4 * 60 + 3 * 10));
    sa.setScrollOffset({0, 50});
    ctx.update(0);
    CHECK(sa.bounds().y == doctest::Approx(30));
    CHECK(sa.bounds().h == doctest::Approx(100));
    CHECK(kids[0]->bounds().y == doctest::Approx(30 - 50));
    CHECK(kids[1]->bounds().y == doctest::Approx(30 - 50 + 70));
    CHECK(kids[1]->bounds().w == doctest::Approx(200));

    const wb::DrawList& dl = ctx.paintWindow(win);
    const std::uint32_t panelColor = kids[1]->style().background.packABGR();
    bool sawClippedChild = false;
    for (const auto& c : dl.commands) {
        if (dl.vertices[dl.indices[c.indexOffset]].color != panelColor) continue;
        CHECK(c.clip.y == doctest::Approx(30));
        CHECK(c.clip.h == doctest::Approx(100));
        CHECK(c.clip.w == doctest::Approx(200));
        sawClippedChild = true;
    }
    CHECK(sawClippedChild);
    // The fourth child (y 30 - 50 + 210 = 190) is entirely below the viewport: culled.
    CHECK(kids[3]->visibleBounds().empty());
}

TEST_CASE("the scrollbar thumb is painted over the content only on an overflowing axis") {
    Fixture f(0);
    auto& block = f.sa.add<wb::Panel>();
    block.layout().preferred.h = 50;
    f.ctx.update(0);
    const wb::Color thumb = f.ctx.theme().resolve("ScrollArea", "", 0, "thumb").background;
    CHECK(thumb.a == 0x80);
    auto countThumb = [&] {
        const wb::DrawList& dl = f.ctx.paintWindow(f.win);
        int n = 0;
        for (const auto& v : dl.vertices) n += v.color == thumb.packABGR();
        return n;
    };
    CHECK(countThumb() == 0);  // content fits: no scrollbar
    block.layout().preferred.h = 300;
    f.ctx.update(0);
    CHECK(countThumb() > 0);
    // The thumb comes after the content.
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    std::size_t lastPanel = 0, firstThumb = dl.vertices.size();
    for (std::size_t i = 0; i < dl.vertices.size(); ++i) {
        if (dl.vertices[i].color == block.style().background.packABGR()) lastPanel = i;
        if (dl.vertices[i].color == thumb.packABGR()) firstThumb = std::min(firstThumb, i);
    }
    CHECK(firstThumb > lastPanel);
}

TEST_CASE("clicks on a child's scrolled-out part do not reach it") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 300}});
    auto& col = win.root().add<wb::Column>();
    col.add<wb::Widget>().layout().preferred.h = 100;  // a blocker above the viewport
    auto& sa = col.add<wb::ScrollArea>();
    sa.layout().preferred = wb::Size{200, 100};
    sa.layout().crossAlign = wb::Align::Start;
    int clicks = 0;
    auto& b = sa.add<wb::Button>("b");
    b.layout().preferred.h = 40;
    b.onClick([&] { ++clicks; });
    sa.add<wb::Widget>().layout().preferred.h = 300;
    ctx.update(0);
    sa.setScrollOffset({0, 20});
    ctx.update(0);
    CHECK(b.bounds().y == doctest::Approx(80));  // 80..120, the viewport starts at 100
    ptr(ctx, win, PointerAction::Down, {50, 90});
    ptr(ctx, win, PointerAction::Up, {50, 90});
    CHECK(clicks == 0);
    ptr(ctx, win, PointerAction::Down, {50, 110});
    ptr(ctx, win, PointerAction::Up, {50, 110});
    CHECK(clicks == 1);
}

TEST_CASE("a touch drag beyond the slop pans and cancels the child's press") {
    Fixture f;
    f.ctx.update(0);
    CHECK(f.b(1).bounds().y == doctest::Approx(40));
    ptr(f.ctx, f.win, PointerAction::Down, {50, 50}, PointerType::Touch, 1);
    CHECK((f.b(1).state() & wb::WidgetState::Pressed) != 0);
    ptr(f.ctx, f.win, PointerAction::Move, {50, 30}, PointerType::Touch, 1);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(20));
    CHECK((f.b(1).state() & wb::WidgetState::Pressed) == 0);
    CHECK(f.b(1).bounds().y == doctest::Approx(20));
    // 1:1 from here on, also back past the start.
    ptr(f.ctx, f.win, PointerAction::Move, {52, 10}, PointerType::Touch, 1);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(40));
    ptr(f.ctx, f.win, PointerAction::Move, {50, 45}, PointerType::Touch, 1);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(5));
    ptr(f.ctx, f.win, PointerAction::Up, {50, 45}, PointerType::Touch, 1);
    CHECK(f.clicks[1] == 0);
    CHECK(f.clicks[0] == 0);
    CHECK((f.b(1).state() & wb::WidgetState::Pressed) == 0);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(5));
}

TEST_CASE("a touch movement within the slop still clicks") {
    Fixture f;
    f.ctx.update(0);
    ptr(f.ctx, f.win, PointerAction::Down, {50, 50}, PointerType::Touch, 1);
    ptr(f.ctx, f.win, PointerAction::Move, {50, 45}, PointerType::Touch, 1);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
    ptr(f.ctx, f.win, PointerAction::Move, {50, 58}, PointerType::Touch, 1);  // 8: not more than 8
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
    CHECK((f.b(1).state() & wb::WidgetState::Pressed) != 0);
    ptr(f.ctx, f.win, PointerAction::Up, {50, 58}, PointerType::Touch, 1);
    CHECK(f.clicks[1] == 1);
}

TEST_CASE("a touch drag across the scroll axis does not pan a vertical ScrollArea") {
    Fixture f;
    f.ctx.update(0);
    ptr(f.ctx, f.win, PointerAction::Down, {50, 50}, PointerType::Touch, 1);
    ptr(f.ctx, f.win, PointerAction::Move, {150, 52}, PointerType::Touch, 1);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
    CHECK((f.b(1).state() & wb::WidgetState::Pressed) != 0);
    ptr(f.ctx, f.win, PointerAction::Up, {150, 52}, PointerType::Touch, 1);
}

TEST_CASE("a touch pan across a nested ScrollArea's axis pans the outer one") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 300}});
    auto& col = win.root().add<wb::Column>();
    auto& outer = col.add<wb::ScrollArea>().setDirections(true, false);
    outer.layout().preferred = wb::Size{200, 200};
    outer.layout().crossAlign = wb::Align::Start;
    auto& row = outer.add<wb::Row>();
    auto& inner = row.add<wb::ScrollArea>();
    inner.layout().preferred = wb::Size{150, 100};
    inner.layout().crossAlign = wb::Align::Start;
    auto& b = inner.add<wb::Button>("b");
    b.layout().preferred.h = 300;
    row.add<wb::Widget>().layout().preferred = wb::Size{300, 10};
    int clicks = 0;
    b.onClick([&] { ++clicks; });
    ctx.update(0);
    ptr(ctx, win, PointerAction::Down, {100, 50}, PointerType::Touch, 3);
    ptr(ctx, win, PointerAction::Move, {70, 52}, PointerType::Touch, 3);
    CHECK(outer.scrollOffset().x == doctest::Approx(30));
    CHECK(inner.scrollOffset().y == doctest::Approx(0));
    ptr(ctx, win, PointerAction::Move, {60, 20}, PointerType::Touch, 3);  // the outer keeps it
    CHECK(outer.scrollOffset().x == doctest::Approx(40));
    CHECK(inner.scrollOffset().y == doctest::Approx(0));
    ptr(ctx, win, PointerAction::Up, {60, 20}, PointerType::Touch, 3);
    CHECK(clicks == 0);
}

TEST_CASE("a Slider keeps its horizontal touch drag inside a ScrollArea") {
    Fixture f(0);
    auto& s = f.sa.add<wb::Slider>(0, 100, 0);
    s.layout().preferred.w = 200;  // thumb centres span 8..192
    f.sa.add<wb::Widget>().layout().preferred.h = 300;
    f.ctx.update(0);
    const float y = s.bounds().center().y;
    ptr(f.ctx, f.win, PointerAction::Down, {8, y}, PointerType::Touch, 1);
    CHECK(s.value() == doctest::Approx(0));
    ptr(f.ctx, f.win, PointerAction::Move, {100, y + 3}, PointerType::Touch, 1);
    CHECK(s.value() == doctest::Approx(50));
    ptr(f.ctx, f.win, PointerAction::Move, {192, y}, PointerType::Touch, 1);
    CHECK(s.value() == doctest::Approx(100));
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
    ptr(f.ctx, f.win, PointerAction::Up, {192, y}, PointerType::Touch, 1);
}

TEST_CASE("a touch drag on a Slider beyond the vertical slop moves the Slider and does not pan") {
    Fixture f(0);
    f.sa.add<wb::Widget>().layout().preferred.h = 50;
    auto& s = f.sa.add<wb::Slider>(0, 100, 0);
    s.layout().preferred.w = 200;
    f.sa.add<wb::Widget>().layout().preferred.h = 300;
    f.ctx.update(0);
    const float y = s.bounds().center().y;
    ptr(f.ctx, f.win, PointerAction::Down, {8, y}, PointerType::Touch, 1);
    ptr(f.ctx, f.win, PointerAction::Move, {100, y - 30}, PointerType::Touch, 1);
    CHECK(s.value() == doctest::Approx(50));
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
    ptr(f.ctx, f.win, PointerAction::Move, {150, y - 60}, PointerType::Touch, 1);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
    CHECK(s.value() > 70);
    ptr(f.ctx, f.win, PointerAction::Up, {150, y - 60}, PointerType::Touch, 1);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
}

TEST_CASE("the mouse drags the scrollbar thumb proportionally and never drags content") {
    Fixture f(0);
    auto& b = f.sa.add<wb::Button>("b");
    b.layout().preferred.h = 40;
    int clicks = 0;
    b.onClick([&] { ++clicks; });
    f.sa.add<wb::Widget>().layout().preferred.h = 260;  // content 300
    f.ctx.update(0);

    // Dragging the content with the mouse: no scroll, and the button still clicks.
    ptr(f.ctx, f.win, PointerAction::Down, {50, 20});
    ptr(f.ctx, f.win, PointerAction::Move, {50, 0});
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
    ptr(f.ctx, f.win, PointerAction::Move, {50, 20});
    ptr(f.ctx, f.win, PointerAction::Up, {50, 20});
    CHECK(clicks == 1);

    // Track: x 192..198, y 2..98 (96 long). Thumb: max(24, 100 * 100 / 300) = 33.33 long,
    // so it travels 62.67 for an offset range of 200.
    const float travel = 96.f - 100.f * 100.f / 300.f;
    ptr(f.ctx, f.win, PointerAction::Down, {195, 10});  // on the button's x range but the bar
    CHECK(clicks == 1);
    CHECK((b.state() & wb::WidgetState::Pressed) == 0);
    ptr(f.ctx, f.win, PointerAction::Move, {195, 10 + travel / 2});
    CHECK(f.sa.scrollOffset().y == doctest::Approx(100));
    ptr(f.ctx, f.win, PointerAction::Move, {150, 10 + travel * 2});  // clamped at the end
    CHECK(f.sa.scrollOffset().y == doctest::Approx(200));
    ptr(f.ctx, f.win, PointerAction::Move, {195, 10 + travel / 4});
    CHECK(f.sa.scrollOffset().y == doctest::Approx(50));
    ptr(f.ctx, f.win, PointerAction::Up, {195, 10 + travel / 4});
    CHECK(clicks == 1);
    ptr(f.ctx, f.win, PointerAction::Move, {195, 90});  // released: no longer dragging
    CHECK(f.sa.scrollOffset().y == doctest::Approx(50));

    // Clicking the track below the thumb pages by the viewport minus 16.
    ptr(f.ctx, f.win, PointerAction::Down, {195, 95});
    ptr(f.ctx, f.win, PointerAction::Up, {195, 95});
    CHECK(f.sa.scrollOffset().y == doctest::Approx(50 + 84));
    // Hovering the bar hovers the ScrollArea (thumb:hover).
    CHECK((f.sa.state() & wb::WidgetState::Hovered) != 0);
    CHECK(f.ctx.theme().resolve("ScrollArea", "", wb::WidgetState::Hovered, "thumb").background.a == 0xB3);
}

TEST_CASE("Tab to a clipped child scrolls it into view") {
    Fixture f;
    f.ctx.update(0);
    for (int i = 0; i < 5; ++i) key(f.ctx, f.win, wb::Key::Tab);
    REQUIRE(f.b(4).hasFocus());
    // The focus ring (2 outside the bounds) is revealed too.
    CHECK(bottom(f.b(4).bounds()) + 2 == doctest::Approx(bottom(f.sa.bounds())));
    CHECK(f.sa.scrollOffset().y == doctest::Approx(102));
    // Back up to the first: its top aligns with the viewport top (the ring above it is clamped).
    for (int i = 0; i < 4; ++i) key(f.ctx, f.win, wb::Key::Tab, true);
    REQUIRE(f.b(0).hasFocus());
    CHECK(f.b(0).bounds().y == doctest::Approx(f.sa.bounds().y));
    // Spatial (arrow) navigation reveals too.
    key(f.ctx, f.win, wb::Key::Down);
    key(f.ctx, f.win, wb::Key::Down);
    key(f.ctx, f.win, wb::Key::Down);
    REQUIRE(f.b(3).hasFocus());
    CHECK(bottom(f.b(3).bounds()) + 2 == doctest::Approx(bottom(f.sa.bounds())));
}

TEST_CASE("scrollIntoView reveals through nested ScrollAreas") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 300}});
    auto& col = win.root().add<wb::Column>();
    auto& outer = col.add<wb::ScrollArea>();
    outer.layout().preferred = wb::Size{200, 100};
    outer.layout().crossAlign = wb::Align::Start;
    outer.add<wb::Widget>().layout().preferred.h = 150;
    auto& inner = outer.add<wb::ScrollArea>();
    inner.layout().preferred.h = 80;
    inner.add<wb::Widget>().layout().preferred.h = 200;
    auto& b = inner.add<wb::Button>("deep");
    b.layout().preferred.h = 40;
    outer.add<wb::Widget>().layout().preferred.h = 150;
    ctx.update(0);
    b.scrollIntoView();
    ctx.update(0);
    CHECK(inner.scrollOffset().y == doctest::Approx(160));
    const wb::Rect v = b.visibleBounds();
    CHECK(v.h == doctest::Approx(40));
    CHECK(bottom(b.bounds()) <= bottom(outer.bounds()) + 0.01f);
    CHECK(b.bounds().y >= outer.bounds().y - 0.01f);
}

TEST_CASE("hover follows content moved by scrolling") {
    Fixture f;
    f.ctx.update(0);
    ptr(f.ctx, f.win, PointerAction::Move, {50, 20});
    CHECK((f.b(0).state() & wb::WidgetState::Hovered) != 0);
    wheel(f.ctx, f.win, {50, 20}, {0, -1});  // offset 48: y 20 is content 68, in b1
    CHECK((f.b(0).state() & wb::WidgetState::Hovered) == 0);
    CHECK((f.b(1).state() & wb::WidgetState::Hovered) != 0);
    f.sa.setScrollOffset({0, 90});  // content 110: b2
    f.ctx.update(0);
    CHECK((f.b(1).state() & wb::WidgetState::Hovered) == 0);
    CHECK((f.b(2).state() & wb::WidgetState::Hovered) != 0);
    key(f.ctx, f.win, wb::Key::Tab);  // focus b0, scrolling to the top: b0 is under the mouse
    REQUIRE(f.b(0).hasFocus());
    CHECK((f.b(0).state() & wb::WidgetState::Hovered) != 0);
    CHECK((f.b(2).state() & wb::WidgetState::Hovered) == 0);
}

TEST_CASE("a popup anchored inside a ScrollArea closes when its anchor scrolls out") {
    Fixture f;
    auto& pop = f.win.overlay().add<wb::Popup>();
    pop.add<wb::Label>("tip");
    int closed = 0;
    pop.closed.connect([&] { ++closed; });
    f.ctx.update(0);
    pop.open(f.b(1));
    f.ctx.update(0);
    REQUIRE(pop.isOpen());
    wheel(f.ctx, f.win, {195, 90}, {0, -1});  // b1 at -8..32: partly visible
    CHECK(pop.isOpen());
    CHECK(pop.bounds().y == doctest::Approx(32 + 4));  // it followed its anchor
    wheel(f.ctx, f.win, {195, 90}, {0, -1});  // b1 at -56..-16: gone
    CHECK_FALSE(pop.isOpen());
    CHECK(closed == 1);
}

TEST_CASE("PageDown and End scroll when they bubble unhandled") {
    Fixture f;
    f.ctx.update(0);
    f.b(0).focus();
    key(f.ctx, f.win, wb::Key::PageDown);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(84));
    key(f.ctx, f.win, wb::Key::End);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(300));
    key(f.ctx, f.win, wb::Key::PageUp);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(216));
    key(f.ctx, f.win, wb::Key::Home);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
    CHECK(f.b(0).hasFocus());  // the keys only scroll

    // A focused Slider handles PageDown itself: nothing scrolls.
    auto& s = f.sa.add<wb::Slider>(0, 100, 50);
    f.ctx.update(0);
    s.focus();
    key(f.ctx, f.win, wb::Key::PageDown);
    CHECK(s.value() == doctest::Approx(40));
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
}

TEST_CASE("scrollToChild before the first arrange reveals the child after it") {
    Fixture f;
    f.sa.scrollToChild(f.b(7));  // never laid out yet
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
    f.ctx.update(0);  // one layout pass: revealed and re-placed in the same arrange
    CHECK(f.sa.scrollOffset().y == doctest::Approx(220));
    CHECK(bottom(f.b(7).bounds()) == doctest::Approx(bottom(f.sa.bounds())));
    CHECK(f.b(6).bounds().y == doctest::Approx(240 - 220));
    // Applied once: a later layout keeps the user's scroll.
    wheel(f.ctx, f.win, {50, 50}, {0, 1});
    CHECK(f.sa.scrollOffset().y == doctest::Approx(172));
    f.sa.invalidateLayout();
    f.ctx.update(0);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(172));
}

TEST_CASE("scrollToChild reveals a laid-out child at once") {
    Fixture f;
    f.ctx.update(0);
    f.sa.scrollToChild(f.b(5));
    CHECK(f.sa.scrollOffset().y == doctest::Approx(140));
    CHECK(bottom(f.b(5).bounds()) == doctest::Approx(100));
    f.sa.scrollToChild(f.b(1));  // above: aligns its top
    CHECK(f.sa.scrollOffset().y == doctest::Approx(40));
    f.ctx.update(0);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(40));
    CHECK(f.b(1).bounds().y == doctest::Approx(0));
    // A child taller than the viewport aligns its top.
    auto& tall = f.sa.add<wb::Widget>();
    tall.layout().preferred.h = 150;
    f.ctx.update(0);
    f.sa.scrollToChild(tall);
    CHECK(tall.bounds().y == doctest::Approx(0));
}

TEST_CASE("a scrollToChild request whose child is removed is dropped") {
    Fixture f;
    f.sa.scrollToChild(f.b(9));
    f.b(9).remove();
    f.ctx.update(0);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
    // Not a descendant: ignored.
    auto& other = f.col.add<wb::Button>("outside");
    f.sa.scrollToChild(other);
    f.ctx.update(0);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
}

TEST_CASE("a ScrollArea inside a popup scrolls and reveals on the popup's first open") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 400}});
    auto& col = win.root().add<wb::Column>();
    auto& anchor = col.add<wb::Button>("open");
    anchor.layout().crossAlign = wb::Align::Start;
    auto& pop = win.overlay().add<wb::Popup>();
    pop.layout().maxSize.h = 120;
    auto& sa = pop.add<wb::ScrollArea>();
    std::vector<wb::Button*> items;
    for (int i = 0; i < 10; ++i) {
        auto& b = sa.add<wb::Button>("item");
        b.layout().preferred.h = 30;
        items.push_back(&b);
    }
    ctx.update(0);
    sa.scrollToChild(*items[8]);  // the list has never been arranged
    pop.open(anchor);
    ctx.update(0);
    REQUIRE(pop.isOpen());
    CHECK(pop.bounds().h == doctest::Approx(120));
    const wb::Rect v = sa.bounds();
    CHECK(v.h < 120);
    CHECK(items[8]->bounds().y >= v.y - 0.01f);
    CHECK(bottom(items[8]->bounds()) == doctest::Approx(bottom(v)));
    const float before = sa.scrollOffset().y;
    wheel(ctx, win, v.center(), {0, 1});
    CHECK(sa.scrollOffset().y == doctest::Approx(before - 48));
    CHECK(pop.isOpen());
}

TEST_CASE("scrolled is emitted after layout, never in the middle of an arrange") {
    Fixture f;
    f.ctx.update(0);
    std::vector<float> seen;
    f.sa.scrolled.connect([&](wb::Vec2 v) {
        seen.push_back(v.y);
        // Changing the tree here would invalidate an arrange in progress.
        f.sa.add<wb::Widget>().layout().preferred.h = 1;
    });
    wheel(f.ctx, f.win, {50, 50}, {0, -1});
    REQUIRE(seen.size() == 1);
    CHECK(seen[0] == doctest::Approx(48));
    // Removing content re-clamps the offset during the arrange; scrolled follows after it.
    f.sa.setScrollOffset({0, 300});
    f.ctx.update(0);
    REQUIRE(seen.size() == 2);
    for (int i = 9; i >= 2; --i) f.b(i).remove();
    f.ctx.update(0);
    REQUIRE(seen.size() == 3);
    CHECK(seen[2] == doctest::Approx(f.sa.scrollOffset().y));
    CHECK(f.sa.scrollOffset().y < 300);
    // A scrollToChild request applied inside the arrange.
    f.sa.setScrollOffset({0, 0});
    f.ctx.update(0);
    const auto n = seen.size();
    auto& last = f.sa.add<wb::Button>("late");
    last.layout().preferred.h = 40;
    f.sa.scrollToChild(last);
    f.ctx.update(0);
    REQUIRE(seen.size() == n + 1);
    CHECK(seen.back() == doctest::Approx(f.sa.scrollOffset().y));
    CHECK(f.sa.scrollOffset().y > 0);
}

TEST_CASE("no scrolled handler runs inside an arrange, whatever changed the offset") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 300}});
    auto& probe = win.root().add<ArrangeProbe>();
    auto& sa = probe.add<wb::ScrollArea>();
    sa.layout().preferred = wb::Size{200, 100};
    std::vector<wb::Widget*> kids;
    for (int i = 0; i < 10; ++i) {
        auto& k = sa.add<wb::Widget>();
        k.layout().preferred.h = 40;
        kids.push_back(&k);
    }
    int calls = 0;
    sa.scrolled.connect([&](wb::Vec2) {
        ++calls;
        CHECK_FALSE(probe.arranging);
    });
    ctx.update(0);
    sa.scrollToChild(*kids[9]);  // revealed at once (laid out), then again in the arrange
    ctx.update(0);
    CHECK(calls == 1);
    auto& late = sa.add<wb::Widget>();
    late.layout().preferred.h = 40;
    sa.scrollToChild(late);  // not laid out: revealed inside the arrange only
    ctx.update(0);
    CHECK(calls == 2);
    for (int i = 9; i >= 1; --i) kids[static_cast<std::size_t>(i)]->remove();  // re-clamp
    ctx.update(0);
    CHECK(calls == 3);
    CHECK(sa.scrollOffset().y == doctest::Approx(0));
}

TEST_CASE("removing a ScrollArea from its scrolled handler is safe") {
    Fixture f;
    f.ctx.update(0);
    f.sa.scrolled.connect([&](wb::Vec2) { f.sa.remove(); });
    wheel(f.ctx, f.win, {50, 50}, {0, -1});
    CHECK(f.col.children().empty());
    f.ctx.update(0);
}

TEST_CASE("a ScrollArea measures its content clamped to the available size, so it stretches") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 300}});
    auto& col = win.root().add<wb::Column>();
    auto& sa = col.add<wb::ScrollArea>();
    sa.add<wb::Widget>().layout().preferred = wb::Size{50, 1000};
    col.add<wb::Widget>().layout().preferred.h = 20;
    ctx.update(0);
    CHECK(sa.bounds().h <= 300);
    CHECK(sa.measure({300, 120}).h == doctest::Approx(120));
    CHECK(sa.measure({300, 2000}).h == doctest::Approx(1000));
    CHECK(sa.typeName() == "ScrollArea");
    CHECK(sa.role() == wb::Role::ScrollArea);
    CHECK(sa.hitTestVisible());
    auto& small = col.add<wb::ScrollArea>();
    small.add<wb::Widget>().layout().preferred = wb::Size{50, 30};
    small.layout().stretch = 1;
    ctx.update(0);
    CHECK(small.measure({300, 300}).h == doctest::Approx(30));
}

TEST_CASE("a touch tap on the scrollbar strip clicks the row under it") {
    Fixture f;
    f.ctx.update(0);
    ptr(f.ctx, f.win, PointerAction::Down, {195, 20}, PointerType::Touch, 1);  // on the thumb
    ptr(f.ctx, f.win, PointerAction::Up, {195, 20}, PointerType::Touch, 1);
    CHECK(f.clicks[0] == 1);
    ptr(f.ctx, f.win, PointerAction::Down, {195, 90}, PointerType::Touch, 1);  // on the track
    ptr(f.ctx, f.win, PointerAction::Up, {195, 90}, PointerType::Touch, 1);
    CHECK(f.clicks[2] == 1);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
    // A touch drag starting on the strip pans like anywhere else.
    ptr(f.ctx, f.win, PointerAction::Down, {195, 60}, PointerType::Touch, 1);
    ptr(f.ctx, f.win, PointerAction::Move, {195, 40}, PointerType::Touch, 1);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(20));
    ptr(f.ctx, f.win, PointerAction::Up, {195, 40}, PointerType::Touch, 1);
    // The pen, like the mouse, drags the thumb.
    f.sa.setScrollOffset({0, 0});
    f.ctx.update(0);
    ptr(f.ctx, f.win, PointerAction::Down, {195, 10}, PointerType::Pen, 2);
    ptr(f.ctx, f.win, PointerAction::Move, {195, 20}, PointerType::Pen, 2);
    CHECK(f.sa.scrollOffset().y > 0);
    ptr(f.ctx, f.win, PointerAction::Up, {195, 20}, PointerType::Pen, 2);
    CHECK(f.clicks[0] == 1);
}

TEST_CASE("setScrollOffset is applied at the next layout, after content added in the same frame") {
    Fixture f;
    f.ctx.update(0);
    for (int i = 0; i < 10; ++i) f.sa.add<wb::Widget>().layout().preferred.h = 40;
    f.sa.setScrollOffset({0, 500});  // the last layout's content only reaches 300
    f.ctx.update(0);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(500));
    CHECK(f.b(0).bounds().y == doctest::Approx(-500));
    // Still clamped to the new content.
    f.sa.setScrollOffset({0, 5000});
    f.ctx.update(0);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(700));
    // Input after the request wins over it.
    f.sa.setScrollOffset({0, 100});
    f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{{50, 50}, {0, 1}});
    f.ctx.update(0);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(52));
}

namespace {
// Consumes pointer Downs only, so the ScrollArea above it never sees where the gesture began.
struct DownEater : wb::Widget {
    bool handleEvent(const wb::Event& e) override {
        auto* p = std::get_if<wb::PointerEvent>(&e);
        return p && p->action == wb::PointerAction::Down;
    }
};
}  // namespace

TEST_CASE("a pan ended by a nested ScrollArea leaves no stale touch in the outer one") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 300}});
    auto& col = win.root().add<wb::Column>();
    auto& outer = col.add<wb::ScrollArea>().setDirections(true, false);
    outer.layout().preferred = wb::Size{200, 200};
    outer.layout().crossAlign = wb::Align::Start;
    auto& row = outer.add<wb::Row>();
    auto& inner = row.add<wb::ScrollArea>();
    inner.layout().preferred = wb::Size{150, 100};
    inner.layout().crossAlign = wb::Align::Start;
    inner.add<wb::Button>("b").layout().preferred.h = 300;
    auto& eater = row.add<DownEater>();
    eater.layout().preferred = wb::Size{100, 100};
    eater.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    // Finger 7 pans the inner list; the inner one consumes the Up.
    ptr(ctx, win, PointerAction::Down, {100, 50}, PointerType::Touch, 7);
    ptr(ctx, win, PointerAction::Move, {100, 20}, PointerType::Touch, 7);
    CHECK(inner.scrollOffset().y == doctest::Approx(30));
    ptr(ctx, win, PointerAction::Up, {100, 20}, PointerType::Touch, 7);
    // The same id lands on a widget that eats the Down: no ScrollArea saw it, so none pans.
    ptr(ctx, win, PointerAction::Down, {170, 50}, PointerType::Touch, 7);
    ptr(ctx, win, PointerAction::Move, {60, 50}, PointerType::Touch, 7);  // 40 left of the old Down
    CHECK(outer.scrollOffset().x == doctest::Approx(0));
    ptr(ctx, win, PointerAction::Up, {60, 50}, PointerType::Touch, 7);
}

TEST_CASE("a small viewport still pages by half its size") {
    Fixture f;
    f.sa.layout().preferred = wb::Size{200, 12};
    f.ctx.update(0);
    f.b(0).focus();
    key(f.ctx, f.win, wb::Key::PageDown);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(6));
    // The track click uses the same amount (track 2..10 at x 192..198, the thumb fills it).
    f.sa.layout().preferred = wb::Size{200, 40};
    f.ctx.update(0);
    f.sa.setScrollOffset({0, 0});
    f.ctx.update(0);
    ptr(f.ctx, f.win, PointerAction::Down, {195, 35});
    ptr(f.ctx, f.win, PointerAction::Up, {195, 35});
    CHECK(f.sa.scrollOffset().y == doctest::Approx(24));
}

TEST_CASE("a scroll moves a Button's text with the Button") {
    Fixture f;
    f.ctx.update(0);
    wheel(f.ctx, f.win, {50, 50}, {0, -1});
    REQUIRE(f.sa.scrollOffset().y == doctest::Approx(wb::ScrollArea::kWheelStep));
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    // Glyph quads of "b1" (MonoTestFont, foreground colour) lie inside b1's content box.
    const wb::Rect b1 = f.b(1).bounds();
    const std::uint32_t fg = f.b(1).style().foreground.packABGR();
    int inside = 0;
    for (const auto& cmd : dl.commands) {
        if (cmd.effect == wb::Effect::Solid || cmd.effect == wb::Effect::Shadow) continue;
        for (std::uint32_t i = cmd.indexOffset; i < cmd.indexOffset + cmd.indexCount; ++i) {
            const auto& v = dl.vertices[dl.indices[i]];
            if (v.color == fg && v.pos.y >= b1.y && v.pos.y <= b1.y + b1.h) ++inside;
        }
    }
    CHECK(inside == 2 * 6);  // two glyph quads
}

TEST_CASE("keyboard focus reveals a child with its focus ring inside the viewport") {
    Fixture f;
    f.ctx.update(0);
    for (int i = 0; i < 5; ++i) key(f.ctx, f.win, wb::Key::Tab);
    REQUIRE(f.b(4).hasFocus());
    const wb::FocusRing ring = f.b(4).style().focusRing;
    const float out = ring.offset + ring.width;
    CHECK(out > 0);
    CHECK(bottom(f.b(4).bounds()) + out == doctest::Approx(bottom(f.sa.bounds())));
    for (int i = 0; i < 3; ++i) key(f.ctx, f.win, wb::Key::Tab, true);
    REQUIRE(f.b(1).hasFocus());
    CHECK(f.b(1).bounds().y - out == doctest::Approx(f.sa.bounds().y));
}

TEST_CASE("onScrolled connects a handler and chains") {
    Fixture f;
    std::vector<float> seen;
    wb::ScrollArea& same = f.sa.onScrolled([&](wb::Vec2 o) { seen.push_back(o.y); });
    CHECK(&same == &f.sa);
    f.ctx.update(0);
    wheel(f.ctx, f.win, {50, 50}, {0, -1});
    CHECK(seen == std::vector<float>{wb::ScrollArea::kWheelStep});
}

namespace {

// An ancestor that records the keys that bubble up to it.
struct KeyCatcher : wb::Column {
    int keys = 0;
    bool handleEvent(const wb::Event& e) override {
        if (std::get_if<wb::KeyEvent>(&e)) ++keys;
        return false;
    }
};

// A 300 x 200 window with a ScrollArea of `n` Labels 40 high, `buttons` of them Buttons.
struct LabelFixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    KeyCatcher& catcher = win.root().add<KeyCatcher>();
    wb::ScrollArea& sa = catcher.add<wb::ScrollArea>();
    std::vector<wb::Widget*> items;

    explicit LabelFixture(int n = 20, int buttonAt = -1) {
        sa.layout().preferred = wb::Size{300, 200};
        for (int i = 0; i < n; ++i) {
            wb::Widget* w;
            if (i == buttonAt) w = &sa.add<wb::Button>("b");
            else w = &sa.add<wb::Label>("l" + std::to_string(i));
            w->layout().preferred.h = 40;
            items.push_back(w);
        }
        ctx.update(0);
    }
};

void pad(wb::Context& c, wb::Window& w, wb::GamepadButton b) {
    c.queueEvent(w.id(), wb::GamepadEvent{b, true});
    c.update(0);
}

}  // namespace

TEST_CASE("an overflowing scroll area of labels is a Tab stop") {
    LabelFixture f;
    REQUIRE(f.sa.scrollOffset().y == 0);
    CHECK(f.sa.focusable());
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(f.sa.hasFocus());
}

TEST_CASE("a scroll area with a focusable child is not a Tab stop") {
    LabelFixture f(20, 3);
    CHECK_FALSE(f.sa.focusable());
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK_FALSE(f.sa.hasFocus());
    CHECK(f.items[3]->hasFocus());
}

TEST_CASE("a scroll area with nothing to scroll is not a Tab stop") {
    LabelFixture f(2);
    CHECK_FALSE(f.sa.focusable());
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK_FALSE(f.sa.hasFocus());
}

TEST_CASE("clicking a scroll area of labels focuses it and PageDown scrolls it") {
    LabelFixture f;
    ptr(f.ctx, f.win, PointerAction::Down, {50, 50});
    ptr(f.ctx, f.win, PointerAction::Up, {50, 50});
    CHECK(f.sa.hasFocus());
    key(f.ctx, f.win, wb::Key::PageDown);
    CHECK(f.sa.scrollOffset().y > 0);
}

TEST_CASE("arrows scroll a focused scroll area by a line and stop being consumed at the end") {
    LabelFixture f;
    key(f.ctx, f.win, wb::Key::Tab);
    REQUIRE(f.sa.hasFocus());
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(f.sa.scrollOffset().y == wb::ScrollArea::kLineStep);
    CHECK(f.catcher.keys == 0);  // consumed here
    key(f.ctx, f.win, wb::Key::Up);
    CHECK(f.sa.scrollOffset().y == 0);
    key(f.ctx, f.win, wb::Key::Up);  // at the start: not consumed
    CHECK(f.catcher.keys == 1);
    key(f.ctx, f.win, wb::Key::End);
    const int before = f.catcher.keys;
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(f.catcher.keys == before + 1);
}

TEST_CASE("arrows from a focused child still move focus") {
    LabelFixture f(20, -1);
    auto& a = f.sa.add<wb::Button>("a");
    auto& b = f.sa.add<wb::Button>("b");
    a.layout().preferred.h = 40;
    b.layout().preferred.h = 40;
    f.ctx.update(0);
    a.focus();
    REQUIRE(a.hasFocus());
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(b.hasFocus());
}

TEST_CASE("Always and Never override the automatic rule") {
    LabelFixture few(2);
    few.sa.setKeyboardScroll(wb::KeyboardScroll::Always);
    CHECK(few.sa.keyboardScroll() == wb::KeyboardScroll::Always);
    CHECK(few.sa.focusable());
    LabelFixture many(20);
    many.sa.setKeyboardScroll(wb::KeyboardScroll::Never);
    CHECK_FALSE(many.sa.focusable());
    key(many.ctx, many.win, wb::Key::Tab);
    CHECK_FALSE(many.sa.hasFocus());
}

TEST_CASE("the D-pad scrolls a focused scroll area") {
    LabelFixture f;
    key(f.ctx, f.win, wb::Key::Tab);
    REQUIRE(f.sa.hasFocus());
    pad(f.ctx, f.win, wb::GamepadButton::DPadDown);
    CHECK(f.sa.scrollOffset().y == wb::ScrollArea::kLineStep);
    pad(f.ctx, f.win, wb::GamepadButton::DPadUp);
    CHECK(f.sa.scrollOffset().y == 0);
}

TEST_CASE("a focused scroll area that stops overflowing keeps focus and scrolls nothing") {
    LabelFixture f;
    key(f.ctx, f.win, wb::Key::Tab);
    REQUIRE(f.sa.hasFocus());
    for (std::size_t i = 2; i < f.items.size(); ++i) f.items[i]->setVisible(false);
    f.ctx.update(0);
    CHECK_FALSE(f.sa.focusable());
    CHECK(f.sa.hasFocus());
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(f.sa.scrollOffset().y == 0);
}

TEST_CASE("disabling the only focusable child makes the area a Tab stop at once") {
    LabelFixture f(20, 3);
    REQUIRE_FALSE(f.sa.focusable());
    f.items[3]->setEnabled(false);
    CHECK(f.sa.focusable());
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(f.sa.hasFocus());
    f.items[3]->setEnabled(true);
    CHECK_FALSE(f.sa.focusable());
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(f.items[3]->hasFocus());
}

TEST_CASE("a hidden Button does not count as a focusable descendant") {
    LabelFixture f(20, 3);
    f.items[3]->setVisible(false);
    f.ctx.update(0);
    CHECK(f.sa.focusable());
}

TEST_CASE("a nested overflowing scroll area is the Tab stop and the outer is not") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto& outer = win.root().add<wb::ScrollArea>();
    outer.layout().preferred = wb::Size{300, 200};
    auto& inner = outer.add<wb::ScrollArea>();
    inner.layout().preferred = wb::Size{300, 300};
    for (int i = 0; i < 20; ++i) inner.add<wb::Label>("l").layout().preferred.h = 40;
    for (int i = 0; i < 5; ++i) outer.add<wb::Label>("o").layout().preferred.h = 100;
    ctx.update(0);
    CHECK(inner.focusable());
    CHECK_FALSE(outer.focusable());
    key(ctx, win, wb::Key::Tab);
    CHECK(inner.hasFocus());
}

TEST_CASE("a click inside an area that already has focus within it does not steal focus") {
    LabelFixture f;
    f.sa.setKeyboardScroll(wb::KeyboardScroll::Always);
    auto& child = f.sa.add<wb::Button>("c");
    child.focus();
    f.ctx.update(0);
    // A button is focusable, so Auto would not apply; with Always a click on a label inside
    // must not steal focus from the child.
    REQUIRE(child.hasFocus());
    ptr(f.ctx, f.win, PointerAction::Down, {50, 50});
    ptr(f.ctx, f.win, PointerAction::Up, {50, 50});
    CHECK(child.hasFocus());
}

TEST_CASE("a horizontal-only area scrolls with Left and Right") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto& sa = win.root().add<wb::ScrollArea>();
    sa.setDirections(true, false);
    sa.layout().preferred = wb::Size{300, 200};
    sa.add<wb::Label>("l").layout().preferred.w = 900;
    ctx.update(0);
    key(ctx, win, wb::Key::Tab);
    REQUIRE(sa.hasFocus());
    key(ctx, win, wb::Key::Right);
    CHECK(sa.scrollOffset().x == wb::ScrollArea::kLineStep);
    key(ctx, win, wb::Key::Left);
    CHECK(sa.scrollOffset().x == 0);
}

TEST_CASE("modified arrows do not scroll and bubble") {
    LabelFixture f;
    key(f.ctx, f.win, wb::Key::Tab);
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Down, true, false, {.ctrl = true}});
    f.ctx.update(0);
    CHECK(f.sa.scrollOffset().y == 0);
    CHECK(f.catcher.keys == 1);
}

namespace {

// A 300 x 200 window holding a ScrollArea of 125 Buttons, each 40 high (content 5000).
struct FlingFixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::ScrollArea& sa = win.root().add<wb::ScrollArea>();
    int clicks = 0, downs = 0;

    explicit FlingFixture(int rows = 125) {
        for (int i = 0; i < rows; ++i) {
            auto& b = sa.add<wb::Button>("b");
            b.layout().preferred.h = 40;
            b.onClick([this] { ++clicks; });
        }
        ctx.update(0);
    }
    void pt(PointerAction a, float y, double dt = 0.01) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, {100, y}, 0, 1});
        ctx.update(dt);
    }
    // Pans up by `steps` Moves of `step` units, one per `dt`, then lifts.
    void swipe(int steps, float step, double dt) {
        float y = 150;
        pt(PointerAction::Down, y, dt);
        for (int i = 0; i < steps; ++i) {
            y -= step;
            pt(PointerAction::Move, y, dt);
        }
        pt(PointerAction::Up, y, dt);
    }
};

}  // namespace

TEST_CASE("a fast swipe keeps scrolling after the finger lifts and comes to rest") {
    FlingFixture f;
    f.swipe(5, 20, 0.01);
    const float released = f.sa.scrollOffset().y;
    CHECK(released == doctest::Approx(100));
    CHECK(f.sa.flinging());
    f.ctx.update(0.1);
    CHECK(f.sa.scrollOffset().y > released);
    f.ctx.update(3);
    const float rest = f.sa.scrollOffset().y;
    f.ctx.update(0.5);
    f.ctx.update(0.5);
    CHECK(f.sa.scrollOffset().y == rest);
    CHECK_FALSE(f.sa.flinging());
    CHECK(rest - released == doctest::Approx(2000 * 0.325).epsilon(0.1));
}

TEST_CASE("a slow drag released does not fling") {
    FlingFixture f;
    f.swipe(5, 2, 0.04);  // 10 units in 0.2 s
    CHECK_FALSE(f.sa.flinging());
    const float at = f.sa.scrollOffset().y;
    f.ctx.update(1);
    CHECK(f.sa.scrollOffset().y == at);
}

TEST_CASE("a touch Down stops a fling") {
    FlingFixture f;
    f.swipe(5, 20, 0.01);
    f.ctx.update(0.1);
    REQUIRE(f.sa.flinging());
    f.pt(PointerAction::Down, 100);
    CHECK_FALSE(f.sa.flinging());
    const float at = f.sa.scrollOffset().y;
    f.ctx.update(1);
    CHECK(f.sa.scrollOffset().y == at);
}

TEST_CASE("the wheel stops a fling") {
    FlingFixture f;
    f.swipe(5, 20, 0.01);
    REQUIRE(f.sa.flinging());
    wheel(f.ctx, f.win, {100, 100}, {0, -1});
    CHECK_FALSE(f.sa.flinging());
}

TEST_CASE("setScrollOffset stops a fling") {
    FlingFixture f;
    f.swipe(5, 20, 0.01);
    REQUIRE(f.sa.flinging());
    f.sa.setScrollOffset({0, 40});
    CHECK_FALSE(f.sa.flinging());
    f.ctx.update(1);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(40));
}

TEST_CASE("a tap that stops a fling clicks nothing") {
    FlingFixture f;
    f.swipe(5, 20, 0.01);
    f.ctx.update(0.1);
    REQUIRE(f.sa.flinging());
    f.pt(PointerAction::Down, 100);
    f.pt(PointerAction::Up, 100);
    CHECK(f.clicks == 0);
    // The next tap clicks.
    f.pt(PointerAction::Down, 100);
    f.pt(PointerAction::Up, 100);
    CHECK(f.clicks == 1);
}

TEST_CASE("a fling stops at the end of the content") {
    FlingFixture f(12);  // content 480, viewport 200
    f.swipe(5, 40, 0.01);
    f.ctx.update(5);
    CHECK_FALSE(f.sa.flinging());
    CHECK(f.sa.scrollOffset().y == doctest::Approx(480 - 200));
}

TEST_CASE("a fling emits scrolled") {
    FlingFixture f;
    int n = 0;
    f.sa.onScrolled([&](wb::Vec2) { ++n; });
    f.swipe(5, 20, 0.01);
    const int before = n;
    f.ctx.update(0.1);
    CHECK(n > before);
}

TEST_CASE("hiding the scroll area stops its fling") {
    FlingFixture f;
    f.swipe(5, 20, 0.01);
    REQUIRE(f.sa.flinging());
    f.sa.setVisible(false);
    f.ctx.update(0.1);
    f.ctx.update(0.1);
    CHECK_FALSE(f.sa.flinging());
}

TEST_CASE("removing the scroll area mid-fling is safe") {
    FlingFixture f;
    f.swipe(5, 20, 0.01);
    REQUIRE(f.sa.flinging());
    f.sa.remove();
    f.ctx.update(0.1);
    f.ctx.update(1);
}

TEST_CASE("a finger that rests before lifting flings slower or not at all") {
    FlingFixture a, b, c;
    a.swipe(5, 20, 0.01);
    const float base = a.sa.scrollOffset().y;
    a.ctx.update(5);
    const float full = a.sa.scrollOffset().y - base;
    // Rest 0.05 s: the window holds a slower stretch, so the fling is much shorter.
    float y = 150;
    b.pt(PointerAction::Down, y);
    for (int i = 0; i < 5; ++i) b.pt(PointerAction::Move, y -= 20);
    b.ctx.update(0.05);
    b.pt(PointerAction::Up, y);
    const float baseB = b.sa.scrollOffset().y;
    b.ctx.update(5);
    CHECK(b.sa.scrollOffset().y - baseB < full * 0.6);
    // Rest 0.09 s: nothing moved in the last 0.1 s, so no fling.
    y = 150;
    c.pt(PointerAction::Down, y);
    for (int i = 0; i < 5; ++i) c.pt(PointerAction::Move, y -= 20);
    c.ctx.update(0.09);
    c.pt(PointerAction::Up, y);
    CHECK_FALSE(c.sa.flinging());
}

TEST_CASE("a downward swipe flings toward the start") {
    FlingFixture f;
    f.sa.setScrollOffset({0, 2000});
    f.ctx.update(0);
    float y = 20;
    f.pt(PointerAction::Down, y);
    for (int i = 0; i < 5; ++i) f.pt(PointerAction::Move, y += 20);
    f.pt(PointerAction::Up, y);
    const float released = f.sa.scrollOffset().y;
    REQUIRE(f.sa.flinging());
    f.ctx.update(0.1);
    CHECK(f.sa.scrollOffset().y < released);
    f.ctx.update(5);
    CHECK(released - f.sa.scrollOffset().y == doctest::Approx(2000 * 0.325).epsilon(0.1));
}

TEST_CASE("a horizontal-only area flings horizontally") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto& sa = win.root().add<wb::ScrollArea>();
    sa.setDirections(true, false);
    sa.add<wb::Widget>().layout().preferred.w = 5000;
    ctx.update(0);
    auto ev = [&](PointerAction a, float x) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, {x, 100}, 0, 1});
        ctx.update(0.01);
    };
    float x = 250;
    ev(PointerAction::Down, x);
    for (int i = 0; i < 5; ++i) ev(PointerAction::Move, x -= 20);
    ev(PointerAction::Up, x);
    const float released = sa.scrollOffset().x;
    REQUIRE(sa.flinging());
    ctx.update(5);
    CHECK(sa.scrollOffset().x - released == doctest::Approx(2000 * 0.325).epsilon(0.1));
    CHECK(sa.scrollOffset().y == 0);
}

TEST_CASE("a mouse Down stops a fling and still reaches the Button") {
    FlingFixture f;
    f.swipe(5, 20, 0.01);
    f.ctx.update(0.1);
    REQUIRE(f.sa.flinging());
    ptr(f.ctx, f.win, PointerAction::Down, {100, 100});
    CHECK_FALSE(f.sa.flinging());
    ptr(f.ctx, f.win, PointerAction::Up, {100, 100});
    CHECK(f.clicks == 1);
}

TEST_CASE("a tap after a fling comes to rest clicks the Button") {
    FlingFixture f;
    f.swipe(5, 20, 0.01);
    f.ctx.update(5);
    REQUIRE_FALSE(f.sa.flinging());
    f.pt(PointerAction::Down, 100);
    f.pt(PointerAction::Up, 100);
    CHECK(f.clicks == 1);
}

TEST_CASE("a fling travels the same whatever the frame rate") {
    auto run = [](double dt, int frames) {
        FlingFixture f;
        f.swipe(5, 20, 0.01);
        const float released = f.sa.scrollOffset().y;
        for (int i = 0; i < frames; ++i) f.ctx.update(dt);
        return f.sa.scrollOffset().y - released;
    };
    const float fine = run(1.0 / 120, 600);  // 5 s
    const float coarse = run(1.0 / 30, 150);
    CHECK(fine == doctest::Approx(coarse).epsilon(0.02));
}

TEST_CASE("flinging is true inside scrolled handlers during a tick") {
    FlingFixture f;
    f.swipe(5, 20, 0.01);
    REQUIRE(f.sa.flinging());
    int seen = 0, total = 0;
    f.sa.onScrolled([&](wb::Vec2) { ++total; if (f.sa.flinging()) ++seen; });
    f.ctx.update(0.05);
    CHECK(total >= 1);
    CHECK(seen == total);
}

TEST_CASE("disabling the scroll area stops its fling") {
    FlingFixture f;
    f.swipe(5, 20, 0.01);
    REQUIRE(f.sa.flinging());
    f.sa.setEnabled(false);
    f.ctx.update(0.1);
    f.ctx.update(0.1);
    CHECK_FALSE(f.sa.flinging());
}

namespace {

// A ScrollArea whose content is virtual: measured as {w, virtualHeight}, placed by recording the
// box (and placing its children as usual).
struct VirtualArea : wb::ScrollArea {
    float virtualHeight = 10000;
    bool translates = true;
    int places = 0;
    wb::Rect box{};
    wb::Size measureContent(wb::Size available) override {
        return {std::isfinite(available.w) ? available.w : 0.f, virtualHeight};
    }
    void placeContent(wb::Rect contentBox) override {
        ++places;
        box = contentBox;
        ScrollArea::placeContent(contentBox);
    }
    bool translatesOnScroll() const override { return translates; }
};

struct VirtualFixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 300}});
    wb::Column& col = win.root().add<wb::Column>();
    VirtualArea& sa = col.add<VirtualArea>();
    VirtualFixture() {
        sa.layout().preferred = wb::Size{200, 100};
        sa.layout().crossAlign = wb::Align::Start;
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("measureContent sizes the content") {
    VirtualFixture f;
    CHECK(f.sa.contentSize().h == doctest::Approx(10000));
    CHECK(f.sa.contentSize().w == doctest::Approx(200));
    // A vertical bar shows, with the content (no children) far taller than the viewport.
    const wb::Color thumb = f.ctx.theme().resolve("ScrollArea", "", 0, "thumb").background;
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    int n = 0;
    for (const auto& v : dl.vertices) n += v.color == thumb.packABGR();
    CHECK(n > 0);
    // The offset clamps against the virtual content.
    f.sa.setScrollOffset({0, 9950});
    f.ctx.update(0);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(9900));
}

TEST_CASE("placeContent receives the content box at the offset") {
    VirtualFixture f;
    f.sa.setScrollOffset({0, 300});
    f.ctx.update(0);
    CHECK(f.sa.box.y == doctest::Approx(f.sa.bounds().y - 300));
    CHECK(f.sa.box.h == doctest::Approx(10000));
    CHECK(f.sa.bounds().h == doctest::Approx(100));  // the viewport bounds are restored
}

TEST_CASE("a scroll area that does not translate re-places its content on a wheel") {
    VirtualFixture f;
    f.sa.translates = false;
    const float top = f.sa.bounds().y;
    auto& child = f.sa.add<wb::Widget>();
    child.layout().preferred.h = 20;
    f.ctx.update(0);
    for (int i = 1; i <= 3; ++i) {
        const int before = f.sa.places;
        // Posted jobs run after the events and before the layout step.
        int placesBeforeLayout = -1;
        float yBeforeLayout = 0, childBeforeLayout = 0;
        f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{{50, 50}, {0, -1}});
        f.ctx.post([&] {
            placesBeforeLayout = f.sa.places;
            yBeforeLayout = f.sa.box.y;
            childBeforeLayout = child.bounds().y;
        });
        f.ctx.update(0);
        const float y = top - 48 * static_cast<float>(i);
        CHECK(placesBeforeLayout == before + 1);
        CHECK(yBeforeLayout == doctest::Approx(y));
        CHECK(childBeforeLayout == doctest::Approx(y));
        CHECK(f.sa.places == before + 1);  // the layout step placed nothing again
        CHECK(f.sa.scrollOffset().y == doctest::Approx(48 * static_cast<float>(i)));
    }
}

TEST_CASE("a scroll area that does not translate lays out for a popup anchored inside") {
    VirtualFixture f;
    f.sa.translates = false;
    std::vector<wb::Button*> bs;
    for (int i = 0; i < 4; ++i) {
        auto& b = f.sa.add<wb::Button>("b" + std::to_string(i));
        b.layout().preferred.h = 40;
        bs.push_back(&b);
    }
    auto& pop = f.win.overlay().add<wb::Popup>();
    pop.add<wb::Label>("tip");
    f.ctx.update(0);
    pop.open(*bs[1]);
    f.ctx.update(0);
    REQUIRE(pop.isOpen());
    const int before = f.sa.places;
    wheel(f.ctx, f.win, {195, 90}, {0, -1});  // b1 at -8..32
    CHECK(f.sa.places == before + 2);         // placed at once, then by the layout pass
    CHECK(pop.isOpen());
    CHECK(pop.bounds().y == doctest::Approx(32 + 4));  // it followed its anchor
}

TEST_CASE("hover follows content that a scroll area places again on a wheel") {
    VirtualFixture f;
    f.sa.translates = false;
    std::vector<wb::Button*> bs;
    for (int i = 0; i < 4; ++i) {
        auto& b = f.sa.add<wb::Button>("b" + std::to_string(i));
        b.layout().preferred.h = 40;
        bs.push_back(&b);
    }
    f.ctx.update(0);
    ptr(f.ctx, f.win, PointerAction::Move, {50, 20});
    CHECK((bs[0]->state() & wb::WidgetState::Hovered) != 0);
    wheel(f.ctx, f.win, {50, 20}, {0, -1});  // offset 48: y 20 is content 68, in b1
    CHECK((bs[0]->state() & wb::WidgetState::Hovered) == 0);
    CHECK((bs[1]->state() & wb::WidgetState::Hovered) != 0);
}

TEST_CASE("autoScroll scrolls toward a point near the edge at a speed growing with depth") {
    Fixture f;  // 200 x 100 viewport over 400 of content
    f.ctx.update(0);
    REQUIRE(f.sa.bounds() == wb::Rect{0, 0, 200, 100});
    CHECK(wb::ScrollArea::kAutoScrollMargin == 24);
    CHECK(wb::ScrollArea::kAutoScrollMaxSpeed == 1200);
    // 12 units inside the bottom edge: half the margin, half speed.
    CHECK(f.sa.autoScroll({100, 100 - 12}, 0.1f));
    CHECK(f.sa.scrollOffset().y == doctest::Approx(60));
    // Past the edge: full speed.
    CHECK(f.sa.autoScroll({100, 150}, 0.1f));
    CHECK(f.sa.scrollOffset().y == doctest::Approx(180));
    // At the centre: nothing.
    CHECK_FALSE(f.sa.autoScroll({100, 50}, 0.1f));
    CHECK(f.sa.scrollOffset().y == doctest::Approx(180));
    // Near the top edge: back toward the start.
    CHECK(f.sa.autoScroll({100, 6}, 0.1f));
    CHECK(f.sa.scrollOffset().y == doctest::Approx(180 - 90));
    // Clamped at the content's end; at the end it reports no change.
    CHECK(f.sa.autoScroll({100, 200}, 1.0f));
    CHECK(f.sa.scrollOffset().y == doctest::Approx(300));
    CHECK_FALSE(f.sa.autoScroll({100, 200}, 0.1f));
    // A horizontal edge does not scroll a vertical-only area; bad input does nothing.
    CHECK_FALSE(f.sa.autoScroll({199, 50}, 0.1f));
    CHECK_FALSE(f.sa.autoScroll({100, 0}, 0.0f));
    CHECK_FALSE(f.sa.autoScroll({100, 0}, std::numeric_limits<float>::quiet_NaN()));
    CHECK_FALSE(f.sa.autoScroll({std::numeric_limits<float>::infinity(), 0}, 0.1f));
    CHECK(f.sa.scrollOffset().y == doctest::Approx(300));
    // A user scroll: it replaces a pending setScrollOffset request.
    f.sa.setScrollOffset({0, 10});
    CHECK(f.sa.autoScroll({100, 0}, 0.1f));
    f.ctx.update(0);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
}
