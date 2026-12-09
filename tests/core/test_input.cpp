#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace {

auto click(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, p});
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, {}, p});
    c.update(0);
}

void pointer(wb::Context& c, wb::Window& w, wb::PointerAction a, wb::Vec2 p,
             wb::PointerType t = wb::PointerType::Mouse, std::uint64_t id = 0) {
    c.queueEvent(w.id(), wb::PointerEvent{a, t, p, 0, id});
    c.update(0);
}

bool has(const wb::Widget& w, wb::WidgetState flag) { return (w.state() & flag) != 0; }

// Places a Canvas child at the window-relative rect (x0, y0)-(x1, y1).
template <class T>
T& place(T& w, float x0, float y0, float x1, float y1) {
    w.layout().offsets = {x0, y0, x1, y1};
    return w;
}

// Records the pointer actions it receives; counts activations.
struct Probe : wb::Widget {
    std::vector<wb::PointerAction> got;
    int scrolls = 0;
    wb::Vec2 lastScrollPos{};
    int activations = 0;
    bool consume = false;
    std::function<void(const wb::PointerEvent&)> onPointer;
    std::function<void()> onActivate;

    bool handleEvent(const wb::Event& e) override {
        if (auto* p = std::get_if<wb::PointerEvent>(&e)) {
            got.push_back(p->action);
            if (onPointer) onPointer(*p);
        } else if (auto* sc = std::get_if<wb::ScrollEvent>(&e)) {
            ++scrolls;
            lastScrollPos = sc->pos;
        }
        return consume;
    }

protected:
    void activate() override {
        ++activations;
        if (onActivate) onActivate();
    }
};

using A = wb::PointerAction;

}  // namespace

// ---- From the brief ----

TEST_CASE("onClick fires on press+release inside") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    int n = 0; auto& b = w.root().add<wb::Canvas>().add<wb::Button>("OK");
    b.layout().offsets = {10,10,110,40};
    b.onClick([&]{ ++n; });
    ctx.update(0); click(ctx, w, {20,20});
    CHECK(n == 1);
}
TEST_CASE("release outside cancels click") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    int n = 0; auto& b = w.root().add<wb::Button>("OK"); b.onClick([&]{ ++n; });
    ctx.update(0);
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {5,5}});
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, {}, {500,500}});
    ctx.update(0); CHECK(n == 0);
}
TEST_CASE("disabled button blocks but does not click") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    int under = 0, n = 0;
    auto& back = w.root().add<wb::Button>("back"); back.onClick([&]{ ++under; });
    auto& b = w.root().add<wb::Button>("front"); b.onClick([&]{ ++n; }); b.setEnabled(false);
    ctx.update(0); click(ctx, w, {5,5});
    CHECK(n == 0); CHECK(under == 0);
}
TEST_CASE("button removing itself (and its parent) in onClick is safe") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& panel = w.root().add<wb::Panel>();
    auto& b = panel.add<wb::Button>("x");
    b.onClick([&]{ b.remove(); panel.remove(); });
    ctx.update(0); click(ctx, w, {20,20});
    CHECK(w.root().children().empty());
    click(ctx, w, {20,20});   // no crash on stale hover/capture
}
TEST_CASE("hover state set and cleared, disabling hovered clears it") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& b = w.root().add<wb::Button>("x"); ctx.update(0);
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Move, {}, {5,5}}); ctx.update(0);
    CHECK((b.state() & wb::WidgetState::Hovered) != 0);
    b.setEnabled(false);
    CHECK((b.state() & wb::WidgetState::Hovered) == 0);
}
TEST_CASE("events are per window") {
    wb::Context ctx; auto& w1 = ctx.createWindow({.size{100,100}}); auto& w2 = ctx.createWindow({.size{100,100}});
    int n1 = 0, n2 = 0;
    w1.root().add<wb::Button>("a").onClick([&]{ ++n1; });
    w2.root().add<wb::Button>("b").onClick([&]{ ++n2; });
    ctx.update(0); click(ctx, w2, {5,5});
    CHECK(n1 == 0); CHECK(n2 == 1);
}

// ---- Button ----

TEST_CASE("Button: typeName, role, focusable, onClick chains, setText") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    int n = 0;
    auto& b = w.root().add<wb::Button>("OK").onClick([&]{ ++n; }).onClick([&]{ n += 10; });
    CHECK(b.typeName() == "Button");
    CHECK(b.role() == wb::Role::Button);
    CHECK(b.focusable());
    CHECK(b.text() == "OK");
    CHECK(&b.setText("Cancel") == &b);
    CHECK(b.text() == "Cancel");
    ctx.update(0); click(ctx, w, {5,5});
    CHECK(n == 11);
    CHECK(b.clicked.size() == 2);
}
TEST_CASE("Button measures its text plus padding and paints it in its content box") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,100}});
    auto& row = w.root().add<wb::Row>();
    auto& b = row.add<wb::Button>("Hello");
    b.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    const wb::Insets pad = b.style().padding;
    REQUIRE(pad.left == 12); REQUIRE(pad.top == 6);
    CHECK(b.bounds().w == doctest::Approx(5 * 0.6f * 14 + 24));
    CHECK(b.bounds().h == doctest::Approx(1.2f * 14 + 12));
    CHECK(b.children().empty());
    // MonoTestFont glyphs have no bearing, so the first glyph quad starts at the content box.
    auto& dl = ctx.paintWindow(w);
    auto it = std::ranges::find_if(dl.commands, [](auto& c){ return c.texture == wb::TextureId{1}; });
    REQUIRE(it != dl.commands.end());
    CHECK(dl.vertices[dl.indices[it->indexOffset]].pos.x == doctest::Approx(b.bounds().x + 12));
}
TEST_CASE("clicking on the Button's label text lands on the Button") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,100}});
    int n = 0; auto& b = w.root().add<wb::Row>().add<wb::Button>("Hello");
    b.onClick([&]{ ++n; });
    ctx.update(0);
    click(ctx, w, b.bounds().center());
    CHECK(n == 1);
}
TEST_CASE("Button label paints in the Button's foreground, following its state") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& b = w.root().add<wb::Button>("x");
    ctx.update(0);
    auto glyphColor = [&] {
        auto& dl = ctx.paintWindow(w);
        for (auto& c : dl.commands)
            if (c.texture == wb::TextureId{1}) return dl.vertices[dl.indices[c.indexOffset]].color;
        return 0u;
    };
    CHECK(glyphColor() == b.style().foreground.packABGR());
    b.setEnabled(false);
    ctx.update(10);  // past any transition
    CHECK(glyphColor() == b.style().foreground.packABGR());
    CHECK(b.style().foreground.packABGR() == ctx.theme().tokens().palette.textMuted.packABGR());
}

// ---- Hit testing ----

TEST_CASE("topmost child wins, a widget under a hidden ancestor is never hit") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& under = place(canvas.add<Probe>(), 0, 0, 100, 100);
    auto& hidden = place(canvas.add<wb::Canvas>(), 0, 0, 100, 100);
    auto& over = place(hidden.add<Probe>(), 0, 0, 100, 100);
    ctx.update(0);
    click(ctx, w, {5,5});
    CHECK(over.activations == 1); CHECK(under.activations == 0);
    hidden.setVisible(false); ctx.update(0);
    click(ctx, w, {5,5});
    CHECK(over.activations == 1); CHECK(under.activations == 1);
}
TEST_CASE("a widget that is not hit-test visible is skipped but its children are tested") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& under = place(canvas.add<Probe>(), 0, 0, 100, 100);
    auto& ghost = place(canvas.add<wb::Canvas>(), 0, 0, 100, 100);
    ghost.setHitTestVisible(false);
    CHECK_FALSE(ghost.hitTestVisible());
    auto& child = place(ghost.add<Probe>(), 50, 0, 100, 100);
    ctx.update(0);
    click(ctx, w, {10,10});
    click(ctx, w, {60,10});
    CHECK(under.activations == 1); CHECK(child.activations == 1);
}
TEST_CASE("disabled widget blocks the widget underneath and receives no events") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& under = w.root().add<Probe>();
    auto& over = w.root().add<Probe>(); over.setEnabled(false);
    ctx.update(0);
    click(ctx, w, {5,5});
    pointer(ctx, w, A::Move, {6,6});
    CHECK(over.got.empty()); CHECK(under.got.empty());
    CHECK_FALSE(has(over, wb::WidgetState::Hovered)); CHECK_FALSE(has(under, wb::WidgetState::Hovered));
}
TEST_CASE("clicking empty space hits nothing (the window root is not a target)") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    ctx.update(0);
    click(ctx, w, {5,5});
    CHECK_FALSE(has(w.root(), wb::WidgetState::Hovered));
    CHECK_FALSE(has(w.root(), wb::WidgetState::Pressed));
}

