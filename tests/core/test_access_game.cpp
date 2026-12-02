#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/button_prompt.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/crosshair.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/minimap.hpp"
#include "widgetbox/screen_stack.hpp"
#include "widgetbox/touch_controls.hpp"
#include "widgetbox/transients.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/world_anchor.hpp"
#include "widgetbox/world_screen.hpp"

// Task 7 of Layer 4e: the game widgets, world UI (world anchors and world screens) and their
// accessible descriptions. Each action is compared with the input it stands for: the same
// signals, the same number of times.

namespace {

using wb::AccessAction;
using wb::AccessRole;

wb::AccessNodeId idOf(const wb::Widget& w) { return {w.serial(), 0}; }

// A window with a column and a recording bridge.
struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.title = "Main", .size{400, 300}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::test::RecordingAccessBridge bridge;

    ~Fixture() { ctx.setAccessibilityBridge(nullptr); }
    void frame(double dt = 0) {
        ctx.update(dt);
        ctx.render();
    }
    void activate() {
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        frame();
        frame();
        bridge.clear();
    }
    bool actOn(wb::AccessNodeId id, AccessAction a) {
        if (!ctx.requestAccessibilityAction(id, a)) return false;
        frame();
        frame();
        return true;
    }
    bool act(const wb::Widget& w, AccessAction a) { return actOn(idOf(w), a); }
    wb::AccessTree& tree() {
        REQUIRE(ctx.accessibilityTree() != nullptr);
        return *ctx.accessibilityTree();
    }
    const wb::AccessNode& node(const wb::Widget& w) {
        const wb::AccessNode* n = tree().node(idOf(w));
        REQUIRE(n != nullptr);
        return *n;
    }
    bool inTree(const wb::Widget& w) { return tree().node(idOf(w)) != nullptr; }
};

// A focusable widget that records the gamepad buttons it is offered.
struct PadRecorder : wb::Widget {
    std::vector<wb::GamepadEvent> buttons;
    bool focusable() const override { return true; }
    wb::Size measure(wb::Size) override { return {10, 10}; }
    bool handleEvent(const wb::Event& e) override {
        if (auto* g = std::get_if<wb::GamepadEvent>(&e)) buttons.push_back(*g);
        return false;
    }
};

}  // namespace

TEST_CASE("ValueBar exposes a progress bar with its range") {
    Fixture f;
    auto& bar = f.col.add<wb::ValueBar>();
    bar.setRange(0, 100).setValueImmediate(70);
    bar.setLabel("Health");
    f.activate();
    const wb::AccessNode& n = f.node(bar);
    CHECK(n.info.role == AccessRole::ProgressBar);
    CHECK(n.info.name == "Health");
    REQUIRE(n.info.range.has_value());
    CHECK(n.info.range->min == 0);
    CHECK(n.info.range->max == 100);
    CHECK(n.info.range->now == 70);
    CHECK(n.info.value == "70%");  // spoken by VoiceOver, which reads no range
    CHECK(n.info.actions.bits == 0);
    bar.setValue(40);
    f.frame(1.0);
    REQUIRE(f.node(bar).info.range.has_value());
    CHECK(f.node(bar).info.range->now == 40);
    CHECK(f.node(bar).info.value == "40%");
    bar.setRange(-10, 10).setValueImmediate(5);
    f.frame(1.0);
    CHECK(f.node(bar).info.value == "75%");
    CHECK(f.bridge.count(wb::AccessEvent::Kind::ValueChanged, idOf(bar)) >= 1);
}

TEST_CASE("Counter exposes its displayed text as its value") {
    Fixture f;
    auto& score = f.col.add<wb::Counter>(1200);
    score.setPrefix("Score ").setGrouping(true).setSeconds(0);
    score.setLabel("Score");
    f.activate();
    const wb::AccessNode& n = f.node(score);
    CHECK(n.info.role == AccessRole::Text);
    CHECK(n.info.name == "Score");
    CHECK(n.info.value == std::string(score.displayedText()));
    CHECK(n.info.value == "Score 1,200");
    score.setValue(1500);
    f.frame(1.0);
    CHECK(f.node(score).info.value == "Score 1,500");
}

