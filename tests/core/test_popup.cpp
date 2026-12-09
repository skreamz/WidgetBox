#include <doctest/doctest.h>

#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// Places a Canvas child at the window-relative rect (x0, y0)-(x1, y1).
template <class T>
T& place(T& w, float x0, float y0, float x1, float y1) {
    w.layout().offsets = {x0, y0, x1, y1};
    return w;
}

void pointer(wb::Context& c, wb::Window& w, wb::PointerAction a, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{a, {}, p});
    c.update(0);
}

void click(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, p});
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, {}, p});
    c.update(0);
}

void key(wb::Context& c, wb::Window& w, wb::Key k) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true});
    c.queueEvent(w.id(), wb::KeyEvent{k, false});
    c.update(0);
}

// A fixed-size block of content.
wb::Widget& block(wb::Widget& parent, float w, float h) {
    auto& b = parent.add<wb::Widget>();
    b.layout().preferred = wb::Size{w, h};
    return b;
}

// Dark, with popups unpadded so the content size is the popup size.
std::shared_ptr<wb::Theme> unpadded() {
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"Popup"}, {.padding = wb::Insets{}});
    return t;
}

struct Setup {
    wb::Context ctx;
    wb::Window& w;
    wb::Canvas& canvas;
    explicit Setup(wb::Size size = {200, 200})
        : w(ctx.createWindow({.size = size})), canvas(w.root().add<wb::Canvas>()) {
        ctx.setTheme(unpadded());
    }
    wb::Popup& popup(float cw = 60, float ch = 60) {
        auto& p = w.overlay().add<wb::Popup>();
        block(p, cw, ch);
        return p;
    }
};

}  // namespace

TEST_CASE("a window has an overlay layer that starts empty and passes clicks through") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {200, 200}});
    CHECK(w.overlay().typeName() == "Overlay");
    CHECK_FALSE(w.overlay().hitTestVisible());
    CHECK(w.overlay().children().empty());
    auto& p = w.overlay().add<wb::Popup>();
    CHECK(p.typeName() == "Popup");
    CHECK(p.role() == wb::Role::Popup);
    CHECK_FALSE(p.visible());
    CHECK_FALSE(p.isOpen());
    CHECK(p.anchor() == nullptr);
}

TEST_CASE("an empty overlay does not swallow clicks") {
    Setup s;
    auto& b = place(s.canvas.add<wb::Button>("b"), 0, 0, 200, 200);
    int clicks = 0;
    b.onClick([&] { ++clicks; });
    s.ctx.update(0);
    click(s.ctx, s.w, {100, 100});
    CHECK(clicks == 1);
    // A closed popup in the overlay does not either.
    s.popup();
    s.ctx.update(0);
    click(s.ctx, s.w, {100, 100});
    CHECK(clicks == 2);
}

TEST_CASE("an open popup is painted after the root and hit-tested first") {
    Setup s;
    auto t = unpadded();
    const wb::Color magenta{255, 0, 255, 255};
    t->rule({"Popup"}, {.background = magenta});
    s.ctx.setTheme(t);
    auto& under = place(s.canvas.add<wb::Button>("under"), 0, 0, 200, 200);
    under.setTag("primary");
    int underClicks = 0;
    under.onClick([&] { ++underClicks; });
    auto& anchor = place(s.canvas.add<wb::Widget>(), 10, 10, 30, 20);
    auto& p = s.w.overlay().add<wb::Popup>();
    auto& inner = p.add<wb::Button>("inner");
    inner.layout().preferred = wb::Size{80, 40};
    int innerClicks = 0;
    inner.onClick([&] { ++innerClicks; });
    p.open(anchor);
    CHECK(p.isOpen());
    CHECK(p.visible());
    CHECK(p.anchor() == &anchor);
    s.ctx.update(0);
    REQUIRE(p.bounds().w == 80);
    REQUIRE(p.bounds().h == 40);
    CHECK(p.bounds().x == 10);
    CHECK(p.bounds().y == 24);

    const wb::DrawList& dl = s.ctx.paintWindow(s.w);
    const auto primary = s.ctx.theme().tokens().palette.primary.packABGR();
    std::size_t lastPrimary = 0, firstMagenta = dl.vertices.size();
    for (std::size_t i = 0; i < dl.vertices.size(); ++i) {
        if (dl.vertices[i].color == primary) lastPrimary = i;
        if (dl.vertices[i].color == magenta.packABGR() && firstMagenta == dl.vertices.size())
            firstMagenta = i;
    }
    REQUIRE(firstMagenta < dl.vertices.size());
    CHECK(lastPrimary < firstMagenta);

    click(s.ctx, s.w, inner.bounds().center());
    CHECK(innerClicks == 1);
    CHECK(underClicks == 0);
    CHECK(p.isOpen());
}

TEST_CASE("a popup is placed below its anchor and flips above when there is no room") {
    Setup s;
    auto& low = place(s.canvas.add<wb::Widget>(), 10, 20, 50, 40);
    auto& high = place(s.canvas.add<wb::Widget>(), 10, 150, 50, 170);
    auto& p = s.popup(60, 60);
    p.open(low);
    s.ctx.update(0);
    CHECK(p.bounds().x == 10);
    CHECK(p.bounds().y == 40 + 4);
    CHECK(p.bounds().h == 60);
    p.open(high);
    s.ctx.update(0);
    CHECK(p.bounds().y == 150 - 4 - 60);
    CHECK(p.bounds().h == 60);
    // Above flips below the same way, and the height is clamped to the larger room.
    p.open(low, wb::Placement::Above);
    s.ctx.update(0);
    CHECK(p.bounds().y == 44);
    p.close();
    auto& tall = s.popup(60, 300);
    tall.open(high);
    s.ctx.update(0);
    CHECK(tall.bounds().y == 0);
    CHECK(tall.bounds().h == 150 - 4);
}

TEST_CASE("a popup placed right of its anchor flips left, and aligns along the anchor edge") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Widget>(), 150, 50, 190, 90);
    auto& p = s.popup(60, 20);
    p.open(a, wb::Placement::Right);
    s.ctx.update(0);
    CHECK(p.bounds().x == 150 - 4 - 60);
    CHECK(p.bounds().y == 50);
    p.setAlign(wb::Align::End);
    s.ctx.update(0);
    CHECK(p.bounds().y == 90 - 20);
    p.setAlign(wb::Align::Center).setGap(10);
    s.ctx.update(0);
    CHECK(p.bounds().y == 60);
    CHECK(p.bounds().x == 150 - 10 - 60);
    auto& left = place(s.canvas.add<wb::Widget>(), 20, 50, 40, 90);
    p.setAlign(wb::Align::Start).setGap(4);
    p.open(left, wb::Placement::Left);
    s.ctx.update(0);
    CHECK(p.bounds().x == 40 + 4);
}

TEST_CASE("a popup can match its anchor's width") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Widget>(), 20, 20, 140, 40);
    auto& p = s.popup(60, 30);
    p.setMatchAnchorWidth(true).open(a);
    s.ctx.update(0);
    CHECK(p.bounds().x == 20);
    CHECK(p.bounds().w == 120);
    CHECK(p.bounds().h == 30);
}