// ---- Hover / capture / pressed ----

TEST_CASE("Down presses and captures, Up releases, Move and Up go to the capturer") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& a = place(canvas.add<Probe>(), 0, 0, 50, 50);
    auto& b = place(canvas.add<Probe>(), 100, 0, 150, 50);
    ctx.update(0);
    pointer(ctx, w, A::Down, {10,10});
    CHECK(has(a, wb::WidgetState::Pressed)); CHECK(has(a, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Move, {110,10});
    CHECK(b.got.empty());
    CHECK_FALSE(has(b, wb::WidgetState::Hovered));   // hover only applies to the capturer while captured
    CHECK_FALSE(has(a, wb::WidgetState::Hovered));   // pointer is outside the capturer
    CHECK(has(a, wb::WidgetState::Pressed));
    pointer(ctx, w, A::Move, {20,20});
    CHECK(has(a, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Up, {20,20});
    CHECK_FALSE(has(a, wb::WidgetState::Pressed)); CHECK(has(a, wb::WidgetState::Hovered));
    CHECK(a.got == std::vector{A::Down, A::Move, A::Move, A::Up});
    CHECK(a.activations == 1);
    // A plain move now goes to the widget under the pointer.
    pointer(ctx, w, A::Move, {110,10});
    CHECK(has(b, wb::WidgetState::Hovered)); CHECK_FALSE(has(a, wb::WidgetState::Hovered));
    CHECK(b.got == std::vector{A::Move});
}
TEST_CASE("Cancel releases capture without a click") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = w.root().add<Probe>(); ctx.update(0);
    pointer(ctx, w, A::Down, {5,5});
    pointer(ctx, w, A::Cancel, {5,5});
    CHECK_FALSE(has(p, wb::WidgetState::Pressed));
    CHECK(p.activations == 0);
    CHECK(p.got == std::vector{A::Down, A::Cancel});
    pointer(ctx, w, A::Up, {5,5});   // no capture: an ordinary Up, no click
    CHECK(p.activations == 0);
}
TEST_CASE("Leave clears hover") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& b = w.root().add<wb::Button>("x"); ctx.update(0);
    pointer(ctx, w, A::Move, {5,5});
    REQUIRE(has(b, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Leave, {});
    CHECK_FALSE(has(b, wb::WidgetState::Hovered));
}
TEST_CASE("hover changes drive the Button's style transition") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& b = w.root().add<wb::Button>("x"); ctx.update(0);
    auto normal = b.style().background;
    pointer(ctx, w, A::Move, {5,5});
    ctx.update(10);
    CHECK(b.style().background.packABGR() != normal.packABGR());
}

// ---- Bubbling ----

TEST_CASE("unhandled pointer and scroll events bubble to the parent") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& parent = w.root().add<Probe>();
    auto& child = parent.add<Probe>();
    ctx.update(0);
    child.arrange({0, 0, 50, 50});
    ctx.queueEvent(w.id(), wb::ScrollEvent{{5,5}, {0,1}});
    pointer(ctx, w, A::Down, {5,5});
    CHECK(child.got == std::vector{A::Down}); CHECK(parent.got == std::vector{A::Down});
    CHECK(child.scrolls == 1); CHECK(parent.scrolls == 1);
    child.consume = true;
    pointer(ctx, w, A::Up, {5,5});
    CHECK(child.got == std::vector{A::Down, A::Up}); CHECK(parent.got == std::vector{A::Down});
    CHECK(child.activations == 1); CHECK(parent.activations == 0);
}

// ---- Removing, hiding, disabling ----

TEST_CASE("hiding an ancestor of the captured widget clears pressed/hover and drops the capture") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& box = w.root().add<wb::Canvas>();
    auto& p = place(box.add<Probe>(), 0, 0, 100, 100);
    ctx.update(0);
    pointer(ctx, w, A::Down, {5,5});
    REQUIRE(has(p, wb::WidgetState::Pressed)); REQUIRE(has(p, wb::WidgetState::Hovered));
    box.setVisible(false);
    CHECK_FALSE(has(p, wb::WidgetState::Pressed)); CHECK_FALSE(has(p, wb::WidgetState::Hovered));
    box.setVisible(true); ctx.update(0);
    pointer(ctx, w, A::Move, {6,6});
    pointer(ctx, w, A::Up, {6,6});
    CHECK(p.got == std::vector{A::Down});   // dropped until the next Down
    CHECK(p.activations == 0);
    CHECK(has(p, wb::WidgetState::Hovered));  // the release that ends the dropped capture re-hovers (2c-1)
    click(ctx, w, {5,5});
    CHECK(p.activations == 1);
}
TEST_CASE("disabling an ancestor of the captured widget drops the capture") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& box = w.root().add<wb::Canvas>();
    auto& p = place(box.add<Probe>(), 0, 0, 100, 100);
    ctx.update(0);
    pointer(ctx, w, A::Down, {5,5});
    box.setEnabled(false);
    CHECK_FALSE(has(p, wb::WidgetState::Pressed)); CHECK_FALSE(has(p, wb::WidgetState::Hovered));
    box.setEnabled(true);
    pointer(ctx, w, A::Up, {5,5});
    CHECK(p.activations == 0);
    CHECK(p.got == std::vector{A::Down});
}
TEST_CASE("destroying the captured, hovered widget mid-drag is safe, its pointer is dropped") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& doomed = place(canvas.add<Probe>(), 0, 0, 100, 100);
    auto& other = place(canvas.add<Probe>(), 100, 0, 200, 100);
    ctx.update(0);
    pointer(ctx, w, A::Down, {5,5});
    doomed.remove();   // immediate: not dispatching
    pointer(ctx, w, A::Move, {150,5});
    pointer(ctx, w, A::Up, {150,5});
    CHECK(other.got.empty());   // the dropped capture swallows Move and Up
    CHECK(other.activations == 0);
    pointer(ctx, w, A::Move, {150,5});
    CHECK(has(other, wb::WidgetState::Hovered));
    click(ctx, w, {150,5});
    CHECK(other.activations == 1);
}
TEST_CASE("removing the widget from its Down handler is safe and suppresses the click") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = w.root().add<Probe>();
    bool gone = false; p.destroyed.connect([&]{ gone = true; });
    p.onPointer = [&](const wb::PointerEvent& e) {
        if (e.action == A::Down) { p.remove(); CHECK_FALSE(gone); }
    };
    ctx.update(0);
    click(ctx, w, {5,5});   // Down and Up in the same update: Up must not reach a dead widget
    CHECK(gone);
    CHECK(w.root().children().empty());
}
TEST_CASE("removing the widget from its Up handler suppresses the click") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = w.root().add<Probe>();
    int activations = 0;
    p.onPointer = [&](const wb::PointerEvent& e) {
        if (e.action == A::Up) { activations = p.activations; p.remove(); }
    };
    p.onActivate = [&] { ++activations; };
    ctx.update(0);
    click(ctx, w, {5,5});
    CHECK(activations == 0);
    CHECK(w.root().children().empty());
}
TEST_CASE("disabling the widget from its Up handler suppresses the click") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = w.root().add<Probe>();
    p.onPointer = [&](const wb::PointerEvent& e) { if (e.action == A::Up) p.setEnabled(false); };
    ctx.update(0);
    click(ctx, w, {5,5});
    CHECK(p.activations == 0);
    CHECK_FALSE(has(p, wb::WidgetState::Pressed));
}
TEST_CASE("destroying the window from onClick is safe, later events for it are dropped") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto id = w.id();
    int n = 0;
    w.root().add<wb::Button>("x").onClick([&]{ ++n; ctx.destroyWindow(w); });
    ctx.update(0);
    ctx.queueEvent(id, wb::PointerEvent{A::Down, {}, {5,5}});
    ctx.queueEvent(id, wb::PointerEvent{A::Up, {}, {5,5}});
    ctx.queueEvent(id, wb::PointerEvent{A::Down, {}, {5,5}});
    ctx.queueEvent(id, wb::PointerEvent{A::Up, {}, {5,5}});
    ctx.update(0);
    CHECK(n == 1);
    CHECK(ctx.windows().empty());
    ctx.queueEvent(id, wb::PointerEvent{A::Move, {}, {5,5}});
    ctx.queueEvent(wb::WindowId{999}, wb::PointerEvent{A::Move, {}, {5,5}});
    ctx.update(0);
}
TEST_CASE("events run in queue order before posted jobs") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    std::string order;
    auto& p = w.root().add<Probe>();
    p.onPointer = [&](const wb::PointerEvent& e) { order += e.action == A::Down ? 'd' : 'u'; };
    ctx.update(0);
    ctx.post([&]{ order += 'j'; });
    ctx.queueEvent(w.id(), wb::PointerEvent{A::Down, {}, {5,5}});
    ctx.queueEvent(w.id(), wb::PointerEvent{A::Up, {}, {5,5}});
    ctx.update(0);
    CHECK(order == "duj");
}