TEST_CASE("Crosshair is hidden from screen readers by default") {
    Fixture f;
    auto& cross = f.col.add<wb::Crosshair>();
    CHECK(cross.accessibilityHidden());
    cross.setAccessibleName("Aim");
    f.activate();
    CHECK_FALSE(f.inTree(cross));
    cross.setAccessibilityHidden(false);  // the app may show it
    f.frame();
    CHECK(f.inTree(cross));
}

TEST_CASE("Minimap is an image named Map with its heading as value") {
    Fixture f;
    auto& map = f.col.add<wb::Minimap>();
    map.setView({0, 0}, 90);
    f.activate();
    const wb::AccessNode& n = f.node(map);
    CHECK(n.info.role == AccessRole::Image);
    CHECK(n.info.name == "Map");
    CHECK(n.info.value == "heading 90 degrees");
    map.setView({0, 0}, -90.4f);
    map.setLabel("Radar");
    f.frame(1.0);
    CHECK(f.node(map).info.name == "Radar");
    CHECK(f.node(map).info.value == "heading 270 degrees");
    map.setView({0, 0}, 359.7f);
    f.frame(1.0);
    CHECK(f.node(map).info.value == "heading 0 degrees");
}

TEST_CASE("Compass is text named Compass with its heading as value") {
    Fixture f;
    auto& compass = f.col.add<wb::Compass>();
    compass.setHeading(45);
    f.activate();
    const wb::AccessNode& n = f.node(compass);
    CHECK(n.info.role == AccessRole::Text);
    CHECK(n.info.name == "Compass");
    CHECK(n.info.value == "heading 45 degrees");
    compass.setHeading(181.6f);
    f.frame(1.0);
    CHECK(f.node(compass).info.value == "heading 182 degrees");
}

TEST_CASE("ButtonPrompt is an image named by its accessibleName") {
    Fixture f;
    auto& jump = f.col.add<wb::ButtonPrompt>(wb::GamepadButton::A, "Jump");
    auto& bare = f.col.add<wb::ButtonPrompt>(wb::GamepadButton::B);
    bare.setFamily(wb::InputFamily::Xbox);
    f.activate();
    CHECK(f.node(jump).info.role == AccessRole::Image);
    CHECK(f.node(jump).info.name == "Jump");
    CHECK(f.node(jump).info.name == jump.accessibleName());
    REQUIRE_FALSE(bare.accessibleName().empty());
    CHECK(f.node(bare).info.name == bare.accessibleName());
    // Nothing shown: no name, so no node.
    bare.setButton(std::nullopt);
    f.frame();
    CHECK(bare.accessibleName().empty());
    CHECK_FALSE(f.inTree(bare));
}

TEST_CASE("TouchButton Activate emits pressed then released as a tap does") {
    Fixture f;
    auto& b = f.col.add<wb::TouchButton>("Fire");
    b.layout().preferred = wb::Size{80, 40};
    std::vector<std::string> seq;
    b.pressed.connect([&] { seq.push_back("pressed"); });
    b.released.connect([&] { seq.push_back("released"); });
    int held = 0;
    b.held.connect([&] { ++held; });
    f.activate();
    const wb::AccessNode& n = f.node(b);
    CHECK(n.info.role == AccessRole::Button);
    CHECK(n.info.name == "Fire");
    CHECK(n.info.actions.has(AccessAction::Activate));
    // A tap by hand.
    const wb::Vec2 at = b.bounds().center();
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{.action = wb::PointerAction::Down, .type = wb::PointerType::Touch,
                                                  .pos = at, .pointerId = 7});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{.action = wb::PointerAction::Up, .type = wb::PointerType::Touch,
                                                  .pos = at, .pointerId = 7});
    f.frame();
    f.frame();
    const std::vector<std::string> byHand = seq;
    REQUIRE(byHand == std::vector<std::string>{"pressed", "released"});
    seq.clear();
    CHECK(f.act(b, AccessAction::Activate));
    CHECK(seq == byHand);
    CHECK_FALSE(b.down());
    CHECK(held == 0);
    // Disabled: no Activate, and a request is refused.
    seq.clear();
    b.setEnabled(false);
    f.frame();
    CHECK_FALSE(f.node(b).info.actions.has(AccessAction::Activate));
    CHECK_FALSE(f.act(b, AccessAction::Activate));
    CHECK(seq.empty());
}

