#include <doctest/doctest.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/transform.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

// Input follows what is drawn: hit-testing through render transforms, events in each widget's
// own frame, and popups, menus, drop targets and the IME rect at the drawn place.
// MonoTestFont at size 14: every code point advances 8.4 and a line is 16.8 high.

using doctest::Approx;
using wb::PointerAction;
using wb::PointerType;

namespace {

constexpr float kCell = 8.4f;

// Places w on a Canvas at r (anchors 0, offsets as the rect).
void place(wb::Widget& w, wb::Rect r) { w.layout().offsets = {r.x, r.y, r.x + r.w, r.y + r.h}; }

void ptr(wb::Context& c, wb::Window& w, PointerAction a, wb::Vec2 p, int button = 0) {
    c.queueEvent(w.id(), wb::PointerEvent{a, PointerType::Mouse, p, button});
    c.update(0);
}

void click(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    ptr(c, w, PointerAction::Down, p);
    ptr(c, w, PointerAction::Up, p);
}

float bottom(wb::Rect r) { return r.y + r.h; }

// A hit-test visible Canvas that records the position of every pointer event it handles.
struct Probe : wb::Canvas {
    std::vector<wb::Vec2> pos;
    std::vector<PointerAction> acts;
    bool consume = false;
    int clicks = 0, dropped = 0;
    Probe() { setHitTestVisible(true); }
    bool handleEvent(const wb::Event& e) override {
        if (const auto* p = std::get_if<wb::PointerEvent>(&e)) {
            pos.push_back(p->pos);
            acts.push_back(p->action);
            return consume;
        }
        return false;
    }
    void activate() override { ++clicks; }
    void captureDropped(PointerType, std::uint64_t) override { ++dropped; }
};

// The transformed widgets of w's subtree (w included).
int transformedIn(const wb::Widget& w) {
    int n = w.renderTransform().isIdentity() ? 0 : 1;
    for (const auto& c : w.children()) n += transformedIn(*c);
    return n;
}

int widgetsIn(const wb::Widget& w) {
    int n = 1;
    for (const auto& c : w.children()) n += widgetsIn(*c);
    return n;
}

}  // namespace

TEST_CASE("a click lands where a translated button is drawn") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& b = canvas.add<wb::Button>("go");
    place(b, {0, 0, 80, 30});
    int clicks = 0;
    b.onClick([&] { ++clicks; });
    b.setRenderTransform({.translate = {200, 0}});
    ctx.update(0);
    click(ctx, win, {40, 15});
    CHECK(clicks == 0);
    click(ctx, win, {240, 15});
    CHECK(clicks == 1);
}

TEST_CASE("a scaled button is hit in its scaled area") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& b = canvas.add<wb::Button>("go");
    place(b, {100, 100, 80, 30});
    int clicks = 0;
    b.onClick([&] { ++clicks; });
    ctx.update(0);
    // 10 units right of the layout bounds: outside before scaling.
    click(ctx, win, {190, 115});
    CHECK(clicks == 0);
    b.setRenderTransform({.scale = {2, 2}});  // about its centre: drawn x 60..220
    ctx.update(0);
    click(ctx, win, {190, 115});
    CHECK(clicks == 1);
}

TEST_CASE("a rotated button is hit by its rotated shape") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 400}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& b = canvas.add<wb::Button>("go");
    place(b, {150, 190, 100, 20});  // centred at (200, 200)
    int clicks = 0;
    b.onClick([&] { ++clicks; });
    b.setRenderTransform({.rotate = 90});
    ctx.update(0);
    click(ctx, win, {240, 200});  // on the layout bounds, off the drawn shape
    CHECK(clicks == 0);
    click(ctx, win, {200, 240});  // on the drawn shape
    CHECK(clicks == 1);
}