TEST_CASE("a popup is clamped into the window") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Widget>(), 180, 20, 195, 40);
    auto& p = s.popup(60, 60);
    p.open(a);
    s.ctx.update(0);
    CHECK(p.bounds().x == 140);
    CHECK(p.bounds().y == 44);
    // Wider than the window: the width is clamped too.
    auto& wide = s.popup(300, 20);
    wide.open(a);
    s.ctx.update(0);
    CHECK(wide.bounds().x == 0);
    CHECK(wide.bounds().w == 200);
}

TEST_CASE("resizing the window re-places an open popup inside it") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Widget>(), 70, 20, 100, 40);
    auto& p = s.popup(60, 60);
    p.open(a);
    s.ctx.update(0);
    CHECK(p.bounds().x == 70);
    s.w.resize({120, 200});
    s.ctx.update(0);
    CHECK(p.bounds().x + p.bounds().w <= 120);
    CHECK(p.bounds().x == 60);
    // The anchor moving re-places it as well.
    a.layout().offsets = {10, 20, 40, 40};
    s.ctx.update(0);
    CHECK(p.bounds().x == 10);
}

TEST_CASE("a click outside a dismissible popup closes it and is not delivered") {
    Setup s;
    auto& b = place(s.canvas.add<wb::Button>("b"), 100, 150, 190, 190);
    int clicks = 0;
    b.onClick([&] { ++clicks; });
    auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
    auto& p = s.popup(60, 60);
    int closed = 0;
    p.closed.connect([&] { ++closed; });
    p.open(a);
    s.ctx.update(0);
    // A click inside does not close it.
    click(s.ctx, s.w, p.bounds().center());
    CHECK(p.isOpen());
    click(s.ctx, s.w, b.bounds().center());
    CHECK(clicks == 0);
    CHECK_FALSE(p.isOpen());
    CHECK_FALSE(p.visible());
    CHECK(closed == 1);
    CHECK_FALSE(b.hasFocus());

    p.setDismissible(false);
    CHECK_FALSE(p.dismissible());
    p.open(a);
    s.ctx.update(0);
    click(s.ctx, s.w, b.bounds().center());
    CHECK(clicks == 1);
    CHECK(p.isOpen());
    CHECK(closed == 1);
}

TEST_CASE("a click outside closes only the topmost dismissible popup") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
    auto& below = s.popup(60, 60);
    below.open(a);
    auto& sticky = s.w.overlay().add<wb::Popup>();
    auto& hit = sticky.add<wb::Button>("s");
    int hits = 0;
    hit.onClick([&] { ++hits; });
    sticky.setDismissible(false).open(a, wb::Placement::Right);
    s.ctx.update(0);
    // A press on the non-dismissible popup above it is delivered and closes nothing.
    REQUIRE_FALSE(below.bounds().contains(hit.bounds().center()));
    click(s.ctx, s.w, hit.bounds().center());
    CHECK(hits == 1);
    CHECK(below.isOpen());
    click(s.ctx, s.w, {190, 190});
    CHECK_FALSE(below.isOpen());
    CHECK(sticky.isOpen());
}

TEST_CASE("Escape, gamepad B and Back close the topmost popup and return focus to the anchor") {
    const wb::Event downs[] = {wb::KeyEvent{wb::Key::Escape, true}, wb::GamepadEvent{wb::GamepadButton::B, true},
                               wb::KeyEvent{wb::Key::Back, true}};
    for (const wb::Event& down : downs) {
        CAPTURE(down.index());
        Setup s;
        int backs = 0;
        s.w.backRequested.connect([&] { ++backs; });
        auto& a = place(s.canvas.add<wb::Button>("a"), 10, 10, 50, 30);
        auto& p1 = s.w.overlay().add<wb::Popup>();
        auto& b = p1.add<wb::Button>("b");
        auto& p2 = s.w.overlay().add<wb::Popup>();
        auto& c = p2.add<wb::Button>("c");
        p1.open(a);
        p2.open(b, wb::Placement::Right);
        s.ctx.update(0);
        c.focus();
        REQUIRE(c.hasFocus());

        s.ctx.queueEvent(s.w.id(), down);
        s.ctx.update(0);
        CHECK_FALSE(p2.isOpen());
        CHECK(p1.isOpen());
        CHECK(b.hasFocus());

        s.ctx.queueEvent(s.w.id(), down);
        s.ctx.update(0);
        CHECK_FALSE(p1.isOpen());
        CHECK(a.hasFocus());
        CHECK(backs == 0);

        // With nothing open the key goes on as before.
        s.ctx.queueEvent(s.w.id(), down);
        s.ctx.update(0);
        CHECK(a.hasFocus());
    }
}

TEST_CASE("closing a popup that does not hold focus leaves focus where it is") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Button>("a"), 10, 10, 50, 30);
    auto& other = place(s.canvas.add<wb::Button>("o"), 100, 150, 190, 190);
    auto& p = s.popup();
    p.open(a);
    s.ctx.update(0);
    other.focus();
    key(s.ctx, s.w, wb::Key::Escape);
    CHECK_FALSE(p.isOpen());
    CHECK(other.hasFocus());
}

TEST_CASE("a non-dismissible popup ignores Escape") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Button>("a"), 10, 10, 50, 30);
    auto& p = s.popup();
    p.setDismissible(false).open(a);
    s.ctx.update(0);
    key(s.ctx, s.w, wb::Key::Escape);
    CHECK(p.isOpen());
}

TEST_CASE("destroying or hiding the anchor closes the popup") {
    SUBCASE("destroying") {
        Setup s;
        auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
        auto& p = s.popup();
        int closed = 0;
        p.closed.connect([&] { ++closed; });
        p.open(a);
        s.ctx.update(0);
        a.remove();
        CHECK_FALSE(p.isOpen());
        CHECK(closed == 1);
        CHECK(p.anchor() == nullptr);
        s.ctx.update(0);
        CHECK(closed == 1);
    }
    SUBCASE("hiding") {
        Setup s;
        auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
        auto& p = s.popup();
        int closed = 0;
        p.closed.connect([&] { ++closed; });
        p.open(a);
        s.ctx.update(0);
        a.setVisible(false);
        s.ctx.update(0);
        CHECK_FALSE(p.isOpen());
        CHECK(closed == 1);
        CHECK(p.anchor() == &a);
    }
}

TEST_CASE("an anchor clipped out of view closes the popup") {
    Setup s;
    auto& clip = place(s.canvas.add<wb::Panel>(), 0, 0, 100, 60);
    auto& a = clip.add<wb::Widget>();
    a.layout().preferred = wb::Size{40, 20};
    auto& p = s.popup();
    p.open(a);
    s.ctx.update(0);
    REQUIRE_FALSE(a.visibleBounds().empty());
    CHECK(p.isOpen());
    a.layout().margin.top = 100;  // below the Panel's bottom edge
    s.ctx.update(0);
    CHECK(a.visibleBounds().empty());
    CHECK_FALSE(p.isOpen());
}