// ---- Multiple pointers ----

TEST_CASE("each pointerId has its own capture") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& a = place(canvas.add<Probe>(), 0, 0, 100, 100);
    auto& b = place(canvas.add<Probe>(), 100, 0, 200, 100);
    ctx.update(0);
    const auto T = wb::PointerType::Touch;
    pointer(ctx, w, A::Down, {10,10}, T, 1);
    pointer(ctx, w, A::Down, {110,10}, T, 2);
    CHECK(has(a, wb::WidgetState::Pressed)); CHECK(has(b, wb::WidgetState::Pressed));
    pointer(ctx, w, A::Up, {110,10}, T, 2);
    CHECK(b.activations == 1); CHECK(a.activations == 0);
    CHECK(has(a, wb::WidgetState::Pressed)); CHECK_FALSE(has(b, wb::WidgetState::Pressed));
    pointer(ctx, w, A::Up, {10,10}, T, 1);
    CHECK(a.activations == 1);
    CHECK_FALSE(has(a, wb::WidgetState::Pressed));
}
TEST_CASE("a widget captured by two pointers stays pressed until both release") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = w.root().add<Probe>(); ctx.update(0);
    const auto T = wb::PointerType::Touch;
    pointer(ctx, w, A::Down, {10,10}, T, 1);
    pointer(ctx, w, A::Down, {20,20}, T, 2);
    pointer(ctx, w, A::Up, {10,10}, T, 1);
    CHECK(has(p, wb::WidgetState::Pressed));
    pointer(ctx, w, A::Up, {20,20}, T, 2);
    CHECK_FALSE(has(p, wb::WidgetState::Pressed));
    CHECK(p.activations == 2);
}
TEST_CASE("touch sets hover only while down, touch moves without contact do not hover") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = w.root().add<Probe>(); ctx.update(0);
    const auto T = wb::PointerType::Touch;
    pointer(ctx, w, A::Move, {10,10}, T, 7);
    CHECK_FALSE(has(p, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Down, {10,10}, T, 7);
    CHECK(has(p, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Up, {10,10}, T, 7);
    CHECK_FALSE(has(p, wb::WidgetState::Hovered));
    CHECK(p.activations == 1);
    pointer(ctx, w, A::Move, {10,10}, wb::PointerType::Pen, 3);
    CHECK(has(p, wb::WidgetState::Hovered));
}

TEST_CASE("a second touch never steals hover from a pointer that holds a capture") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& a = place(canvas.add<Probe>(), 0, 0, 100, 100);
    auto& b = place(canvas.add<Probe>(), 100, 0, 200, 100);
    ctx.update(0);
    const auto T = wb::PointerType::Touch;
    pointer(ctx, w, A::Down, {10,10}, T, 1);
    CHECK(has(a, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Down, {110,10}, T, 2);
    CHECK(has(a, wb::WidgetState::Hovered)); CHECK_FALSE(has(b, wb::WidgetState::Hovered));
    CHECK(has(b, wb::WidgetState::Pressed));
    pointer(ctx, w, A::Move, {120,20}, T, 2);
    CHECK(has(a, wb::WidgetState::Hovered)); CHECK_FALSE(has(b, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Up, {10,10}, T, 1);
    CHECK_FALSE(has(a, wb::WidgetState::Hovered));
    CHECK(a.activations == 1);
    pointer(ctx, w, A::Move, {130,30}, T, 2);
    CHECK(has(b, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Up, {130,30}, T, 2);
    CHECK(b.activations == 1);
    CHECK_FALSE(has(b, wb::WidgetState::Hovered));
}
TEST_CASE("mouse moves do not steal hover from a captured touch") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& a = place(canvas.add<Probe>(), 0, 0, 100, 100);
    auto& b = place(canvas.add<Probe>(), 100, 0, 200, 100);
    ctx.update(0);
    const auto T = wb::PointerType::Touch;
    pointer(ctx, w, A::Down, {10,10}, T, 7);
    pointer(ctx, w, A::Move, {110,10});
    CHECK(has(a, wb::WidgetState::Hovered)); CHECK_FALSE(has(b, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Up, {10,10}, T, 7);
    CHECK_FALSE(has(a, wb::WidgetState::Hovered)); CHECK_FALSE(has(b, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Move, {110,10});
    CHECK(has(b, wb::WidgetState::Hovered));
}
TEST_CASE("a touch with pointerId 0 and the mouse keep separate captures and hover") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& a = place(canvas.add<Probe>(), 0, 0, 100, 100);
    auto& b = place(canvas.add<Probe>(), 100, 0, 200, 100);
    ctx.update(0);
    const auto T = wb::PointerType::Touch;
    pointer(ctx, w, A::Down, {10,10});
    pointer(ctx, w, A::Down, {110,10}, T, 0);
    CHECK(has(a, wb::WidgetState::Pressed)); CHECK(has(b, wb::WidgetState::Pressed));
    // The mouse owns hover and holds its capture: the touch with the same id does not take it.
    CHECK(has(a, wb::WidgetState::Hovered)); CHECK_FALSE(has(b, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Up, {110,10}, T, 0);
    CHECK(b.activations == 1);
    CHECK(has(a, wb::WidgetState::Pressed));
    CHECK(has(a, wb::WidgetState::Hovered)); CHECK_FALSE(has(b, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Up, {10,10});
    CHECK(a.activations == 1);
    CHECK(has(a, wb::WidgetState::Hovered));
}
TEST_CASE("Cancel from the touch that owns hover releases it for another pointer") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& a = place(canvas.add<Probe>(), 0, 0, 100, 100);
    auto& b = place(canvas.add<Probe>(), 100, 0, 200, 100);
    ctx.update(0);
    const auto T = wb::PointerType::Touch;
    pointer(ctx, w, A::Down, {10,10}, T, 1);
    pointer(ctx, w, A::Down, {110,10}, T, 2);
    REQUIRE(has(a, wb::WidgetState::Hovered)); REQUIRE_FALSE(has(b, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Cancel, {10,10}, T, 1);
    CHECK_FALSE(has(a, wb::WidgetState::Hovered));
    CHECK_FALSE(has(a, wb::WidgetState::Pressed));
    CHECK(a.activations == 0);
    pointer(ctx, w, A::Move, {120,20}, T, 2);  // the other touch now owns hover
    CHECK(has(b, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Up, {120,20}, T, 2);
    CHECK(b.activations == 1);
}
TEST_CASE("removing the captured widget mid-capture drops the capture until the release") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& a = place(canvas.add<Probe>(), 0, 0, 100, 100);
    auto& b = place(canvas.add<Probe>(), 100, 0, 200, 100);
    ctx.update(0);
    const auto T = wb::PointerType::Touch;
    pointer(ctx, w, A::Down, {10,10}, T, 1);
    REQUIRE(has(a, wb::WidgetState::Pressed));
    a.remove();
    ctx.update(0);
    // The rest of the gesture goes nowhere: b is neither hovered, pressed nor activated.
    pointer(ctx, w, A::Move, {120,20}, T, 1);
    CHECK(b.got.empty());
    CHECK_FALSE(has(b, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Up, {120,20}, T, 1);
    CHECK(b.got.empty());
    CHECK(b.activations == 0);
    // The next gesture of the same touch starts fresh.
    pointer(ctx, w, A::Down, {120,20}, T, 1);
    CHECK(has(b, wb::WidgetState::Pressed)); CHECK(has(b, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Up, {120,20}, T, 1);
    CHECK(b.activations == 1);
}
TEST_CASE("Leave from a pointer that does not own hover changes nothing") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& a = place(canvas.add<Probe>(), 0, 0, 100, 100);
    ctx.update(0);
    pointer(ctx, w, A::Down, {10,10}, wb::PointerType::Touch, 3);
    pointer(ctx, w, A::Leave, {});
    CHECK(has(a, wb::WidgetState::Hovered));
}

// ---- Pointer buttons ----

namespace {
void button(wb::Context& c, wb::Window& w, wb::PointerAction a, int btn, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, btn, 0});
    c.update(0);
}
}  // namespace

TEST_CASE("only the primary button activates, a right click does not") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& p = w.root().add<Probe>(); ctx.update(0);
    button(ctx, w, A::Down, 1, {5,5}); button(ctx, w, A::Up, 1, {5,5});
    CHECK(p.activations == 0);
    CHECK_FALSE(has(p, wb::WidgetState::Pressed));
    button(ctx, w, A::Down, 0, {5,5}); button(ctx, w, A::Up, 0, {5,5});
    CHECK(p.activations == 1);
}

TEST_CASE("left-down, right-down, right-up, left-up inside activates once") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& p = w.root().add<Probe>(); ctx.update(0);
    button(ctx, w, A::Down, 0, {5,5});
    button(ctx, w, A::Down, 1, {5,5});
    button(ctx, w, A::Up, 1, {5,5});
    CHECK(p.activations == 0);
    CHECK(has(p, wb::WidgetState::Pressed));      // the right release did not end the capture
    button(ctx, w, A::Up, 0, {5,5});
    CHECK(p.activations == 1);
    CHECK_FALSE(has(p, wb::WidgetState::Pressed));
}

TEST_CASE("a left drag with a right chord does not move the capture") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& cv = w.root().add<wb::Canvas>();
    auto& a = place(cv.add<Probe>(), 0, 0, 50, 50);
    auto& b = place(cv.add<Probe>(), 100, 0, 150, 50);
    ctx.update(0);
    button(ctx, w, A::Down, 0, {10,10});
    button(ctx, w, A::Down, 1, {120,10});    // chord lands over b: must not capture b
    CHECK(b.got.empty());
    CHECK_FALSE(has(b, wb::WidgetState::Pressed));
    button(ctx, w, A::Move, 0, {120,10});
    CHECK(b.got.empty());
    button(ctx, w, A::Up, 1, {120,10});
    button(ctx, w, A::Up, 0, {120,10});      // released outside a: no click
    CHECK(a.activations == 0); CHECK(b.activations == 0);
    CHECK_FALSE(has(a, wb::WidgetState::Pressed));
}

TEST_CASE("a chorded press alone never produces a click") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& p = w.root().add<Probe>(); ctx.update(0);
    button(ctx, w, A::Down, 1, {5,5}); button(ctx, w, A::Down, 2, {5,5});
    button(ctx, w, A::Up, 2, {5,5}); button(ctx, w, A::Up, 1, {5,5});
    CHECK(p.activations == 0);
    CHECK_FALSE(has(p, wb::WidgetState::Pressed));
}