TEST_CASE("handlers receive positions in their own frame") {
    SUBCASE("a translated child and its untransformed parent") {
        wb::Context ctx;
        auto& win = ctx.createWindow({.size{400, 200}});
        auto& canvas = win.root().add<wb::Canvas>();
        auto& parent = canvas.add<Probe>();
        place(parent, {0, 0, 400, 100});
        auto& child = parent.add<Probe>();
        place(child, {0, 0, 80, 30});
        child.setRenderTransform({.translate = {200, 0}});
        ctx.update(0);
        ptr(ctx, win, PointerAction::Down, {240, 15});
        REQUIRE(child.pos.size() == 1);
        CHECK(child.pos[0] == wb::Vec2{40, 15});
        REQUIRE(parent.pos.size() == 1);
        CHECK(parent.pos[0] == wb::Vec2{240, 15});
    }
    SUBCASE("a Slider inside a parent scaled 2 about its top-left") {
        wb::Context ctx;
        auto& win = ctx.createWindow({.size{600, 400}});
        auto& col = win.root().add<wb::Column>();
        auto& s = col.add<wb::Slider>(0, 100, 0);
        s.layout().preferred.w = 216;  // thumb centres span 8..208
        s.layout().crossAlign = wb::Align::Start;
        col.setRenderTransform({.scale = {2, 2}, .origin = {0, 0}});
        ctx.update(0);
        REQUIRE(s.bounds().x == Approx(0));
        const float y = 2 * (s.bounds().y + 10);
        ptr(ctx, win, PointerAction::Down, {2 * 108, y});
        CHECK(s.value() == Approx(50));
        ptr(ctx, win, PointerAction::Move, {2 * 208, y});
        CHECK(s.value() == Approx(100));
        ptr(ctx, win, PointerAction::Move, {2 * 58, y});
        CHECK(s.value() == Approx(25));
        ptr(ctx, win, PointerAction::Up, {2 * 58, y});
    }
}

TEST_CASE("a scale of zero is never hit and drops its capture") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& p = canvas.add<Probe>();
    place(p, {0, 0, 80, 30});
    p.consume = true;
    ctx.update(0);
    ptr(ctx, win, PointerAction::Down, {40, 15});
    REQUIRE(p.acts.size() == 1);
    p.setRenderTransform({.scale = {0, 0}});
    ctx.update(0);
    ptr(ctx, win, PointerAction::Move, {41, 15});
    CHECK(p.dropped == 1);
    ptr(ctx, win, PointerAction::Up, {41, 15});
    CHECK(p.clicks == 0);
    CHECK(p.acts.size() == 1);  // nothing delivered after the Down
    CHECK((p.state() & wb::WidgetState::Pressed) == 0);
    // Never hit: a new press at its place reaches nothing.
    ptr(ctx, win, PointerAction::Down, {40, 15});
    ptr(ctx, win, PointerAction::Up, {40, 15});
    CHECK(p.acts.size() == 1);
    CHECK_FALSE(p.visibleAt({40, 15}));
}

TEST_CASE("a release inside the drawn area counts as inside") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& b = canvas.add<wb::Button>("go");
    place(b, {0, 0, 80, 30});
    int clicks = 0;
    b.onClick([&] { ++clicks; });
    b.setRenderTransform({.translate = {200, 0}});
    ctx.update(0);
    CHECK(b.visibleAt({240, 15}));
    CHECK_FALSE(b.visibleAt({40, 15}));
    ptr(ctx, win, PointerAction::Down, {240, 15});
    ptr(ctx, win, PointerAction::Up, {270, 20});  // moved, still on the drawn button
    CHECK(clicks == 1);
    ptr(ctx, win, PointerAction::Down, {240, 15});
    ptr(ctx, win, PointerAction::Up, {40, 15});  // released over its layout bounds: outside
    CHECK(clicks == 1);
}

TEST_CASE("the hover follows a moving transform after the next update") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& b = canvas.add<wb::Button>("go");
    place(b, {0, 0, 100, 20});
    ctx.update(0);
    ptr(ctx, win, PointerAction::Move, {150, 10});
    CHECK((b.state() & wb::WidgetState::Hovered) == 0);
    b.setRenderTransform({.translate = {100, 0}});
    ctx.update(0);
    CHECK((b.state() & wb::WidgetState::Hovered) != 0);
    b.setRenderTransform({});
    ctx.update(0);
    CHECK((b.state() & wb::WidgetState::Hovered) == 0);
}