TEST_CASE("visibleBounds is clipped to the window, and an anchor past the edge closes the popup") {
    Setup s;
    auto& past = place(s.canvas.add<wb::Widget>(), 210, 10, 230, 30);
    auto& straddling = place(s.canvas.add<wb::Widget>(), 190, 10, 230, 30);
    auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
    s.ctx.update(0);
    CHECK(past.visibleBounds().empty());
    CHECK(straddling.visibleBounds().x == 190);
    CHECK(straddling.visibleBounds().w == 10);
    CHECK(a.visibleBounds().w == 40);

    auto& p = s.popup();
    p.open(a);
    s.ctx.update(0);
    CHECK(p.isOpen());
    CHECK(p.visibleBounds().w == 60);
    a.layout().offsets = {250, 10, 290, 30};
    s.ctx.update(0);
    CHECK_FALSE(p.isOpen());
}

TEST_CASE("open() with an anchor in another window throws") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({.size = {200, 200}});
    auto& w2 = ctx.createWindow({.size = {200, 200}});
    auto& a = w2.root().add<wb::Widget>();
    auto& p = w1.overlay().add<wb::Popup>();
    CHECK_THROWS_WITH_AS(p.open(a), "wb::Popup: the anchor must be in the popup's window", std::logic_error);
    CHECK_FALSE(p.isOpen());
}

TEST_CASE("open() requires the popup to be a child of its window's overlay") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {200, 200}});
    auto& a = w.root().add<wb::Widget>();
    auto& inRoot = w.root().add<wb::Popup>();
    CHECK_THROWS_AS(inRoot.open(a), std::logic_error);
    CHECK_FALSE(inRoot.isOpen());
    auto& holder = w.overlay().add<wb::Canvas>();
    auto& nested = holder.add<wb::Popup>();
    CHECK_THROWS_AS(nested.open(a), std::logic_error);
    CHECK_FALSE(nested.isOpen());
}

TEST_CASE("open() rejects an anchor inside the popup") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {200, 200}});
    auto& a = w.root().add<wb::Widget>();
    auto& p = w.overlay().add<wb::Popup>();
    auto& inside = p.add<wb::Button>("x");
    CHECK_THROWS_AS(p.open(p), std::logic_error);
    CHECK_THROWS_AS(p.open(inside), std::logic_error);
    CHECK_FALSE(p.isOpen());
    // Two popups anchored inside each other would also make theme() loop.
    auto& q = w.overlay().add<wb::Popup>();
    auto& inQ = q.add<wb::Button>("y");
    p.open(a);
    q.open(inside);
    CHECK_THROWS_AS(p.open(inQ), std::logic_error);
    CHECK(p.anchor() == &a);
    CHECK(&p.theme() == &ctx.theme());
    CHECK(&inQ.theme() == &ctx.theme());
}

TEST_CASE("Tab visits the root, then open popups") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Button>("a"), 10, 10, 50, 30);
    auto& b = place(s.canvas.add<wb::Button>("b"), 60, 10, 100, 30);
    auto& closedPopup = s.w.overlay().add<wb::Popup>();
    closedPopup.add<wb::Button>("hidden");
    auto& p = s.w.overlay().add<wb::Popup>();
    auto& c = p.add<wb::Button>("c");
    p.open(a);
    s.ctx.update(0);
    key(s.ctx, s.w, wb::Key::Tab);
    CHECK(a.hasFocus());
    key(s.ctx, s.w, wb::Key::Tab);
    CHECK(b.hasFocus());
    key(s.ctx, s.w, wb::Key::Tab);
    CHECK(c.hasFocus());
    key(s.ctx, s.w, wb::Key::Tab);
    CHECK(a.hasFocus());
}

TEST_CASE("a popup uses its anchor's scoped theme, animates and snaps on theme change") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {300, 300}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& scoped = place(canvas.add<wb::Panel>(), 0, 0, 100, 100);
    auto light = std::make_shared<wb::Theme>(*wb::themes::light());
    scoped.setTheme(light);
    auto& anchor = scoped.add<wb::Button>("a");
    auto& p = w.overlay().add<wb::Popup>();
    auto& inner = p.add<wb::Button>("inner");
    p.open(anchor);
    ctx.update(0);
    const auto& lp = light->tokens().palette;
    CHECK(&p.theme() == light.get());
    CHECK(&inner.theme() == light.get());
    CHECK(p.style().background == lp.surfaceRaised);

    // A hovered Button inside the popup animates: updateStyles reaches the overlay.
    const wb::Color rest = inner.style().background;
    pointer(ctx, w, wb::PointerAction::Move, inner.bounds().center());
    REQUIRE((inner.state() & wb::WidgetState::Hovered) != 0);
    const wb::Color hovered = light->resolve("Button", "", wb::WidgetState::Hovered).background;
    REQUIRE(hovered != rest);
    ctx.update(0.05);
    CHECK(inner.style().background != rest);
    CHECK(inner.style().background != hovered);

    // Context::setTheme snaps the overlay too: no transition is left half-way.
    ctx.setTheme(wb::themes::dark());
    CHECK(inner.style().background == hovered);

    // Mutating the scoped theme re-resolves the popup on the next update.
    const wb::Color red{200, 0, 0, 255};
    light->rule({"Popup"}, {.background = red});
    ctx.update(0);
    CHECK(p.style().background == red);

    // Without a scoped theme in its anchor's chain, the popup follows the context.
    auto& plain = place(canvas.add<wb::Widget>(), 150, 150, 200, 170);
    p.open(plain);
    ctx.update(0);
    CHECK(&p.theme() == &ctx.theme());
    CHECK(p.style().background == ctx.theme().tokens().palette.surfaceRaised);
}

TEST_CASE("removing an open popup, then pressing Escape, is safe") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Button>("a"), 10, 10, 50, 30);
    auto& p = s.popup();
    p.open(a);
    s.ctx.update(0);
    p.remove();
    CHECK(s.w.overlay().children().empty());
    key(s.ctx, s.w, wb::Key::Escape);
    click(s.ctx, s.w, {190, 190});
    s.ctx.update(0);
}

TEST_CASE("removing an open popup from its own closed handler is safe") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Button>("a"), 10, 10, 50, 30);
    auto& p = s.popup();
    auto& inside = p.add<wb::Button>("in");
    p.closed.connect([&] { p.remove(); });
    p.open(a);
    s.ctx.update(0);
    inside.focus();
    REQUIRE(inside.hasFocus());
    // Outside any dispatch: the removal still waits for close() to finish refocusing.
    p.close();
    CHECK(s.w.overlay().children().empty());
    CHECK(a.hasFocus());
    key(s.ctx, s.w, wb::Key::Escape);
}

TEST_CASE("disabling an open popup keeps it on the stack") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Button>("a"), 10, 10, 50, 30);
    auto& p = s.popup();
    p.open(a);
    s.ctx.update(0);
    p.setEnabled(false);
    CHECK(p.isOpen());
    key(s.ctx, s.w, wb::Key::Escape);
    CHECK_FALSE(p.isOpen());
    // And a click outside closes a disabled popup too.
    p.open(a);
    s.ctx.update(0);
    click(s.ctx, s.w, {190, 190});
    CHECK_FALSE(p.isOpen());
}