TEST_CASE("a primary release outside the capturer is not a click, even if a chord releases inside") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = place(w.root().add<wb::Canvas>().add<Probe>(), 0, 0, 50, 50);
    ctx.update(0);
    button(ctx, w, A::Down, 0, {5,5});
    button(ctx, w, A::Down, 1, {5,5});
    button(ctx, w, A::Up, 0, {150,5});   // primary released outside
    button(ctx, w, A::Up, 1, {5,5});     // chord released inside
    CHECK(p.activations == 0);
    CHECK_FALSE(has(p, wb::WidgetState::Pressed));
}

TEST_CASE("pointer and scroll positions are divided by userScale before routing") {
    wb::Context ctx; ctx.setUserScale(2.0f);
    auto& w = ctx.createWindow({.size = {400, 300}});
    auto& canvas = w.root().add<wb::Canvas>();
    int clicks = 0;
    place(canvas.add<wb::Button>("b"), 140, 0, 160, 20).onClick([&] { ++clicks; });
    auto& probe = place(canvas.add<Probe>(), 0, 100, 50, 140);
    ctx.update(0);
    click(ctx, w, {300, 10});  // layout (150, 5): inside the button's 140..160
    CHECK(clicks == 1);
    click(ctx, w, {150, 10});  // layout (75, 5): outside it
    CHECK(clicks == 1);
    wb::Vec2 seen{};
    probe.onPointer = [&](const wb::PointerEvent& e) { seen = e.pos; };
    pointer(ctx, w, wb::PointerAction::Move, {40, 240});
    CHECK(seen == wb::Vec2{20, 120});
    ctx.queueEvent(w.id(), wb::ScrollEvent{{60, 220}, {0, 1}});
    ctx.update(0);
    CHECK(probe.scrolls == 1);
    CHECK(probe.lastScrollPos == wb::Vec2{30, 110});
}

// ---- Clip-aware inside tests ----

namespace {
// A Panel (which clips) at 0..100 x 0..100 holding a Button at window x 50..150, y 10..40.
struct ClippedButton {
    wb::Panel* panel;
    wb::Button* button;
    int clicks = 0;
    ClippedButton(wb::Context& ctx, wb::Window& w) {
        auto& canvas = w.root().add<wb::Canvas>();
        panel = &place(canvas.add<wb::Panel>(), 0, 0, 100, 100);
        auto& inner = panel->add<wb::Canvas>();
        inner.layout().stretch = 1;
        button = &inner.add<wb::Button>("x");
        button->onClick([this] { ++clicks; });
        ctx.update(0);
        const wb::Insets pad = panel->style().padding;
        place(*button, 50 - pad.left, 10 - pad.top, 150 - pad.left, 40 - pad.top);
        ctx.update(0);
        REQUIRE(button->bounds().x == doctest::Approx(50));
        REQUIRE(button->bounds().w == doctest::Approx(100));
    }
};
}  // namespace