TEST_CASE("a context click on a transformed widget opens at the pointer") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{600, 400}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& p = canvas.add<Probe>();
    place(p, {0, 0, 80, 30});
    auto& menu = win.overlay().add<wb::Menu>();
    menu.addAction("one", [] {});
    p.setContextMenu(&menu);
    p.setRenderTransform({.translate = {200, 50}, .scale = {1.5f, 1.5f}});
    ctx.update(0);
    const wb::Vec2 at = p.mapToWindow({30, 10});
    ptr(ctx, win, PointerAction::Down, at, 2);
    REQUIRE(menu.isOpen());
    CHECK(menu.bounds().x == Approx(at.x));
    CHECK(menu.bounds().y == Approx(at.y));
}

TEST_CASE("a dropdown on a translated panel opens below the drawn anchor") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{600, 400}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& panel = canvas.add<wb::Column>();
    place(panel, {0, 0, 200, 100});
    auto& dd = panel.add<wb::Dropdown>(std::vector<std::string>{"alpha", "beta", "gamma"});
    panel.setRenderTransform({.translate = {150, 60}});
    ctx.update(0);
    const wb::Rect drawn = dd.mapRectToWindow(dd.bounds());
    REQUIRE(drawn.x == Approx(dd.bounds().x + 150));
    click(ctx, win, drawn.center());
    REQUIRE(dd.isOpen());
    wb::Popup* list = nullptr;
    for (auto& c : win.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->isOpen()) list = p;
    REQUIRE(list != nullptr);
    CHECK(list->bounds().y == Approx(bottom(drawn) + list->gap()));
    CHECK(list->bounds().x == Approx(drawn.x));
}

TEST_CASE("wheel events reach the ScrollArea under the drawn position") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{600, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& sa = canvas.add<wb::ScrollArea>();
    place(sa, {0, 0, 200, 100});
    for (int i = 0; i < 10; ++i) sa.add<wb::Button>("b" + std::to_string(i)).layout().preferred.h = 40;
    sa.setRenderTransform({.translate = {250, 0}});
    ctx.update(0);
    ctx.queueEvent(win.id(), wb::ScrollEvent{{100, 50}, {0, -1}});
    ctx.update(0);
    CHECK(sa.scrollOffset().y == 0);
    ctx.queueEvent(win.id(), wb::ScrollEvent{{350, 50}, {0, -1}});
    ctx.update(0);
    CHECK(sa.scrollOffset().y > 0);
}

TEST_CASE("drop targets get positions in their own frame") {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    ctx.setPlatform(&plat);
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& a = canvas.add<wb::Panel>();
    place(a, {10, 10, 100, 50});
    auto& b = canvas.add<wb::Panel>();
    place(b, {200, 10, 100, 50});
    a.setDragSource([](wb::DragData& d, wb::DragOptions&) {
        d.setText(std::string(wb::kTextFormat), "hello");
        return true;
    });
    std::vector<wb::Vec2> overs, drops;
    b.setDropHandler({.over = [&](const wb::DragEvent& e) {
                          overs.push_back(e.pos);
                          return wb::DropAction::Copy;
                      },
                      .drop = [&](const wb::DragEvent& e, wb::DropAction) {
                          drops.push_back(e.pos);
                          return true;
                      }});
    b.setRenderTransform({.translate = {0, 100}});  // drawn at y 110..160
    ctx.update(0);
    ptr(ctx, win, PointerAction::Down, {50, 30});
    ptr(ctx, win, PointerAction::Move, {60, 30});
    ptr(ctx, win, PointerAction::Move, {250, 30});  // over b's layout bounds: nothing there
    CHECK(overs.empty());
    ptr(ctx, win, PointerAction::Move, {250, 130});
    REQUIRE_FALSE(overs.empty());
    CHECK(overs.back() == wb::Vec2{250, 30});
    ptr(ctx, win, PointerAction::Up, {250, 130});
    REQUIRE(drops.size() == 1);
    CHECK(drops[0] == wb::Vec2{250, 30});
    ctx.setPlatform(nullptr);
}