TEST_CASE("a root destroyed handler may use the overlay during window teardown") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {200, 200}});
    auto& anchor = w.root().add<wb::Widget>();
    auto& open = w.overlay().add<wb::Popup>();
    open.open(anchor);
    int openClosed = 0;
    open.closed.connect([&] { ++openClosed; });
    std::size_t overlayChildren = 99;
    bool reopened = true;
    w.root().destroyed.connect([&] {
        overlayChildren = w.overlay().children().size();
        // Both live in the overlay, which is not dying yet: only the window's teardown state
        // refuses this open().
        auto& liveAnchor = w.overlay().add<wb::Widget>();
        auto& mine = w.overlay().add<wb::Popup>();
        mine.open(liveAnchor);
        reopened = mine.isOpen();
    });
    ctx.destroyWindow(w);
    CHECK(overlayChildren == 0);  // the popups went first
    CHECK_FALSE(reopened);
    CHECK(openClosed == 0);
}

TEST_CASE("a closed handler may re-anchor a popup whose anchor is being destroyed") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
    auto& other = place(s.canvas.add<wb::Widget>(), 100, 100, 150, 120);
    auto& p = s.popup(30, 30);
    int closed = 0;
    p.closed.connect([&] {
        if (++closed == 1) p.open(other);
    });
    p.open(a);
    s.ctx.update(0);
    a.remove();
    CHECK(p.anchor() == &other);
    CHECK(p.isOpen());
    s.ctx.update(0);
    CHECK(p.isOpen());
    CHECK(closed == 1);
    CHECK(p.bounds().y == 124);
    // And the new anchor's destruction still closes it.
    other.remove();
    CHECK_FALSE(p.isOpen());
    CHECK(p.anchor() == nullptr);
    CHECK(closed == 2);
}

TEST_CASE("hiding the overlay or the popup closes it without emitting closed") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Button>("a"), 10, 10, 50, 30);
    auto& p = s.popup();
    int closed = 0;
    p.closed.connect([&] { ++closed; });
    p.open(a);
    s.ctx.update(0);
    s.w.overlay().setVisible(false);
    CHECK_FALSE(p.isOpen());
    s.w.overlay().setVisible(true);
    s.ctx.update(0);
    CHECK_FALSE(p.isOpen());
    CHECK_FALSE(p.visible());
    // Escape is no longer taken by it: it reaches the window as usual.
    a.focus();
    key(s.ctx, s.w, wb::Key::Escape);
    CHECK(a.hasFocus());
    CHECK(closed == 0);

    p.open(a);
    s.ctx.update(0);
    REQUIRE(p.isOpen());
    p.setVisible(false);
    CHECK_FALSE(p.isOpen());
    p.setVisible(true);
    CHECK_FALSE(p.isOpen());
    CHECK(closed == 0);
}

namespace {
// Counts the pointer events it receives.
struct Spy : wb::Widget {
    int downs = 0, ups = 0, moves = 0;
    bool handleEvent(const wb::Event& e) override {
        if (auto* p = std::get_if<wb::PointerEvent>(&e)) {
            if (p->action == wb::PointerAction::Down) ++downs;
            if (p->action == wb::PointerAction::Up) ++ups;
            if (p->action == wb::PointerAction::Move) ++moves;
        }
        return false;
    }
};
}  // namespace

TEST_CASE("the press that dismisses a popup is ignored until its release") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
    auto& spy = place(s.canvas.add<Spy>(), 100, 150, 190, 190);
    auto& p = s.popup();
    p.open(a);
    s.ctx.update(0);
    s.ctx.queueEvent(s.w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {150, 170}});
    s.ctx.queueEvent(s.w.id(), wb::PointerEvent{wb::PointerAction::Move, {}, {155, 172}});
    s.ctx.queueEvent(s.w.id(), wb::PointerEvent{wb::PointerAction::Up, {}, {155, 172}});
    s.ctx.update(0);
    CHECK_FALSE(p.isOpen());
    CHECK(spy.downs == 0);
    CHECK(spy.moves == 0);
    CHECK(spy.ups == 0);
    // The next gesture is delivered normally.
    s.ctx.queueEvent(s.w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {150, 170}});
    s.ctx.queueEvent(s.w.id(), wb::PointerEvent{wb::PointerAction::Up, {}, {150, 170}});
    s.ctx.update(0);
    CHECK(spy.downs == 1);
    CHECK(spy.ups == 1);
}

TEST_CASE("a popup re-opened by a blurred handler while closing does not emit closed") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Button>("a"), 10, 10, 50, 30);
    auto& p = s.popup();
    auto& inside = p.add<wb::Button>("in");
    int closed = 0;
    p.closed.connect([&] { ++closed; });
    bool reopen = true;
    inside.blurred.connect([&] {
        if (reopen) p.open(a);
    });
    p.open(a);
    s.ctx.update(0);
    inside.focus();
    REQUIRE(inside.hasFocus());
    p.close();
    CHECK(p.isOpen());
    CHECK(closed == 0);
    CHECK_FALSE(a.hasFocus());
    // Escape still finds it on the stack.
    reopen = false;
    key(s.ctx, s.w, wb::Key::Escape);
    CHECK_FALSE(p.isOpen());
    CHECK(closed == 1);
}

TEST_CASE("an anchor removed from the closed handler during auto-close is safe") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
    auto& other = place(s.canvas.add<wb::Widget>(), 100, 100, 150, 120);
    auto& p = s.popup();
    wb::Popup* second = nullptr;
    p.closed.connect([&] {
        a.remove();
        second = &s.w.overlay().add<wb::Popup>();
        block(*second, 30, 30);
        second->open(other);
    });
    p.open(a);
    // A non-popup overlay child after the popup is placed like a Canvas child, and keeps the
    // overlay's arrange loop going after the popup (adding a child mid-loop reallocates).
    auto& badge = place(s.w.overlay().add<wb::Widget>(), 150, 10, 190, 30);
    s.ctx.update(0);
    CHECK(badge.bounds().x == 150);
    CHECK(badge.bounds().w == 40);
    a.setVisible(false);
    s.ctx.update(0);
    CHECK_FALSE(p.isOpen());
    REQUIRE(second);
    CHECK(second->isOpen());
    CHECK(s.canvas.children().size() == 1);
    s.ctx.update(0);
    CHECK(second->bounds().y == 124);
    CHECK(second->bounds().w == 30);
}

TEST_CASE("a blurred handler that re-opens and closes the popup leaves one closed signal") {
    Setup s;
    auto& anchor = place(s.canvas.add<wb::Button>("a"), 10, 10, 60, 30);
    auto& p = s.w.overlay().add<wb::Popup>();
    auto& inner = p.add<wb::Button>("in");
    int closed = 0;
    p.onClosed([&] { ++closed; });
    s.ctx.update(0);
    p.open(anchor);
    s.ctx.update(0);
    inner.focus();
    REQUIRE(inner.hasFocus());
    bool once = true;
    inner.blurred.connect([&] {
        if (!std::exchange(once, false)) return;
        p.open(anchor);
        p.close();
    });
    p.close();
    CHECK_FALSE(p.isOpen());
    CHECK(closed == 1);
}