TEST_CASE("visibleBounds is the bounds intersected with every clipping ancestor") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    ClippedButton cb(ctx, w);
    const wb::Rect v = cb.button->visibleBounds();
    CHECK(v.x == doctest::Approx(50)); CHECK(v.y == doctest::Approx(10));
    CHECK(v.w == doctest::Approx(50)); CHECK(v.h == doctest::Approx(30));
    place(*cb.panel, 0, 0, 40, 100);
    ctx.update(0);
    CHECK(cb.button->visibleBounds().empty());
    place(*cb.panel, 0, 0, 100, 100);
    ctx.update(0);
    REQUIRE_FALSE(cb.button->visibleBounds().empty());
    cb.panel->setVisible(false);
    CHECK(cb.button->visibleBounds().empty());
}
TEST_CASE("a release over the clipped-away part of a button is not a click") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    ClippedButton cb(ctx, w);
    pointer(ctx, w, A::Down, {75,20});
    pointer(ctx, w, A::Up, {125,20});
    CHECK(cb.clicks == 0);
    pointer(ctx, w, A::Down, {75,20});
    pointer(ctx, w, A::Up, {90,20});
    CHECK(cb.clicks == 1);
}
TEST_CASE("hover under a capture ignores the clipped part") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    ClippedButton cb(ctx, w);
    pointer(ctx, w, A::Down, {75,20});
    REQUIRE(has(*cb.button, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Move, {125,20});
    CHECK_FALSE(has(*cb.button, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Move, {90,20});
    CHECK(has(*cb.button, wb::WidgetState::Hovered));
}

// ---- Hover refresh after layout, hide and disable ----

TEST_CASE("hiding the hovered widget hovers what is underneath on the next update") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& bottom = place(canvas.add<Probe>(), 0, 0, 100, 100);
    auto& top = place(canvas.add<Probe>(), 0, 0, 100, 100);
    ctx.update(0);
    pointer(ctx, w, A::Move, {5,5});
    REQUIRE(has(top, wb::WidgetState::Hovered));
    top.setVisible(false); ctx.update(0);
    CHECK(has(bottom, wb::WidgetState::Hovered));
}
TEST_CASE("re-enabling restores hover without a pointer move") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = w.root().add<Probe>();
    ctx.update(0);
    pointer(ctx, w, A::Move, {5,5});
    REQUIRE(has(p, wb::WidgetState::Hovered));
    p.setEnabled(false); ctx.update(0);
    CHECK_FALSE(has(p, wb::WidgetState::Hovered));
    p.setEnabled(true); ctx.update(0);
    CHECK(has(p, wb::WidgetState::Hovered));
}
TEST_CASE("a layout move updates hover") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& p = place(canvas.add<Probe>(), 0, 0, 50, 50);
    ctx.update(0);
    pointer(ctx, w, A::Move, {5,5});
    REQUIRE(has(p, wb::WidgetState::Hovered));
    place(p, 100, 0, 150, 50);
    ctx.update(0);
    CHECK_FALSE(has(p, wb::WidgetState::Hovered));
    CHECK_FALSE(has(canvas, wb::WidgetState::Hovered));
    CHECK_FALSE(has(w.root(), wb::WidgetState::Hovered));
    place(p, 0, 0, 50, 50);
    ctx.update(0);
    CHECK(has(p, wb::WidgetState::Hovered));
}
TEST_CASE("refresh never gives hover to a touch") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& a = place(canvas.add<Probe>(), 100, 0, 150, 50);
    ctx.update(0);
    const auto T = wb::PointerType::Touch;
    pointer(ctx, w, A::Down, {5,5}, T, 1);
    pointer(ctx, w, A::Up, {5,5}, T, 1);
    place(a, 0, 0, 50, 50);   // now under the touch's last position
    ctx.update(0);
    CHECK_FALSE(has(a, wb::WidgetState::Hovered));
    // A touch that owns hover through its capture keeps it: the mouse's stored position does not
    // take it back on refresh.
    auto& b = place(canvas.add<Probe>(), 150, 0, 200, 50);
    ctx.update(0);
    pointer(ctx, w, A::Move, {5,5});
    REQUIRE(has(a, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Down, {160,5}, T, 2);
    REQUIRE(has(b, wb::WidgetState::Hovered));
    a.layout();   // invalidates layout
    ctx.update(0);
    CHECK(has(b, wb::WidgetState::Hovered)); CHECK_FALSE(has(a, wb::WidgetState::Hovered));
}
TEST_CASE("refresh leaves hover alone while the owner holds a capture, live or dropped") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& under = place(canvas.add<Probe>(), 0, 0, 50, 50);
    auto& p = place(canvas.add<Probe>(), 0, 0, 50, 50);
    ctx.update(0);
    // Live: the capturer moves away from the pointer, and stays hovered until a Move.
    pointer(ctx, w, A::Down, {5,5});
    REQUIRE(has(p, wb::WidgetState::Hovered));
    place(p, 100, 0, 150, 50);
    ctx.update(0);
    CHECK(has(p, wb::WidgetState::Hovered)); CHECK_FALSE(has(under, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Up, {5,5});
    CHECK(has(under, wb::WidgetState::Hovered));
    // Dropped: hiding the capturer drops the capture, and nothing is re-hovered (refresh skips
    // the dropped entry) until its release, which re-hovers (2c-1).
    place(p, 0, 0, 50, 50);
    ctx.update(0);
    pointer(ctx, w, A::Down, {5,5});
    REQUIRE(has(p, wb::WidgetState::Hovered));
    p.setVisible(false);
    ctx.update(0);
    CHECK_FALSE(has(under, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Up, {5,5});
    CHECK(has(under, wb::WidgetState::Hovered));
    // Once the release ends the dropped entry, a layout change refreshes hover again.
    under.layout();
    ctx.update(0);
    CHECK(has(under, wb::WidgetState::Hovered));
}
TEST_CASE("an unchanged setHitTestVisible does not refresh hover, a change does") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = w.root().add<Probe>();
    ctx.update(0);
    pointer(ctx, w, A::Move, {5,5});
    REQUIRE(has(p, wb::WidgetState::Hovered));
    p.arrange({100, 0, 50, 50});   // moved away without invalidating layout
    p.setHitTestVisible(true);     // unchanged: no refresh
    ctx.update(0);
    CHECK(has(p, wb::WidgetState::Hovered));
    p.setHitTestVisible(false);
    ctx.update(0);
    CHECK_FALSE(has(p, wb::WidgetState::Hovered));
}
TEST_CASE("after a Leave, a layout change hovers nothing") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = w.root().add<Probe>();
    ctx.update(0);
    pointer(ctx, w, A::Move, {5,5});
    REQUIRE(has(p, wb::WidgetState::Hovered));
    pointer(ctx, w, A::Leave, {});
    REQUIRE_FALSE(has(p, wb::WidgetState::Hovered));
    p.layout();
    ctx.update(0);
    CHECK_FALSE(has(p, wb::WidgetState::Hovered));
}

// ---- Pass-through containers ----

TEST_CASE("layout containers pass clicks through") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    int n = 0;
    w.root().add<wb::Button>("under").onClick([&] { ++n; });
    auto& column = w.root().add<wb::Column>();
    auto& row = w.root().add<wb::Row>();
    auto& grid = w.root().add<wb::Grid>();
    auto& canvas = w.root().add<wb::Canvas>();
    CHECK_FALSE(column.hitTestVisible()); CHECK_FALSE(row.hitTestVisible());
    CHECK_FALSE(grid.hitTestVisible()); CHECK_FALSE(canvas.hitTestVisible());
    ctx.update(0);
    click(ctx, w, {5,5});
    CHECK(n == 1);
    auto& panel = w.root().add<wb::Panel>();
    CHECK(panel.hitTestVisible());
    ctx.update(0);
    click(ctx, w, {5,5});
    CHECK(n == 1);
}

// ---- Capture transfer ----

namespace {
// Takes the capture of the pointer that is moving over one of its descendants, on the first Move.
struct Grabber : Probe {
    bool took = false;
    bool handleEvent(const wb::Event& e) override {
        Probe::handleEvent(e);
        auto* p = std::get_if<wb::PointerEvent>(&e);
        if (p && p->action == A::Move && !took) {
            took = capturePointer(*p);
            return took;
        }
        return false;
    }
    bool grab(const wb::PointerEvent& e) { return capturePointer(e); }
};
}  // namespace