TEST_CASE("TouchButton Activate queues the gamepad button as a tap does") {
    Fixture f;
    auto& b = f.col.add<wb::TouchButton>("A");
    b.layout().preferred = wb::Size{80, 40};
    b.setGamepadButton(wb::GamepadButton::A);
    auto& rec = f.col.add<PadRecorder>();
    rec.layout().preferred = wb::Size{10, 10};
    f.frame();
    rec.focus();
    f.activate();
    auto pads = [&] { return static_cast<int>(rec.buttons.size()); };
    const wb::Vec2 at = b.bounds().center();
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{.action = wb::PointerAction::Down, .type = wb::PointerType::Touch,
                                                  .pos = at, .pointerId = 3});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{.action = wb::PointerAction::Up, .type = wb::PointerType::Touch,
                                                  .pos = at, .pointerId = 3});
    f.frame();
    f.frame();
    const int byHand = pads();
    CHECK(byHand == 2);
    CHECK(rec.buttons[0].down);
    CHECK_FALSE(rec.buttons[1].down);
    CHECK(f.act(b, AccessAction::Activate));
    REQUIRE(pads() == 2 * byHand);
    CHECK(rec.buttons[2].down);
    CHECK_FALSE(rec.buttons[3].down);
    CHECK(rec.buttons[2].gamepadId == wb::kVirtualGamepadId);
}

TEST_CASE("VirtualStick is a group named Movement stick with no actions") {
    Fixture f;
    auto& stick = f.col.add<wb::VirtualStick>();
    f.activate();
    const wb::AccessNode& n = f.node(stick);
    CHECK(n.info.role == AccessRole::Group);
    CHECK(n.info.name == "Movement stick");
    CHECK(n.info.actions.bits == 0);
    stick.setLabel("Move");
    f.frame();
    CHECK(f.node(stick).info.name == "Move");
}

TEST_CASE("ScreenStack is a group and Dismiss pops as back does") {
    Fixture f;
    auto& stack = f.col.add<wb::ScreenStack>();
    stack.layout().preferred = wb::Size{200, 100};
    stack.push<wb::Button>("Title");
    f.activate();
    CHECK(f.node(stack).info.role == AccessRole::Group);
    CHECK_FALSE(f.node(stack).info.actions.has(AccessAction::Dismiss));
    CHECK_FALSE(f.node(stack).info.actions.has(AccessAction::Activate));
    CHECK_FALSE(f.act(stack, AccessAction::Dismiss));
    int popped = 0;
    stack.popped.connect([&](wb::Widget&) { ++popped; });
    // Back by hand.
    stack.push<wb::Button>("Options");
    f.frame();
    REQUIRE(stack.depth() == 2);
    CHECK(f.node(stack).info.actions.has(AccessAction::Dismiss));
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Escape, true, false, {}});
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Escape, false, false, {}});
    f.frame();
    f.frame();
    CHECK(popped == 1);
    CHECK(stack.depth() == 1);
    // The action.
    stack.push<wb::Button>("Options");
    f.frame();
    CHECK(f.act(stack, AccessAction::Dismiss));
    CHECK(popped == 2);
    CHECK(stack.depth() == 1);
    CHECK_FALSE(f.node(stack).info.actions.has(AccessAction::Dismiss));
    // Without backPops, back does not pop, nor does Dismiss.
    stack.push<wb::Button>("Options");
    stack.setBackPops(false);
    f.frame();
    CHECK_FALSE(f.node(stack).info.actions.has(AccessAction::Dismiss));
}