TEST_CASE("open() under a hidden overlay does nothing") {
    Setup s;
    auto& anchor = place(s.canvas.add<wb::Button>("a"), 10, 10, 60, 30);
    auto& p = s.popup();
    s.ctx.update(0);
    s.w.overlay().setVisible(false);
    p.open(anchor);
    CHECK_FALSE(p.isOpen());
    CHECK_FALSE(p.visible());
    s.w.overlay().setVisible(true);
    s.ctx.update(0);
    CHECK_FALSE(p.isOpen());
    p.open(anchor);
    CHECK(p.isOpen());
}

TEST_CASE("onClosed connects a handler and chains") {
    Setup s;
    auto& anchor = place(s.canvas.add<wb::Button>("a"), 10, 10, 60, 30);
    auto& p = s.popup();
    int closed = 0;
    wb::Popup& same = p.onClosed([&] { ++closed; });
    CHECK(&same == &p);
    s.ctx.update(0);
    p.open(anchor);
    p.close();
    CHECK(closed == 1);
}

// Layer 2a-2: opening at a point, owner chains, pass-through widgets, focus return.

namespace {

// A root popup holding a button, and a popup owned by it, opened to the right of that button.
struct Chain {
    Setup s;
    wb::Widget& anchor;
    wb::Button& outside;
    wb::Popup& root;
    wb::Button& item;
    wb::Popup& owned;
    std::vector<std::string> log;
    int outsideClicks = 0, itemClicks = 0;
    Chain()
        : anchor(place(s.canvas.add<wb::Button>("anchor"), 10, 10, 50, 30)),
          outside(place(s.canvas.add<wb::Button>("out"), 150, 150, 190, 190)),
          root(s.w.overlay().add<wb::Popup>()),
          item(root.add<wb::Button>("item")),
          owned(s.popup(40, 40)) {
        item.layout().preferred = wb::Size{60, 30};
        outside.onClick([this] { ++outsideClicks; });
        item.onClick([this] { ++itemClicks; });
        root.onClosed([this] { log.push_back("root"); });
        owned.onClosed([this] { log.push_back("owned"); });
        owned.setOwner(&root);
        root.open(anchor);
        s.ctx.update(0);
        owned.open(item, wb::Placement::Right);
        s.ctx.update(0);
    }
};

// A popup that returns focus to a chosen widget instead of its anchor.
class ReturnsTo : public wb::Popup {
public:
    wb::Widget* target = nullptr;

protected:
    wb::Widget* focusReturnTarget() const override { return target; }
};

}  // namespace

TEST_CASE("Role has values for the editor chrome") {
    const wb::Role roles[] = {wb::Role::Menu,     wb::Role::MenuItem,   wb::Role::MenuBar, wb::Role::Toolbar,
                              wb::Role::ToolButton, wb::Role::Splitter, wb::Role::Dialog,  wb::Role::Toast};
    for (wb::Role r : roles) CHECK(static_cast<int>(r) > static_cast<int>(wb::Role::Tooltip));
}

TEST_CASE("openAt places the popup's top-left at the point") {
    Setup s({400, 300});
    auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
    auto& p = s.popup(60, 40);
    wb::Popup& same = p.openAt(a, {50, 60});
    CHECK(&same == &p);
    s.ctx.update(0);
    CHECK(p.isOpen());
    CHECK(p.anchor() == &a);
    CHECK(p.bounds().x == 50);
    CHECK(p.bounds().y == 60);
    CHECK(p.bounds().w == 60);
    CHECK(p.bounds().h == 40);
}

TEST_CASE("openAt flips left and up at the window's right and bottom edges") {
    Setup s({200, 200});
    auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
    auto& p = s.popup(60, 40);
    p.openAt(a, {190, 190});
    s.ctx.update(0);
    CHECK(p.bounds() == wb::Rect{130, 150, 60, 40});
    // A popup larger than the window is clamped into it.
    auto& big = s.popup(300, 300);
    big.openAt(a, {20, 20});
    s.ctx.update(0);
    CHECK(big.bounds() == wb::Rect{0, 0, 200, 200});
}

TEST_CASE("openAt keeps the point when the anchor moves") {
    Setup s({400, 300});
    auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
    auto& p = s.popup(60, 40);
    p.openAt(a, {100, 120});
    s.ctx.update(0);
    REQUIRE(p.bounds() == wb::Rect{100, 120, 60, 40});
    place(a, 200, 200, 260, 230);
    a.invalidateLayout();
    s.ctx.update(0);
    CHECK(p.isOpen());
    CHECK(p.bounds() == wb::Rect{100, 120, 60, 40});
    // open() forgets the point: the popup goes below its anchor again.
    p.open(a);
    s.ctx.update(0);
    CHECK(p.bounds() == wb::Rect{200, 234, 60, 40});
}

TEST_CASE("openAt refuses and throws as open does") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({.size = {200, 200}});
    auto& w2 = ctx.createWindow({.size = {200, 200}});
    auto& other = w2.root().add<wb::Widget>();
    auto& p = w1.overlay().add<wb::Popup>();
    CHECK_THROWS_WITH_AS(p.openAt(other, {10, 10}), "wb::Popup: the anchor must be in the popup's window",
                         std::logic_error);
    CHECK_THROWS_AS(p.openAt(p, {10, 10}), std::logic_error);
    auto& inRoot = w1.root().add<wb::Popup>();
    CHECK_THROWS_AS(inRoot.openAt(w1.root(), {10, 10}), std::logic_error);
    CHECK_FALSE(p.isOpen());
    w1.overlay().setVisible(false);
    p.openAt(w1.root(), {10, 10});
    CHECK_FALSE(p.isOpen());
}

TEST_CASE("a Down inside an owned popup's chain does not dismiss it") {
    Chain c;
    CHECK(c.owned.owner() == &c.root);
    CHECK(c.root.owner() == nullptr);
    REQUIRE(c.root.isOpen());
    REQUIRE(c.owned.isOpen());
    // In the root, below the owned popup.
    REQUIRE_FALSE(c.owned.bounds().contains(c.item.bounds().center()));
    click(c.s.ctx, c.s.w, c.item.bounds().center());
    CHECK(c.itemClicks == 1);
    CHECK(c.root.isOpen());
    CHECK(c.owned.isOpen());
    // In the owned popup.
    click(c.s.ctx, c.s.w, c.owned.bounds().center());
    CHECK(c.root.isOpen());
    CHECK(c.owned.isOpen());
    CHECK(c.log.empty());
}

TEST_CASE("a Down outside the chain closes the whole chain, innermost first") {
    Chain c;
    click(c.s.ctx, c.s.w, c.outside.bounds().center());
    CHECK(c.outsideClicks == 0);
    CHECK_FALSE(c.root.isOpen());
    CHECK_FALSE(c.owned.isOpen());
    CHECK(c.log == std::vector<std::string>{"owned", "root"});
}