TEST_CASE("capturePointer moves a touch capture to an ancestor") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& parent = place(canvas.add<Grabber>(), 0, 0, 100, 100);
    auto& child = parent.add<Probe>();
    ctx.update(0);
    child.arrange({0, 0, 50, 50});
    const auto T = wb::PointerType::Touch;
    pointer(ctx, w, A::Down, {5,5}, T, 1);
    REQUIRE(has(child, wb::WidgetState::Pressed));
    pointer(ctx, w, A::Move, {30,5}, T, 1);
    CHECK(parent.took);
    REQUIRE_FALSE(child.got.empty());
    CHECK(child.got.back() == A::Cancel);
    CHECK_FALSE(has(child, wb::WidgetState::Pressed));
    CHECK(has(parent, wb::WidgetState::Pressed));
    pointer(ctx, w, A::Up, {30,5}, T, 1);
    CHECK(child.got == std::vector{A::Down, A::Move, A::Cancel});
    CHECK(parent.got.back() == A::Up);
    CHECK(child.activations == 0);
    CHECK(parent.activations == 0);
    CHECK_FALSE(has(parent, wb::WidgetState::Pressed));
}
TEST_CASE("capturePointer returns false when the pointer is not captured inside the widget") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& grabber = place(canvas.add<Grabber>(), 0, 0, 100, 100);
    auto& other = place(canvas.add<Probe>(), 100, 0, 200, 100);
    ctx.update(0);
    pointer(ctx, w, A::Move, {5,5});   // not captured at all
    CHECK(grabber.got == std::vector{A::Move});
    CHECK_FALSE(grabber.took);
    pointer(ctx, w, A::Down, {150,5});
    REQUIRE(has(other, wb::WidgetState::Pressed));
    // Captured by a widget outside the grabber: asked while a touch Move is routed to it.
    std::optional<bool> result;
    grabber.onPointer = [&](const wb::PointerEvent& p) {
        if (p.type == wb::PointerType::Touch && !result)
            result = grabber.grab(wb::PointerEvent{A::Move, wb::PointerType::Mouse, {150,5}});
    };
    pointer(ctx, w, A::Move, {5,5}, wb::PointerType::Touch, 3);
    REQUIRE(result);
    CHECK_FALSE(*result);
    CHECK(has(other, wb::WidgetState::Pressed));
    CHECK(other.got == std::vector{A::Down});
    pointer(ctx, w, A::Up, {150,5});
    CHECK(other.activations == 1);
}

TEST_CASE("capturePointer moves a mouse capture, and the release is no click") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& parent = place(canvas.add<Grabber>(), 0, 0, 100, 100);
    auto& child = place(parent.add<Probe>(), 0, 0, 50, 50);
    ctx.update(0);
    child.arrange({0, 0, 50, 50});
    pointer(ctx, w, A::Down, {5,5});
    pointer(ctx, w, A::Move, {6,5});
    CHECK(parent.took);
    CHECK(child.got == std::vector{A::Down, A::Move, A::Cancel});
    CHECK(has(parent, wb::WidgetState::Pressed));
    pointer(ctx, w, A::Up, {6,5});
    CHECK(parent.got.back() == A::Up);
    CHECK(parent.activations == 0);
    CHECK(child.activations == 0);
    CHECK_FALSE(has(parent, wb::WidgetState::Pressed));
}

TEST_CASE("capturePointer during the Up moves the capture and nothing clicks") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& parent = place(canvas.add<Grabber>(), 0, 0, 100, 100);
    auto& child = place(parent.add<Probe>(), 0, 0, 50, 50);
    ctx.update(0);
    child.arrange({0, 0, 50, 50});
    bool took = false;
    parent.onPointer = [&](const wb::PointerEvent& p) {
        if (p.action == A::Up) took = parent.grab(p);
    };
    pointer(ctx, w, A::Down, {5,5});
    pointer(ctx, w, A::Up, {5,5});
    CHECK(took);
    CHECK(child.got == std::vector{A::Down, A::Up, A::Cancel});
    CHECK(child.activations == 0);
    CHECK(parent.activations == 0);
    CHECK_FALSE(has(parent, wb::WidgetState::Pressed));
    CHECK_FALSE(has(child, wb::WidgetState::Pressed));
    pointer(ctx, w, A::Down, {5,5});  // the next press starts afresh
    CHECK(has(child, wb::WidgetState::Pressed));
    pointer(ctx, w, A::Up, {5,5});
}

TEST_CASE("capturePointer by the capturer itself keeps the capture but ends the click") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& g = place(canvas.add<Grabber>(), 0, 0, 100, 100);
    ctx.update(0);
    pointer(ctx, w, A::Down, {5,5});
    pointer(ctx, w, A::Move, {6,5});
    CHECK(g.took);
    CHECK(g.got == std::vector{A::Down, A::Move});  // no Cancel to itself
    CHECK(has(g, wb::WidgetState::Pressed));
    pointer(ctx, w, A::Up, {6,5});
    CHECK(g.activations == 0);
    CHECK_FALSE(has(g, wb::WidgetState::Pressed));
}

TEST_CASE("a user scale change keeps the hover under the resting mouse") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,200}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& top = place(canvas.add<Probe>(), 0, 0, 200, 30);
    auto& below = place(canvas.add<Probe>(), 0, 30, 200, 60);
    ctx.update(0);
    pointer(ctx, w, A::Move, {10, 40});  // platform units: layout (10, 40) at scale 1
    REQUIRE(has(below, wb::WidgetState::Hovered));
    ctx.setUserScale(2);  // the same platform point is layout (5, 20)
    ctx.update(0);
    CHECK(has(top, wb::WidgetState::Hovered));
    CHECK_FALSE(has(below, wb::WidgetState::Hovered));
}

namespace {

// Records each Down's click count and modifiers.
struct ClickProbe : wb::Widget {
    std::vector<int> clicks;
    std::vector<wb::Modifiers> mods;
    bool handleEvent(const wb::Event& e) override {
        if (auto* p = std::get_if<wb::PointerEvent>(&e); p && p->action == wb::PointerAction::Down) {
            clicks.push_back(p->clicks);
            mods.push_back(p->mods);
        }
        return false;
    }
};

// Queues a Down and an Up, routed by an update whose dt is the gap before them.
void tap(wb::Context& c, wb::Window& w, double gap, wb::Vec2 p, int button = 0,
         wb::PointerType t = wb::PointerType::Mouse, int platformClicks = 0, std::uint64_t id = 0) {
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, t, p, button, id, platformClicks});
    c.update(gap);
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, t, p, button, id});
    c.update(0);
}

}  // namespace

TEST_CASE("a second Down within the interval and slop counts two") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = place(w.root().add<wb::Canvas>().add<ClickProbe>(), 0, 0, 100, 100);
    ctx.update(0);
    tap(ctx, w, 0, {10, 10});
    tap(ctx, w, 0.2, {12, 11});
    CHECK(p.clicks == std::vector{1, 2});
    tap(ctx, w, 0.2, {12, 11});
    CHECK(p.clicks == std::vector{1, 2, 3});
}

TEST_CASE("after the interval the count restarts") {
    {
        wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
        auto& p = place(w.root().add<wb::Canvas>().add<ClickProbe>(), 0, 0, 100, 100);
        ctx.update(0);
        tap(ctx, w, 0, {10, 10});
        tap(ctx, w, 0.6, {10, 10});
        CHECK(p.clicks == std::vector{1, 1});
    }
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = place(w.root().add<wb::Canvas>().add<ClickProbe>(), 0, 0, 100, 100);
    ctx.setDoubleClickInterval(1.0);
    CHECK(ctx.doubleClickInterval() == 1.0);
    ctx.setDoubleClickInterval(-1);
    ctx.setDoubleClickInterval(std::nan(""));
    CHECK(ctx.doubleClickInterval() == 1.0);
    ctx.update(0);
    tap(ctx, w, 0, {10, 10});
    tap(ctx, w, 0.6, {10, 10});
    CHECK(p.clicks == std::vector{1, 2});
}