TEST_CASE("the caret and the IME rect follow a scaled text field") {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    ctx.setPlatform(&platform);
    auto& win = ctx.createWindow({.size{800, 400}});
    auto& col = win.root().add<wb::Column>();
    auto& tf = col.add<wb::TextField>();
    tf.setText("hello world");
    tf.layout().crossAlign = wb::Align::Start;
    col.setRenderTransform({.scale = {2, 2}, .origin = {0, 0}});
    ctx.update(0);
    REQUIRE(tf.bounds().x == Approx(0));
    REQUIRE(tf.style().padding.left == Approx(8));
    const float x = 2 * (8 + 3 * kCell);
    const float y = 2 * tf.bounds().center().y;
    click(ctx, win, {x, y});
    REQUIRE(tf.hasFocus());
    CHECK(tf.caret() == 3);
    ctx.update(0);
    REQUIRE_FALSE(platform.textAreas.empty());
    const std::optional<wb::TextInputArea> area = tf.textInputArea();
    REQUIRE(area.has_value());
    const wb::Rect mapped = tf.mapRectToWindow(area->rect);
    const wb::Rect sent = platform.textAreas.back().rect;
    CHECK(sent.x == Approx(mapped.x));
    CHECK(sent.y == Approx(mapped.y));
    CHECK(sent.w == Approx(mapped.w));
    CHECK(sent.h == Approx(mapped.h));
    CHECK(sent.w == Approx(2 * area->rect.w));
    CHECK(platform.textAreas.back().cursor == Approx(2 * area->cursorX));
    ctx.setPlatform(nullptr);
}

TEST_CASE("a TextEdit popup in a parent scaled 2 opens at the drawn caret") {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    ctx.setPlatform(&platform);
    auto& win = ctx.createWindow({.size{800, 600}});
    auto& col = win.root().add<wb::Column>();
    auto& te = col.add<wb::TextEdit>();
    te.setText("line 0\nline 1\nline 2");
    te.layout().stretch = 1;
    col.setRenderTransform({.scale = {2, 2}, .origin = {0, 0}});
    ctx.update(0);
    REQUIRE(col.bounds().x == 0);
    REQUIRE(col.bounds().y == 0);
    auto& popup = win.overlay().add<wb::Popup>();
    popup.add<wb::Widget>().layout().preferred = wb::Size{60, 40};
    const wb::TextPosition at{1, 4};
    const std::optional<wb::Rect> r = te.rectAt(at);
    REQUIRE(r.has_value());
    REQUIRE(te.openPopupAt(popup, at, wb::Placement::Below) == &popup);
    ctx.update(0);
    const wb::Rect mapped = te.mapRectToWindow(*r);
    CHECK(mapped.x == Approx(2 * r->x));
    CHECK(bottom(mapped) == Approx(2 * bottom(*r)));
    CHECK(popup.bounds().x == Approx(mapped.x));
    CHECK(popup.bounds().y == Approx(bottom(mapped) + popup.gap()));
    ctx.setPlatform(nullptr);
}

TEST_CASE("identity transforms leave routing bit-identical") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& parent = canvas.add<Probe>();
    place(parent, {3.25f, 1.5f, 300, 150});
    auto& p = parent.add<Probe>();
    place(p, {10.125f, 7.75f, 100, 50});
    p.setRenderTransform({});
    parent.setRenderTransform({.origin = {0.25f, 0.75f}});  // identity: origin is ignored
    ctx.update(0);
    const wb::Vec2 at{51.3719f, 33.0917f};
    ptr(ctx, win, PointerAction::Down, at);
    ptr(ctx, win, PointerAction::Up, at);
    REQUIRE(p.pos.size() == 2);
    CHECK(p.pos[0].x == at.x);
    CHECK(p.pos[0].y == at.y);
    REQUIRE(parent.pos.size() == 2);
    CHECK(parent.pos[1].x == at.x);
    CHECK(parent.pos[1].y == at.y);
}