TEST_CASE("decorative transients are absent") {
    Fixture f;
    auto& layer = f.col.add<wb::TransientLayer>();
    layer.layout().preferred = wb::Size{200, 100};
    CHECK(layer.accessibilityHidden());
    layer.setAccessibleName("Damage");
    f.activate();
    CHECK(layer.spawnNumber(wb::Vec2{20, 20}, 42));
    CHECK(layer.spawnText(wb::Vec2{40, 20}, "Critical"));
    f.frame(0.016);
    CHECK_FALSE(f.inTree(layer));
    const std::string dump = f.tree().dump(f.win.id());
    CHECK(dump.find("Damage") == std::string::npos);
    CHECK(dump.find("Critical") == std::string::npos);
}

TEST_CASE("world anchor widgets keep their mapped rects") {
    Fixture f;
    auto& layer = f.win.root().add<wb::WorldAnchorLayer>();
    layer.layout().preferred = wb::Size{400, 300};
    layer.setProjector([](wb::Vec3 p) { return std::optional<wb::Projection>(wb::Projection{{p.x, p.y}, false, 5}); });
    auto& plate = layer.addAnchored<wb::Label>(wb::WorldAnchor{.position{0.5f, 0.5f, 0}}, "Enemy");
    f.frame();
    layer.reproject();
    f.frame();
    f.activate();
    const wb::AccessNode& n = f.node(plate);
    CHECK(n.info.name == "Enemy");
    CHECK(n.rect == plate.mapRectToWindow(plate.bounds()));
    CHECK_FALSE(n.rect.empty());
}

TEST_CASE("a world screen with a projection hangs under its host with projected rects") {
    Fixture f;
    wb::WorldScreen screen(f.ctx, {.size{200, 100}, .title = "Terminal"});
    auto& ok = screen.content().add<wb::Button>("OK");
    ok.layout().offsets = {20, 20, 100, 50};
    auto& off = screen.content().add<wb::Button>("Off");
    off.layout().offsets = {120, 60, 180, 90};
    int clicks = 0;
    ok.clicked.connect([&] { ++clicks; });
    // The host draws the screen's quad at (100, 50), half size; a rect whose x is past 110 is
    // off screen.
    screen.setAccessibilityProjection(f.win.id(), [](wb::Rect r) -> std::optional<wb::Rect> {
        if (r.x > 110) return std::nullopt;
        return wb::Rect{100 + r.x * 0.5f, 50 + r.y * 0.5f, r.w * 0.5f, r.h * 0.5f};
    });
    f.activate();
    wb::AccessTree& t = f.tree();
    // No root of its own.
    CHECK(t.root(screen.window().id()) == nullptr);
    for (const wb::WindowId w : t.windows()) CHECK(w != screen.window().id());
    const wb::AccessNode* host = t.root(f.win.id());
    REQUIRE(host != nullptr);
    const wb::AccessNodeId sroot = idOf(screen.window().root());
    const wb::AccessNode* sn = t.node(sroot);
    REQUIRE(sn != nullptr);
    CHECK(sn->parent == host->id);
    CHECK(sn->window == f.win.id());
    CHECK(sn->info.name == "Terminal");
    CHECK(sn->rect == wb::Rect{100, 50, 100, 50});
    bool listed = false;
    for (const wb::AccessNodeId& c : host->children) listed = listed || c == sroot;
    CHECK(listed);
    // The button: projected, in the host window, under the screen's node.
    const wb::AccessNode& b = f.node(ok);
    CHECK(b.window == f.win.id());
    CHECK(b.parent == sroot);
    const wb::Rect ui = ok.mapRectToWindow(ok.bounds());
    CHECK(b.rect == wb::Rect{100 + ui.x * 0.5f, 50 + ui.y * 0.5f, ui.w * 0.5f, ui.h * 0.5f});
    CHECK(t.hitTest(f.win.id(), b.rect.center()) == idOf(ok));
    // Off screen: still navigable, with an empty rect.
    const wb::AccessNode& o = f.node(off);
    CHECK(o.rect.empty());
    CHECK(o.info.actions.has(AccessAction::Activate));
    // The dump of the host shows the screen's content.
    const std::string dump = t.dump(f.win.id());
    CHECK(dump.find("\"Terminal\"") != std::string::npos);
    CHECK(dump.find("Button \"OK\"") != std::string::npos);
    // Actions reach the screen's widgets.
    CHECK(f.act(ok, AccessAction::Activate));
    CHECK(clicks == 1);
    // Clearing the projection keeps the screen under the first OS window, with empty rects.
    screen.setAccessibilityProjection(f.win.id(), nullptr);
    f.frame();
    CHECK(f.node(ok).rect.empty());
    CHECK(f.tree().node(sroot)->parent == f.tree().root(f.win.id())->id);
}