namespace {
void touchEv(wb::Context& c, wb::Window& w, wb::PointerAction a, std::uint64_t id, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{a, wb::PointerType::Touch, p, 0, id});
}
}  // namespace

TEST_CASE("two fingers landing together are not a double tap") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = place(w.root().add<wb::Canvas>().add<ClickProbe>(), 0, 0, 100, 100);
    ctx.update(0);
    touchEv(ctx, w, wb::PointerAction::Down, 1, {10, 10});
    touchEv(ctx, w, wb::PointerAction::Down, 2, {14, 10});
    ctx.update(0);
    CHECK(p.clicks == std::vector{1, 1});
}

TEST_CASE("a tap then a tap by a new finger id is a double tap") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = place(w.root().add<wb::Canvas>().add<ClickProbe>(), 0, 0, 100, 100);
    ctx.update(0);
    touchEv(ctx, w, wb::PointerAction::Down, 1, {10, 10});
    ctx.update(0);
    touchEv(ctx, w, wb::PointerAction::Up, 1, {10, 10});
    ctx.update(0.1);
    touchEv(ctx, w, wb::PointerAction::Down, 2, {14, 10});
    ctx.update(0);
    CHECK(p.clicks == std::vector{1, 2});
}

TEST_CASE("a second finger during a held double tap counts 1") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = place(w.root().add<wb::Canvas>().add<ClickProbe>(), 0, 0, 100, 100);
    ctx.update(0);
    touchEv(ctx, w, wb::PointerAction::Down, 1, {10, 10});
    ctx.update(0);
    touchEv(ctx, w, wb::PointerAction::Up, 1, {10, 10});
    ctx.update(0.1);
    touchEv(ctx, w, wb::PointerAction::Down, 2, {12, 10});
    ctx.update(0);
    touchEv(ctx, w, wb::PointerAction::Down, 3, {14, 10});
    ctx.update(0);
    CHECK(p.clicks == std::vector{1, 2, 1});
}

TEST_CASE("a reused finger id still double taps") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = place(w.root().add<wb::Canvas>().add<ClickProbe>(), 0, 0, 100, 100);
    ctx.update(0);
    tap(ctx, w, 0, {10, 10}, 0, wb::PointerType::Touch, 0, 0);
    tap(ctx, w, 0.1, {10, 10}, 0, wb::PointerType::Touch, 0, 0);
    CHECK(p.clicks == std::vector{1, 2});
}

TEST_CASE("mouse double clicks are unchanged") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = place(w.root().add<wb::Canvas>().add<ClickProbe>(), 0, 0, 100, 100);
    ctx.update(0);
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, {10, 10}, 0, 0});
    ctx.update(0);
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, {12, 10}, 0, 0});
    ctx.update(0.1);
    CHECK(p.clicks == std::vector{1, 2});
}

TEST_CASE("a zero double-click interval turns counting off") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = place(w.root().add<wb::Canvas>().add<ClickProbe>(), 0, 0, 100, 100);
    ctx.setDoubleClickInterval(0);
    ctx.update(0);
    // Two Downs at the same time() (queued in one update) still count one each.
    tap(ctx, w, 0, {10, 10});
    tap(ctx, w, 0, {10, 10});
    tap(ctx, w, 0, {10, 10}, 0, wb::PointerType::Touch);
    tap(ctx, w, 0, {10, 10}, 0, wb::PointerType::Touch);
    CHECK(p.clicks == std::vector{1, 1, 1, 1});
}

TEST_CASE("the default double-click interval is half a second") {
    wb::Context ctx;
    CHECK(ctx.doubleClickInterval() == 0.5);
}

TEST_CASE("a Down outside the slop restarts the count") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = place(w.root().add<wb::Canvas>().add<ClickProbe>(), 0, 0, 100, 100);
    ctx.update(0);
    tap(ctx, w, 0, {10, 10});
    tap(ctx, w, 0.1, {15, 10});
    CHECK(p.clicks == std::vector{1, 1});
    tap(ctx, w, 0, {50, 50}, 0, wb::PointerType::Touch);
    tap(ctx, w, 0.1, {62, 50}, 0, wb::PointerType::Touch);
    CHECK(p.clicks == std::vector{1, 1, 1, 2});
}

TEST_CASE("another button restarts the count") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = place(w.root().add<wb::Canvas>().add<ClickProbe>(), 0, 0, 100, 100);
    ctx.update(0);
    tap(ctx, w, 0, {10, 10}, 0);
    tap(ctx, w, 0.1, {10, 10}, 1);
    CHECK(p.clicks == std::vector{1, 1});
}

TEST_CASE("a count from the platform is kept") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = place(w.root().add<wb::Canvas>().add<ClickProbe>(), 0, 0, 100, 100);
    ctx.update(0);
    tap(ctx, w, 0, {10, 10}, 0, wb::PointerType::Mouse, 3);
    tap(ctx, w, 0.1, {10, 10});
    CHECK(p.clicks == std::vector{3, 4});
}

TEST_CASE("modifiers reach the widget") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = place(w.root().add<wb::Canvas>().add<ClickProbe>(), 0, 0, 100, 100);
    ctx.update(0);
    wb::PointerEvent e{wb::PointerAction::Down, wb::PointerType::Mouse, {5, 5}, 0, 0, 0, {.shift = true}};
    ctx.queueEvent(w.id(), e);
    ctx.update(0);
    REQUIRE(p.mods.size() == 1);
    CHECK(p.mods[0].shift);
    CHECK_FALSE(p.mods[0].ctrl);
}

TEST_CASE("touch taps with different finger ids still count") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& p = place(w.root().add<wb::Canvas>().add<ClickProbe>(), 0, 0, 100, 100);
    ctx.update(0);
    tap(ctx, w, 0, {10, 10}, 0, wb::PointerType::Touch, 0, 1);
    tap(ctx, w, 0.1, {14, 12}, 0, wb::PointerType::Touch, 0, 2);
    CHECK(p.clicks == std::vector{1, 2});
}

// ---- The capturing widget owns the cursor (Layer 2c-1) ----

namespace {

using Cursor = wb::PlatformBackend::Cursor;

// Answers `cur` (ResizeH unless changed); refresh() is the protected refreshCursor().
struct CursorBox : wb::Widget {
    Cursor cur = Cursor::ResizeH;
    Cursor cursor() const override { return cur; }
    void refresh() { refreshCursor(); }
};

struct HandBox : wb::Widget {
    Cursor cursor() const override { return Cursor::Hand; }
};

// A 400 x 200 window: the box at (10,10)-(110,60), the hand widget at (200,10)-(300,60).
struct CursorFixture {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    CursorBox& box;
    HandBox& hand;
    CursorFixture()
        : win(ctx.createWindow({.size{400, 200}})), canvas(win.root().add<wb::Canvas>()),
          box(place(canvas.add<CursorBox>(), 10, 10, 110, 60)), hand(place(canvas.add<HandBox>(), 200, 10, 300, 60)) {
        ctx.setPlatform(&plat);
        ctx.update(0);
    }
    ~CursorFixture() { ctx.setPlatform(nullptr); }
    void ptr(A a, wb::Vec2 p) { pointer(ctx, win, a, p); }
};

}  // namespace