TEST_CASE("Escape closes only the topmost popup of a chain") {
    Chain c;
    key(c.s.ctx, c.s.w, wb::Key::Escape);
    CHECK_FALSE(c.owned.isOpen());
    CHECK(c.root.isOpen());
    CHECK(c.log == std::vector<std::string>{"owned"});
    key(c.s.ctx, c.s.w, wb::Key::Escape);
    CHECK_FALSE(c.root.isOpen());
    CHECK(c.log == std::vector<std::string>{"owned", "root"});
}

TEST_CASE("closing an owner closes its owned popups") {
    Chain c;
    auto& inner = c.s.w.overlay().add<wb::Popup>();
    auto& innerItem = c.owned.children().front();
    block(inner, 20, 20);
    inner.onClosed([&] { c.log.push_back("inner"); });
    inner.setOwner(&c.owned);
    inner.open(*innerItem, wb::Placement::Right);
    c.s.ctx.update(0);
    // Focus in the innermost popup returns along the chain to the root's anchor.
    auto& focusable = inner.add<wb::Button>("f");
    c.s.ctx.update(0);
    focusable.focus();
    REQUIRE(focusable.hasFocus());
    c.root.close();
    CHECK_FALSE(inner.isOpen());
    CHECK_FALSE(c.owned.isOpen());
    CHECK_FALSE(c.root.isOpen());
    CHECK(c.log == std::vector<std::string>{"inner", "owned", "root"});
    CHECK(c.anchor.hasFocus());
    // An owned popup closing leaves its owner open.
    c.log.clear();
    c.root.open(c.anchor);
    c.owned.open(c.item, wb::Placement::Right);
    c.owned.close();
    CHECK(c.root.isOpen());
    CHECK(c.log == std::vector<std::string>{"owned"});
}

TEST_CASE("destroying an owner closes its owned popup") {
    Chain c;
    // Anchored outside the owner, so only the owner link closes it.
    c.owned.open(c.outside, wb::Placement::Above);
    c.s.ctx.update(0);
    REQUIRE(c.owned.isOpen());
    c.root.remove();
    c.s.ctx.update(0);
    CHECK_FALSE(c.owned.isOpen());
    CHECK(c.owned.owner() == nullptr);
    CHECK(c.log == std::vector<std::string>{"owned"});
    // A later click on the old root's place is an ordinary click.
    click(c.s.ctx, c.s.w, c.outside.bounds().center());
    CHECK(c.outsideClicks == 1);
}

TEST_CASE("a Down inside the pass-through widget is delivered and does not dismiss") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
    auto& bar = place(s.canvas.add<wb::Button>("bar"), 100, 150, 190, 190);
    int clicks = 0;
    bar.onClick([&] { ++clicks; });
    auto& p = s.popup(60, 60);
    CHECK(p.passThrough() == nullptr);
    wb::Popup& same = p.setPassThrough(&bar);
    CHECK(&same == &p);
    CHECK(p.passThrough() == &bar);
    p.open(a);
    s.ctx.update(0);
    click(s.ctx, s.w, bar.bounds().center());
    CHECK(clicks == 1);
    CHECK(p.isOpen());
    // A pass-through widget of the owner counts for an owned popup's chain too.
    auto& owned = s.popup(20, 20);
    owned.setOwner(&p);
    owned.open(*p.children().front(), wb::Placement::Right);
    s.ctx.update(0);
    click(s.ctx, s.w, bar.bounds().center());
    CHECK(clicks == 2);
    CHECK(owned.isOpen());
    CHECK(p.isOpen());
    // A hidden pass-through widget does not.
    bar.setVisible(false);
    s.ctx.update(0);
    click(s.ctx, s.w, {150, 170});
    CHECK_FALSE(p.isOpen());
    CHECK_FALSE(owned.isOpen());
    // Destroying it clears the link.
    bar.remove();
    s.ctx.update(0);
    CHECK(p.passThrough() == nullptr);
    p.setPassThrough(nullptr);
    CHECK(p.passThrough() == nullptr);
}

TEST_CASE("an owner cycle throws logic_error") {
    Setup s;
    auto& a = s.popup();
    auto& b = s.popup();
    auto& c = s.popup();
    CHECK_THROWS_AS(a.setOwner(&a), std::logic_error);
    b.setOwner(&a);
    c.setOwner(&b);
    CHECK_THROWS_AS(a.setOwner(&c), std::logic_error);
    CHECK_THROWS_AS(a.setOwner(&b), std::logic_error);
    CHECK(a.owner() == nullptr);
    CHECK(c.owner() == &b);
    // Clearing breaks the chain, after which the other direction is allowed.
    b.setOwner(nullptr);
    CHECK(b.owner() == nullptr);
    a.setOwner(&c);
    CHECK(a.owner() == &c);
}

TEST_CASE("an owner in another window throws logic_error") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({.size = {200, 200}});
    auto& w2 = ctx.createWindow({.size = {200, 200}});
    auto& p1 = w1.overlay().add<wb::Popup>();
    auto& p2 = w2.overlay().add<wb::Popup>();
    CHECK_THROWS_AS(p1.setOwner(&p2), std::logic_error);
    CHECK(p1.owner() == nullptr);
}

TEST_CASE("close focuses focusReturnTarget, which defaults to the anchor") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Button>("a"), 10, 10, 50, 30);
    auto& other = place(s.canvas.add<wb::Button>("o"), 100, 150, 190, 190);
    auto& plain = s.w.overlay().add<wb::Popup>();
    auto& inPlain = plain.add<wb::Button>("x");
    plain.open(a);
    s.ctx.update(0);
    inPlain.focus();
    plain.close();
    CHECK(a.hasFocus());

    auto& custom = s.w.overlay().add<ReturnsTo>();
    custom.target = &other;
    auto& inCustom = custom.add<wb::Button>("y");
    custom.open(a);
    s.ctx.update(0);
    inCustom.focus();
    REQUIRE(inCustom.hasFocus());
    key(s.ctx, s.w, wb::Key::Escape);
    CHECK_FALSE(custom.isOpen());
    CHECK(other.hasFocus());
    // A null target leaves focus nowhere.
    custom.target = nullptr;
    custom.open(a);
    s.ctx.update(0);
    inCustom.focus();
    custom.close();
    CHECK(s.w.focusedWidget() == nullptr);
}

// Fix round 1: hidden owners, cascades through closed owners, re-opens and focus during a
// cascade, non-dismissible owners, covered pass-through widgets, points outside the window.

TEST_CASE("openAt with a point outside the window clamps the popup into it") {
    Setup s({200, 200});
    auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
    auto& p = s.popup(60, 40);
    p.openAt(a, {500, -20});
    s.ctx.update(0);
    CHECK(p.bounds() == wb::Rect{140, 0, 60, 40});
}