// A projected world screen destroyed while a reader is active: its nodes leave the host's tree
// in the next flush, which reports the host root's children changed; nothing of it stays.
TEST_CASE("destroying a projected world screen removes its nodes from the host tree") {
    Fixture f;
    auto& here = f.col.add<wb::Button>("Here");
    auto screen = std::make_unique<wb::WorldScreen>(f.ctx, wb::WorldScreenDesc{.size{200, 100}, .title = "Terminal"});
    auto& ok = screen->content().add<wb::Button>("OK");
    ok.layout().offsets = {20, 20, 100, 50};
    screen->setAccessibilityProjection(f.win.id(), [](wb::Rect r) -> std::optional<wb::Rect> { return r; });
    f.activate();
    const wb::AccessNodeId okId = idOf(ok);
    const wb::AccessNodeId sroot = idOf(screen->window().root());
    const wb::WindowId sw = screen->window().id();
    REQUIRE(f.tree().node(okId) != nullptr);
    REQUIRE(f.tree().node(sroot) != nullptr);
    const wb::AccessNodeId hostRoot = f.tree().root(f.win.id())->id;
    screen.reset();
    f.frame();
    wb::AccessTree& t = f.tree();
    CHECK(t.node(okId) == nullptr);
    CHECK(t.node(sroot) == nullptr);
    CHECK(t.root(sw) == nullptr);
    CHECK(f.bridge.count(wb::AccessEvent::Kind::TreeChanged, hostRoot) >= 1);
    const wb::AccessNode* host = t.root(f.win.id());
    REQUIRE(host != nullptr);
    for (const wb::AccessNodeId& c : host->children) {
        CHECK(c != sroot);
        CHECK(t.node(c) != nullptr);
    }
    CHECK(t.dump(f.win.id()).find("Terminal") == std::string::npos);
    CHECK(t.dump(f.win.id()).find("\"OK\"") == std::string::npos);
    CHECK(t.node(idOf(here)) != nullptr);
    // An action asked of a node that went is refused.
    CHECK_FALSE(f.ctx.requestAccessibilityAction(okId, AccessAction::Activate));
    f.frame();
}