TEST_CASE("a captured drag keeps the capturer's cursor outside its bounds") {
    CursorFixture f;
    f.ptr(A::Move, {250, 30});
    CHECK(f.plat.cursor == Cursor::Hand);
    f.ptr(A::Move, {50, 30});
    CHECK(f.plat.cursor == Cursor::ResizeH);
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {250, 30});
    CHECK_FALSE(has(f.hand, wb::WidgetState::Hovered));  // the hover still only applies to the capturer
    CHECK_FALSE(has(f.box, wb::WidgetState::Hovered));
    CHECK(f.plat.cursor == Cursor::ResizeH);
    f.ptr(A::Move, {380, 150});  // over nothing
    CHECK(f.plat.cursor == Cursor::ResizeH);
    f.ptr(A::Move, {250, 30});
    f.ptr(A::Up, {250, 30});
    CHECK(has(f.hand, wb::WidgetState::Hovered));
    CHECK(f.plat.cursor == Cursor::Hand);
    // A release inside the capturer keeps its cursor (it is hovered).
    f.ptr(A::Move, {50, 30});
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Up, {50, 30});
    CHECK(f.plat.cursor == Cursor::ResizeH);
}

TEST_CASE("refreshCursor of a capturer applies while the pointer is outside it") {
    CursorFixture f;
    f.ptr(A::Move, {50, 30});
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {250, 30});
    REQUIRE(f.plat.cursor == Cursor::ResizeH);
    f.box.cur = Cursor::ResizeV;
    f.box.refresh();
    CHECK(f.plat.cursor == Cursor::ResizeV);
    // The hovered widget's refreshCursor does not take the cursor from the capturer.
    f.ptr(A::Up, {250, 30});
    REQUIRE(f.plat.cursor == Cursor::Hand);
    f.box.cur = Cursor::Move;
    f.box.refresh();  // not hovered, not capturing: nothing
    CHECK(f.plat.cursor == Cursor::Hand);
}

TEST_CASE("a dropped capture hands the cursor back to the hover") {
    CursorFixture f;
    SUBCASE("hidden while the pointer is outside it") {
        f.ptr(A::Move, {50, 30});
        f.ptr(A::Down, {50, 30});
        f.ptr(A::Move, {250, 30});
        REQUIRE(f.plat.cursor == Cursor::ResizeH);
    }
    SUBCASE("hidden while the pointer is over it") {
        f.ptr(A::Move, {50, 30});
        f.ptr(A::Down, {50, 30});
        f.ptr(A::Move, {60, 30});
        REQUIRE(has(f.box, wb::WidgetState::Hovered));
        REQUIRE(f.plat.cursor == Cursor::ResizeH);
    }
    f.box.setVisible(false);
    // Nothing is hovered (the hover only applied to the capturer): Arrow.
    CHECK_FALSE(has(f.box, wb::WidgetState::Hovered));
    CHECK_FALSE(has(f.hand, wb::WidgetState::Hovered));
    CHECK(f.plat.cursor == Cursor::Arrow);
    // The rest of the gesture is ignored; its release re-hovers, so the hover and its cursor
    // catch up with where it ended (no Move needed).
    f.ptr(A::Move, {250, 30});
    CHECK(f.plat.cursor == Cursor::Arrow);
    f.ptr(A::Up, {250, 30});
    CHECK(has(f.hand, wb::WidgetState::Hovered));
    CHECK(f.plat.cursor == Cursor::Hand);
}

TEST_CASE("a capture dropped by pushModal hands the cursor back and its release re-hovers") {
    CursorFixture f;
    f.ptr(A::Move, {50, 30});
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {250, 30});
    REQUIRE(f.plat.cursor == Cursor::ResizeH);
    f.win.pushModal(f.hand);  // the box is outside the modal region: its capture drops
    CHECK_FALSE(has(f.box, wb::WidgetState::Pressed));
    CHECK(f.plat.cursor == Cursor::Arrow);  // nothing hovered
    f.ptr(A::Up, {250, 30});
    CHECK(has(f.hand, wb::WidgetState::Hovered));
    CHECK(f.plat.cursor == Cursor::Hand);
    f.win.popModal(f.hand);
}

namespace {
// Shows Cursor::Move; takes over its child's capture (capturePointer) at the first Move.
struct TakeOver : wb::Canvas {
    bool took = false;
    Cursor cursor() const override { return Cursor::Move; }
    bool handleEvent(const wb::Event& e) override {
        auto* p = std::get_if<wb::PointerEvent>(&e);
        if (p && p->action == A::Move && !took) took = capturePointer(*p);
        return p != nullptr;
    }
};
}  // namespace

TEST_CASE("a capture taken over by an ancestor gives it the cursor") {
    CursorFixture f;
    auto& parent = place(f.canvas.add<TakeOver>(), 10, 100, 190, 190);
    auto& child = place(parent.add<CursorBox>(), 10, 10, 70, 50);
    f.ctx.update(0);
    const wb::Vec2 c = child.bounds().center();
    REQUIRE(parent.bounds().contains(c));
    f.ptr(A::Move, c);
    f.ptr(A::Down, c);
    REQUIRE(has(child, wb::WidgetState::Pressed));
    REQUIRE(f.plat.cursor == Cursor::ResizeH);
    const wb::Vec2 inParent{parent.bounds().x + parent.bounds().w - 5, parent.bounds().y + parent.bounds().h - 5};
    REQUIRE_FALSE(child.bounds().contains(inParent));
    f.ptr(A::Move, inParent);  // over the parent only: it takes the capture
    REQUIRE(parent.took);
    CHECK(has(parent, wb::WidgetState::Pressed));
    CHECK(f.plat.cursor == Cursor::Move);
    f.ptr(A::Move, {250, 30});  // outside it: still its cursor
    CHECK(f.plat.cursor == Cursor::Move);
    f.ptr(A::Up, {250, 30});
    CHECK(f.plat.cursor == Cursor::Hand);
}

TEST_CASE("a drag session's cursor still wins over the capturer's") {
    CursorFixture f;
    f.box.setDragSource([](wb::DragData& d, wb::DragOptions&) {
        d.setText("text/plain", "x");
        return true;
    });
    f.ptr(A::Move, {50, 30});
    f.ptr(A::Down, {50, 30});
    REQUIRE(f.plat.cursor == Cursor::ResizeH);
    f.ptr(A::Move, {70, 30});  // past the drag threshold: the drag starts
    REQUIRE(f.ctx.dragActive());
    CHECK(f.plat.cursor == Cursor::NotAllowed);  // over no target
    f.box.cur = Cursor::ResizeV;
    f.box.refresh();
    CHECK(f.plat.cursor == Cursor::NotAllowed);
    f.ptr(A::Move, {250, 30});
    CHECK(f.plat.cursor == Cursor::NotAllowed);
    f.ptr(A::Up, {250, 30});
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.plat.cursor == Cursor::Hand);
}

TEST_CASE("a pointer capture owns the cursor across windows") {
    // One mouse per Context: a press captured in window 1 owns the cursor while a platform that
    // does not capture the pointer reports it over window 2.
    CursorFixture f;
    wb::Window& win2 = f.ctx.createWindow({.size{400, 200}});
    auto& canvas2 = win2.root().add<wb::Canvas>();
    auto& hand2 = place(canvas2.add<CursorBox>(), 200, 10, 300, 60);
    hand2.cur = Cursor::Hand;
    f.ctx.update(0);
    f.ptr(A::Move, {50, 30});
    f.ptr(A::Down, {50, 30});
    REQUIRE(f.plat.cursor == Cursor::ResizeH);
    pointer(f.ctx, win2, A::Move, {250, 30});
    CHECK(f.plat.cursor == Cursor::ResizeH);  // window 2's hover does not set it
    hand2.refresh();  // nor does its refreshCursor
    CHECK(f.plat.cursor == Cursor::ResizeH);
    f.box.cur = Cursor::ResizeV;
    f.box.refresh();  // the capturer still sets it from window 1
    CHECK(f.plat.cursor == Cursor::ResizeV);
    f.ptr(A::Up, {50, 30});  // the capture ends: window 1's hover (the box)
    CHECK(f.plat.cursor == Cursor::ResizeV);
    pointer(f.ctx, win2, A::Move, {251, 30});
    CHECK(f.plat.cursor == Cursor::Hand);
}