TEST_CASE("setOwner with the same owner still checks the window") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({.size = {200, 200}});
    auto& w2 = ctx.createWindow({.size = {200, 200}});
    auto& owner = w1.overlay().add<wb::Popup>();
    auto& p = w1.overlay().add<wb::Popup>();
    p.setOwner(&owner);
    p.setOwner(&owner);
    REQUIRE(owner.moveTo(w2.overlay()));
    CHECK_THROWS_AS(p.setOwner(&owner), std::logic_error);
}

TEST_CASE("hiding an owner closes every popup it owns after the next layout") {
    Chain c;
    // Anchored outside the owner, so the anchor rule cannot close them.
    c.owned.open(c.outside, wb::Placement::Above);
    auto& inner = c.s.popup(20, 20);
    inner.onClosed([&] { c.log.push_back("inner"); });
    inner.setOwner(&c.owned);
    inner.open(c.outside, wb::Placement::Left);
    c.s.ctx.update(0);
    REQUIRE(inner.isOpen());
    c.root.setVisible(false);
    CHECK_FALSE(c.root.isOpen());
    CHECK(c.owned.isOpen());  // deferred to after layout
    c.s.ctx.update(0);
    CHECK_FALSE(c.owned.isOpen());
    CHECK_FALSE(inner.isOpen());
    CHECK(c.log == std::vector<std::string>{"inner", "owned"});

    // An open() before the layout cancels the pending close.
    c.log.clear();
    c.root.open(c.anchor);
    c.owned.open(c.outside, wb::Placement::Above);
    c.s.ctx.update(0);
    c.root.setVisible(false);
    c.owned.open(c.outside, wb::Placement::Above);
    c.s.ctx.update(0);
    CHECK(c.owned.isOpen());
    CHECK(c.log.empty());
}

TEST_CASE("a closed owner between them does not stop a cascade from the root") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
    auto& out = place(s.canvas.add<wb::Button>("out"), 150, 150, 190, 190);
    std::vector<std::string> log;
    auto& root = s.popup(40, 40);
    auto& mid = s.popup(20, 20);
    auto& leaf = s.popup(20, 20);
    root.onClosed([&] { log.push_back("root"); });
    mid.onClosed([&] { log.push_back("mid"); });
    leaf.onClosed([&] { log.push_back("leaf"); });
    mid.setOwner(&root);
    leaf.setOwner(&mid);
    root.open(a);
    leaf.open(out, wb::Placement::Above);
    s.ctx.update(0);
    root.close();
    CHECK_FALSE(leaf.isOpen());
    CHECK(log == std::vector<std::string>{"leaf", "root"});
    // A light dismiss reaches the root through the closed owner too.
    log.clear();
    root.open(a);
    leaf.open(out, wb::Placement::Above);
    s.ctx.update(0);
    click(s.ctx, s.w, {190, 10});
    CHECK_FALSE(root.isOpen());
    CHECK_FALSE(leaf.isOpen());
    CHECK(log == std::vector<std::string>{"leaf", "root"});
}

TEST_CASE("an owned popup's closed handler that re-opens the owner keeps it open") {
    Chain c;
    bool reopened = false;
    c.owned.onClosed([&] {
        if (!std::exchange(reopened, true)) c.root.open(c.outside, wb::Placement::Above);
    });
    c.root.close();
    CHECK(reopened);
    CHECK(c.root.isOpen());
    CHECK(c.root.anchor() == &c.outside);
    CHECK_FALSE(c.owned.isOpen());
    CHECK(c.log == std::vector<std::string>{"owned"});
}

TEST_CASE("the close cascade moves focus only to the root's focus-return target") {
    Chain c;
    auto& deep = c.owned.add<wb::Button>("deep");
    c.s.ctx.update(0);
    std::vector<std::string> focusLog;
    c.anchor.focused.connect([&] { focusLog.push_back("anchor"); });
    c.item.focused.connect([&] { focusLog.push_back("item"); });
    deep.focus();
    REQUIRE(deep.hasFocus());
    c.root.close();
    CHECK(c.anchor.hasFocus());
    CHECK(focusLog == std::vector<std::string>{"anchor"});
    // Closing the owned popup alone returns focus to its own anchor, the item.
    focusLog.clear();
    c.root.open(c.anchor);
    c.owned.open(c.item, wb::Placement::Right);
    c.s.ctx.update(0);
    deep.focus();
    c.owned.close();
    CHECK(c.item.hasFocus());
    CHECK(focusLog == std::vector<std::string>{"item"});
}

TEST_CASE("light dismiss stops at a non-dismissible owner") {
    SUBCASE("a non-dismissible root") {
        Chain c;
        c.root.setDismissible(false);
        click(c.s.ctx, c.s.w, c.outside.bounds().center());
        CHECK_FALSE(c.owned.isOpen());
        CHECK(c.root.isOpen());
        CHECK(c.log == std::vector<std::string>{"owned"});
        CHECK(c.outsideClicks == 0);
        // A non-dismissible popup still closes its owned popups when it is closed.
        c.owned.open(c.item, wb::Placement::Right);
        c.root.close();
        CHECK(c.log == std::vector<std::string>{"owned", "owned", "root"});
    }
    SUBCASE("a non-dismissible middle") {
        Chain c;
        c.owned.setDismissible(false);
        auto& leaf = c.s.popup(20, 20);
        leaf.onClosed([&] { c.log.push_back("leaf"); });
        leaf.setOwner(&c.owned);
        leaf.open(*c.owned.children().front(), wb::Placement::Below);
        c.s.ctx.update(0);
        click(c.s.ctx, c.s.w, c.outside.bounds().center());
        CHECK_FALSE(leaf.isOpen());
        CHECK(c.owned.isOpen());
        CHECK(c.root.isOpen());
        CHECK(c.log == std::vector<std::string>{"leaf"});
        // Escape closes the topmost dismissible popup, the root, and its chain with it.
        key(c.s.ctx, c.s.w, wb::Key::Escape);
        CHECK_FALSE(c.owned.isOpen());
        CHECK_FALSE(c.root.isOpen());
        CHECK(c.log == std::vector<std::string>{"leaf", "owned", "root"});
    }
}

TEST_CASE("a Down on a widget covering part of the pass-through widget dismisses") {
    Setup s;
    auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
    auto& bar = place(s.canvas.add<wb::Button>("bar"), 100, 150, 190, 190);
    int barClicks = 0, coverClicks = 0;
    bar.onClick([&] { ++barClicks; });
    auto& cover = place(s.w.overlay().add<wb::Button>("cover"), 150, 150, 190, 190);
    cover.onClick([&] { ++coverClicks; });
    auto& p = s.popup(60, 60);
    p.setPassThrough(&bar);
    p.open(a);
    s.ctx.update(0);
    click(s.ctx, s.w, {120, 170});
    CHECK(barClicks == 1);
    CHECK(p.isOpen());
    click(s.ctx, s.w, {170, 170});
    CHECK_FALSE(p.isOpen());
    CHECK(coverClicks == 0);
    CHECK(barClicks == 1);
}