TEST_CASE("a world screen without one is still reachable") {
    Fixture f;
    wb::Window& second = f.ctx.createWindow({.title = "Second", .size{300, 200}});
    second.root().add<wb::Label>("Other");
    wb::WorldScreen screen(f.ctx, {.size{200, 100}, .title = "Cockpit"});
    auto& ok = screen.content().add<wb::Button>("Eject");
    ok.layout().offsets = {20, 20, 100, 50};
    f.activate();
    wb::AccessTree& t = f.tree();
    CHECK(t.root(screen.window().id()) == nullptr);
    CHECK(t.windows().size() == 2);
    const wb::AccessNode& b = f.node(ok);
    CHECK(b.window == f.win.id());  // the first OS window
    CHECK(b.rect.empty());
    const wb::AccessNode* sn = t.node(idOf(screen.window().root()));
    REQUIRE(sn != nullptr);
    CHECK(sn->parent == t.root(f.win.id())->id);
    CHECK(sn->rect.empty());
    CHECK(b.info.actions.has(AccessAction::Activate));
    // A projection to a window that is not an OS window falls back the same way.
    screen.setAccessibilityProjection(screen.window().id(), [](wb::Rect r) -> std::optional<wb::Rect> { return r; });
    f.frame();
    CHECK(f.node(ok).window == f.win.id());
    CHECK(f.node(ok).rect.empty());
    // A projection to the second window moves it there.
    screen.setAccessibilityProjection(second.id(), [](wb::Rect r) -> std::optional<wb::Rect> { return r; });
    f.frame();
    CHECK(f.node(ok).window == second.id());
    CHECK(f.node(ok).rect == ok.mapRectToWindow(ok.bounds()));
    CHECK(f.tree().node(idOf(screen.window().root()))->parent == f.tree().root(second.id())->id);
    CHECK(f.tree().dump(f.win.id()).find("Eject") == std::string::npos);
}

TEST_CASE("a world screen alone keeps a root of its own") {
    wb::Context ctx;
    wb::test::RecordingAccessBridge bridge;
    wb::WorldScreen screen(ctx, {.size{200, 100}, .title = "Solo"});
    auto& ok = screen.content().add<wb::Button>("OK");
    ok.layout().offsets = {20, 20, 100, 50};
    ctx.setAccessibilityBridge(&bridge);
    ctx.setScreenReaderActive(true);
    ctx.update(0);
    ctx.update(0);
    REQUIRE(ctx.accessibilityTree() != nullptr);
    CHECK(ctx.accessibilityTree()->root(screen.window().id()) != nullptr);
    const wb::AccessNode* n = ctx.accessibilityTree()->node(idOf(ok));
    REQUIRE(n != nullptr);
    CHECK(n->rect == ok.mapRectToWindow(ok.bounds()));
    ctx.setAccessibilityBridge(nullptr);
}

TEST_CASE("a focused world screen holds the tree's focus") {
    Fixture f;
    auto& here = f.col.add<wb::Button>("Here");
    wb::WorldScreen screen(f.ctx, {.size{200, 100}});
    auto& ok = screen.content().add<wb::Button>("OK");
    ok.layout().offsets = {20, 20, 100, 50};
    screen.setAccessibilityProjection(f.win.id(), [](wb::Rect r) -> std::optional<wb::Rect> { return r; });
    here.focus();
    f.activate();
    CHECK(f.tree().focus() == idOf(here));
    screen.enterFocus();
    f.frame();
    CHECK(f.tree().focus() == idOf(ok));
    screen.leaveFocus();
    f.frame();
    CHECK(f.tree().focus() == idOf(here));
}

namespace {

// A widget whose description throws once while armed.
struct ThrowingDescribe : wb::Widget {
    mutable bool armed = false;
    wb::Size measure(wb::Size) override { return {30, 10}; }

protected:
    void describeAccessibility(wb::AccessInfo& out) const override {
        if (armed) {
            armed = false;
            throw std::runtime_error("describe");
        }
        Widget::describeAccessibility(out);
        out.role = AccessRole::Status;
        out.name = "Thrower";
    }
};

}  // namespace