TEST_CASE("a hit-test inverts each visited transformed widget once") {
    auto build = [](wb::Window& win, bool transforms) -> Probe& {
        auto& canvas = win.root().add<wb::Canvas>();
        // The target is the first child, so hit-testing visits every sibling before it.
        auto& target = canvas.add<Probe>();
        place(target, {0, 0, 50, 50});
        for (int i = 0; i < 197; ++i) {
            auto& s = canvas.add<Probe>();
            place(s, {60.f + static_cast<float>(i % 20) * 10, 60.f + static_cast<float>(i / 20) * 10, 8, 8});
            if (transforms && i % 4 == 0) s.setRenderTransform({.translate = {500, 0}, .scale = {1.5f, 1}});
        }
        return target;
    };
    for (const bool transforms : {true, false}) {
        CAPTURE(transforms);
        wb::Context ctx;
        auto& win = ctx.createWindow({.size{400, 300}});
        Probe& target = build(win, transforms);
        ctx.update(0);
        REQUIRE(widgetsIn(win.root()) == 200);  // the root, the canvas, 198 probes
        const int visited = transformedIn(win.root());
        CHECK(visited == (transforms ? 50 : 0));
        const std::uint64_t before = wb::test::transformInversions();
        ptr(ctx, win, PointerAction::Move, {20, 20});
        const std::uint64_t used = wb::test::transformInversions() - before;
        REQUIRE(target.pos.size() == 1);
        CHECK(used <= static_cast<std::uint64_t>(visited));
        if (transforms) CHECK(used == 50);
        else CHECK(used == 0);
    }
}

TEST_CASE("arrow and gamepad focus moves follow the drawn positions") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& row = win.root().add<wb::Row>();
    auto& a = row.add<wb::Button>("A");
    auto& b = row.add<wb::Button>("B");
    auto& c = row.add<wb::Button>("C");
    ctx.update(0);
    // B is drawn left of A (a carousel slot moved by a transform); C is scaled to nothing.
    b.setRenderTransform({.translate = {-(b.bounds().x - a.bounds().x) * 2, 0}});
    c.setRenderTransform({.scale = {0, 0}});
    ctx.update(0);
    a.focus();
    ctx.queueEvent(win.id(), wb::KeyEvent{.key = wb::Key::Right, .down = true});
    ctx.update(0);
    CHECK(win.focusedWidget() == &a);  // nothing drawn to its right can take focus
    ctx.queueEvent(win.id(), wb::GamepadEvent{wb::GamepadButton::DPadLeft, true});
    ctx.update(0);
    CHECK(win.focusedWidget() == &b);
}

TEST_CASE("scrollIntoView reveals a widget where it is drawn") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& sa = canvas.add<wb::ScrollArea>();
    place(sa, {0, 0, 200, 100});
    auto& col = sa.add<wb::Column>();
    std::vector<wb::Button*> buttons;
    for (int i = 0; i < 10; ++i) {
        buttons.push_back(&col.add<wb::Button>("b" + std::to_string(i)));
        buttons.back()->layout().preferred.h = 40;
    }
    ctx.update(0);
    // The first button is laid out in view but drawn 300 below (a slot moved by a transform).
    buttons[0]->setRenderTransform({.translate = {0, 300}});
    ctx.update(0);
    buttons[0]->scrollIntoView();
    ctx.update(0);
    CHECK(sa.scrollOffset().y > 200);
    const wb::Rect drawn = buttons[0]->mapRectToWindow(buttons[0]->bounds());
    CHECK(drawn.y >= 0);
    CHECK(drawn.y + drawn.h <= 100.5f);
}