TEST_CASE("openNear places the popup against a rect and flips when it does not fit") {
    Setup s({400, 300});
    auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
    auto& p = s.popup(60, 40);
    wb::Popup& same = p.openNear(a, {100, 100, 30, 20});
    CHECK(&same == &p);
    s.ctx.update(0);
    CHECK(p.isOpen());
    CHECK(p.anchor() == &a);
    CHECK(p.placement() == wb::Placement::Below);
    CHECK(p.bounds() == wb::Rect{100, 124, 60, 40});
    // Centred along the rect's edge.
    p.setAlign(wb::Align::Center);
    s.ctx.update(0);
    CHECK(p.bounds() == wb::Rect{85, 124, 60, 40});
    // A rect 10 units above the window's bottom: no room below, so it opens Above.
    p.setAlign(wb::Align::Start);
    p.openNear(a, {100, 270, 30, 20});
    s.ctx.update(0);
    CHECK(p.bounds() == wb::Rect{100, 270 - 4 - 40, 60, 40});
    // Right of the rect.
    p.openNear(a, {100, 100, 30, 20}, wb::Placement::Right);
    s.ctx.update(0);
    CHECK(p.placement() == wb::Placement::Right);
    CHECK(p.bounds() == wb::Rect{134, 100, 60, 40});
    // The rect stays fixed when the anchor moves.
    place(a, 200, 200, 260, 230);
    a.invalidateLayout();
    s.ctx.update(0);
    CHECK(p.bounds() == wb::Rect{134, 100, 60, 40});
    // open() drops the rect, and so does openAt().
    p.open(a);
    s.ctx.update(0);
    CHECK(p.bounds() == wb::Rect{200, 234, 60, 40});
    p.openNear(a, {100, 100, 30, 20});
    p.openAt(a, {20, 20});
    s.ctx.update(0);
    CHECK(p.bounds() == wb::Rect{20, 20, 60, 40});
}

TEST_CASE("openNear closes when its anchor is hidden") {
    Setup s({400, 300});
    auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
    auto& p = s.popup(60, 40);
    int closed = 0;
    p.onClosed([&] { ++closed; });
    p.openNear(a, {100, 100, 30, 20});
    s.ctx.update(0);
    REQUIRE(p.isOpen());
    a.setVisible(false);
    s.ctx.update(0);
    CHECK_FALSE(p.isOpen());
    CHECK(closed == 1);
}

TEST_CASE("moveNear sanitises its rect as openNear does") {
    Setup s({400, 300});
    auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
    auto& p = s.popup(60, 40);
    auto& q = s.popup(60, 40);
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    p.openNear(a, {100, 100, 30, 20});
    q.openNear(a, {nan, inf, -5, nan});
    s.ctx.update(0);
    p.moveNear({nan, inf, -5, nan});
    s.ctx.update(0);
    CHECK(p.bounds() == q.bounds());
    CHECK(p.bounds() == wb::Rect{0, 4, 60, 40});
}

TEST_CASE("openNear refuses and throws as open does") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({.size = {200, 200}});
    auto& w2 = ctx.createWindow({.size = {200, 200}});
    auto& other = w2.root().add<wb::Widget>();
    auto& p = w1.overlay().add<wb::Popup>();
    CHECK_THROWS_WITH_AS(p.openNear(other, {10, 10, 5, 5}), "wb::Popup: the anchor must be in the popup's window",
                         std::logic_error);
    CHECK_THROWS_AS(p.openNear(p, {10, 10, 5, 5}), std::logic_error);
    CHECK_FALSE(p.isOpen());
    w1.overlay().setVisible(false);
    p.openNear(w1.root(), {10, 10, 5, 5});
    CHECK_FALSE(p.isOpen());
}

TEST_CASE("openNear clamps the popup into the window for a rect at or past its edges") {
    Setup s({400, 300});
    auto& a = place(s.canvas.add<wb::Widget>(), 10, 10, 50, 30);
    auto& p = s.popup(60, 40);
    p.setAlign(wb::Align::Center);
    // At the right edge: centred would end at 435, so it is clamped to the window's width.
    p.openNear(a, {390, 100, 30, 20});
    s.ctx.update(0);
    CHECK(p.bounds() == wb::Rect{340, 124, 60, 40});
    // Partly past the left edge.
    p.setAlign(wb::Align::Start);
    p.openNear(a, {-20, 100, 30, 20});
    s.ctx.update(0);
    CHECK(p.bounds() == wb::Rect{0, 124, 60, 40});
    // Past the bottom edge: no room below, so it flips above the rect (266), then is clamped
    // into the window (its bottom at 300).
    p.openNear(a, {100, 310, 30, 20});
    s.ctx.update(0);
    CHECK(p.bounds() == wb::Rect{100, 260, 60, 40});
    // Partly past the bottom edge: above the rect, unclamped.
    p.openNear(a, {100, 290, 30, 20});
    s.ctx.update(0);
    CHECK(p.bounds() == wb::Rect{100, 290 - 4 - 40, 60, 40});
    // Wholly past the right and bottom edges: still inside the window.
    p.openNear(a, {500, 400, 30, 20});
    s.ctx.update(0);
    CHECK(p.bounds() == wb::Rect{340, 260, 60, 40});
    CHECK(p.isOpen());
}

namespace {
// Records dismissByKey calls; `closeOnKey` false keeps the popup open (an override that does
// something else).
struct KeyDismissPopup : wb::Popup {
    int keyDismissals = 0;
    bool closeOnKey = true;
protected:
    void dismissByKey() override {
        ++keyDismissals;
        if (closeOnKey) wb::Popup::dismissByKey();
    }
};
}  // namespace

TEST_CASE("a key dismissal goes through dismissByKey and a press outside does not") {
    Setup s;
    auto& anchor = place(s.canvas.add<wb::Button>("a"), 0, 0, 40, 20);
    auto& outside = place(s.canvas.add<wb::Button>("b"), 150, 150, 190, 190);
    auto& p = s.w.overlay().add<KeyDismissPopup>();
    block(p, 60, 60);
    int closed = 0;
    p.onClosed([&] { ++closed; });
    s.ctx.update(0);
    p.open(anchor);
    s.ctx.update(0);
    // Escape: through dismissByKey, whose default closes.
    key(s.ctx, s.w, wb::Key::Escape);
    CHECK(p.keyDismissals == 1);
    CHECK_FALSE(p.isOpen());
    CHECK(closed == 1);
    // A press outside: closed, without dismissByKey.
    p.open(anchor);
    s.ctx.update(0);
    click(s.ctx, s.w, outside.bounds().center());
    CHECK(p.keyDismissals == 1);
    CHECK_FALSE(p.isOpen());
    CHECK(closed == 2);
    // An override that does not close keeps the popup open, and Back and gamepad B go there too.
    p.closeOnKey = false;
    p.open(anchor);
    s.ctx.update(0);
    key(s.ctx, s.w, wb::Key::Escape);
    key(s.ctx, s.w, wb::Key::Back);
    s.ctx.queueEvent(s.w.id(), wb::GamepadEvent{wb::GamepadButton::B, true});
    s.ctx.update(0);
    CHECK(p.keyDismissals == 4);
    CHECK(p.isOpen());
    CHECK(closed == 2);
}