TEST_CASE("a projection that throws defers its error and leaves the tree consistent") {
    Fixture f;
    wb::WorldScreen screen(f.ctx, {.size{200, 100}, .title = "Terminal"});
    auto& ok = screen.content().add<wb::Button>("OK");
    ok.layout().offsets = {20, 20, 100, 50};
    auto& gone = screen.content().add<wb::Button>("Gone");
    gone.layout().offsets = {120, 20, 180, 50};
    int clicks = 0;
    ok.clicked.connect([&] { ++clicks; });
    bool armed = false;
    screen.setAccessibilityProjection(f.win.id(), [&armed](wb::Rect r) -> std::optional<wb::Rect> {
        if (armed) {
            armed = false;
            throw std::runtime_error("projection");
        }
        return wb::Rect{r.x + 10, r.y + 10, r.w, r.h};
    });
    f.activate();
    const wb::AccessNodeId goneId = idOf(gone);
    REQUIRE(f.inTree(gone));
    // The throw: the flush completes (the error is deferred), the tree stays whole.
    armed = true;
    screen.content().notifyAccessibilityChanged();
    CHECK_NOTHROW(f.ctx.update(0));
    REQUIRE(f.tree().root(f.win.id()) != nullptr);
    CHECK(f.tree().node(idOf(screen.window().root())) != nullptr);
    CHECK(f.tree().node(idOf(screen.window().root()))->rect.empty());  // the node that threw
    CHECK(f.inTree(ok));
    // The next update rethrows it.
    CHECK_THROWS_WITH_AS(f.ctx.update(0), "projection", std::runtime_error);
    CHECK_NOTHROW(f.ctx.update(0));
    // A widget gone since: its id is rejected; the live button still acts.
    gone.remove(wb::Transition::Immediate);
    f.frame();
    CHECK_FALSE(f.ctx.requestAccessibilityAction(goneId, AccessAction::Activate));
    CHECK(f.act(ok, AccessAction::Activate));
    CHECK(clicks == 1);
    // Rebuilt correctly afterwards: projected rects again.
    screen.content().notifyAccessibilityChanged();
    f.frame();
    const wb::Rect ui = ok.mapRectToWindow(ok.bounds());
    CHECK(f.node(ok).rect == wb::Rect{ui.x + 10, ui.y + 10, ui.w, ui.h});
}

TEST_CASE("a describe that throws leaves the tree consistent") {
    Fixture f;
    auto& ok = f.col.add<wb::Button>("OK");
    auto& gone = f.col.add<wb::Button>("Gone");
    auto& thrower = f.col.add<ThrowingDescribe>();
    int clicks = 0;
    ok.clicked.connect([&] { ++clicks; });
    f.activate();
    const wb::AccessNodeId okId = idOf(ok), goneId = idOf(gone);
    REQUIRE(f.inTree(ok));
    REQUIRE(f.inTree(thrower));
    // The throw midway through the build: the window's tree is empty, its root gone for the bridge.
    thrower.armed = true;
    thrower.notifyAccessibilityChanged();
    CHECK_NOTHROW(f.ctx.update(0));
    CHECK(f.tree().root(f.win.id()) == nullptr);
    CHECK(f.tree().node(okId) == nullptr);
    CHECK(f.tree().windows().empty());
    CHECK(f.tree().dump(f.win.id()).empty());
    CHECK_FALSE(f.tree().hitTest(f.win.id(), ok.bounds().center()).has_value());
    CHECK_FALSE(f.ctx.requestAccessibilityAction(okId, AccessAction::Activate));
    const auto* went = f.bridge.last(wb::AccessEvent::Kind::TreeChanged);
    REQUIRE(went != nullptr);
    CHECK(went->node == wb::AccessNodeId{});
    CHECK(went->window == f.win.id());
    // A widget destroyed while the tree is empty: no node can reach it.
    gone.remove(wb::Transition::Immediate);
    CHECK_FALSE(f.ctx.requestAccessibilityAction(goneId, AccessAction::Activate));
    // The next update rethrows the error, then the tree is built and announced afresh.
    CHECK_THROWS_WITH_AS(f.ctx.update(0), "describe", std::runtime_error);
    f.bridge.clear();
    f.frame();
    REQUIRE(f.tree().root(f.win.id()) != nullptr);
    CHECK(f.bridge.count(wb::AccessEvent::Kind::TreeChanged, f.tree().root(f.win.id())->id) == 1);
    CHECK(f.inTree(ok));
    CHECK(f.inTree(thrower));
    CHECK(f.tree().node(goneId) == nullptr);
    CHECK(f.act(ok, AccessAction::Activate));
    CHECK(clicks == 1);
}
